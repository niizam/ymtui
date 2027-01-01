#include "state.h"
#include "json.h"
#include "tracks.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool directory(char *path, const char *suffix) {
  const char *home = getenv("HOME");
  if (!home || !*home ||
      snprintf(path, PATH_MAX, "%s/.cache%s", home, suffix) >= PATH_MAX)
    return false;
  return !mkdir(path, 0700) || errno == EEXIST;
}
static bool base(char *path) {
  return directory(path, "") && directory(path, "/ytm");
}
bool cache_path(char path[PATH_MAX], const char *id) {
  char dir[PATH_MAX];
  return valid_id(id) && base(dir) && directory(dir, "/ytm/cache") &&
         snprintf(path, PATH_MAX, "%s/%s.webm", dir, id) < PATH_MAX;
}

// Write beside the destination so rename publishes only a complete file.
typedef struct {
  char path[PATH_MAX], temp[PATH_MAX];
  FILE *stream;
} StateFile;

static bool open_state_file(StateFile *file, const char *name) {
  char dir[PATH_MAX];
  if (!base(dir) ||
      snprintf(file->path, PATH_MAX, "%s/%s", dir, name) >= PATH_MAX ||
      snprintf(file->temp, PATH_MAX, "%s.XXXXXX", file->path) >= PATH_MAX)
    return false;

  int fd = mkstemp(file->temp);
  if (fd < 0)
    return false;
  file->stream = fdopen(fd, "w");
  if (file->stream)
    return true;
  close(fd);
  unlink(file->temp);
  return false;
}

static bool finish_state_file(StateFile *file, bool ok) {
  if (ferror(file->stream))
    ok = false;
  if (fclose(file->stream))
    ok = false;
  if (ok && !rename(file->temp, file->path))
    return true;
  unlink(file->temp);
  return false;
}

// Both session and list records end with the same track fields.
static bool finish_record(FILE *stream, const Track *t) {
  const struct {
    const char *key, *text;
  } fields[] = {{"id", t->id},
                {"title", t->title},
                {"artists", t->artists},
                {"album", t->album},
                {"duration", t->duration},
                {"thumbnail", t->thumbnail},
                {"artist_id", t->artist_id},
                {"album_id", t->album_id}};
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
    char *value = json_quote(fields[i].text);
    if (!value)
      return false;
    fprintf(stream, ",\"%s\":%s", fields[i].key, value);
    free(value);
  }
  return fputs("}\n", stream) >= 0;
}

bool state_store(const Queue *q, const Results *saved) {
  StateFile file;
  if (!open_state_file(&file, q ? "queue" : "saved"))
    return false;
  const Track *tracks = q ? q->tracks : saved->tracks;
  size_t count = q ? q->count : saved->count;
  for (size_t i = 0; i < count; i++) {
    fprintf(file.stream, "{\"kind\":\"%c\"", q ? q->kind[i] : '+');
    if (!finish_record(file.stream, &tracks[i]))
      return finish_state_file(&file, false);
  }
  return finish_state_file(&file, true);
}

bool session_store(const Session *session) {
  StateFile file;
  if (!open_state_file(&file, "state"))
    return false;
  fprintf(file.stream,
          "{\"version\":1,\"volume\":%d,\"shuffle\":%d,\"repeat\":%d,"
          "\"position_ms\":%d,\"duration_ms\":%d",
          session->volume, session->shuffle, session->repeat, session->ms,
          session->total);
  bool ok = finish_record(file.stream, &session->track);
  return finish_state_file(&file, ok);
}

static void read_track(Json *j, Track *t) {
  const char *id = str(j, "id");
  strcpy(t->id, id);
  snprintf(t->title, sizeof t->title, "%s", str(j, "title"));
  snprintf(t->artists, sizeof t->artists, "%s", str(j, "artists"));
  snprintf(t->album, sizeof t->album, "%s", str(j, "album"));
  snprintf(t->duration, sizeof t->duration, "%s", str(j, "duration"));
  snprintf(t->thumbnail, sizeof t->thumbnail, "%s", str(j, "thumbnail"));
  *t->artist_id = *t->album_id = 0;
  if (browse_id_valid(str(j, "artist_id"), "UC"))
    strcpy(t->artist_id, str(j, "artist_id"));
  if (browse_id_valid(str(j, "album_id"), "MPRE"))
    strcpy(t->album_id, str(j, "album_id"));
}

bool session_load(Session *session) {
  char dir[PATH_MAX], path[PATH_MAX], line[32768];
  if (!base(dir) || snprintf(path, sizeof path, "%s/state", dir) >= PATH_MAX)
    return false;
  FILE *f = fopen(path, "r");
  if (!f)
    return errno == ENOENT;
  bool ok = fgets(line, sizeof line, f) && fgetc(f) == EOF && !ferror(f);
  fclose(f);
  if (!ok)
    return false;
  JsonDoc doc = json_parse(line);
  Json *j = doc.root;
  const char *id = str(j, "id");
  long long vol = json_integer(j, "volume"),
            shuffle = json_integer(j, "shuffle"),
            repeat = json_integer(j, "repeat"),
            ms = json_integer(j, "position_ms"),
            total = json_integer(j, "duration_ms");
  ok = json_integer(j, "version") == 1 && get(j, "volume") &&
       get(j, "shuffle") && get(j, "repeat") && get(j, "position_ms") &&
       get(j, "duration_ms") && vol >= 0 && vol <= 100 && shuffle >= 0 &&
       shuffle <= 1 && repeat >= 0 && repeat <= REPEAT_ALL && ms >= 0 &&
       ms <= total && total <= INT_MAX - 10000 &&
       (valid_id(id) ? total > 0 : !*id && !total);
  if (ok) {
    *session = (Session){.volume = (int)vol,
                         .shuffle = shuffle,
                         .repeat = (enum Repeat)repeat,
                         .ms = (int)ms,
                         .total = (int)total};
    read_track(j, &session->track);
  }
  json_free(&doc);
  return ok;
}

static bool read_list(const char *dir, const char *name, Track *tracks,
                      char *kinds, size_t *count, size_t limit) {
  char path[PATH_MAX], line[32768];
  if (snprintf(path, sizeof path, "%s/%s", dir, name) >= PATH_MAX)
    return false;
  FILE *f = fopen(path, "r");
  if (!f)
    return errno == ENOENT;
  bool ok = true;
  while (fgets(line, sizeof line, f)) {
    JsonDoc doc = json_parse(line);
    Json *j = doc.root;
    const char *id = str(j, "id"), *kind = str(j, "kind");
    if (*count == limit || !valid_id(id) || strlen(kind) != 1 ||
        !strchr("+*~", *kind) || track_index(tracks, *count, id) < *count)
      ok = false;
    else {
      Track *t = &tracks[*count];
      read_track(j, t);
      if (kinds)
        kinds[*count] = *kind;
      (*count)++;
    }
    json_free(&doc);
  }
  if (ferror(f))
    ok = false;
  fclose(f);
  return ok;
}
bool state_load(Queue *q, Results *saved) {
  char dir[PATH_MAX];
  if (!base(dir))
    return false;
  q->count = saved->count = 0;
  bool ok = read_list(dir, "queue", q->tracks, q->kind, &q->count, QUEUE_LIMIT);
  return read_list(dir, "saved", saved->tracks, NULL, &saved->count, LIMIT) &&
         ok;
}
