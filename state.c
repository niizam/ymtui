#define _POSIX_C_SOURCE 200809L
#include "state.h"
#include "json.h"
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
static bool valid(const char *id) {
  return strlen(id) == 11 && strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKL"
                                        "MNOPQRSTUVWXYZ0123456789_-") == 11;
}
bool cache_path(char path[PATH_MAX], const char *id) {
  char dir[PATH_MAX];
  return valid(id) && base(dir) && directory(dir, "/ytm/cache") &&
         snprintf(path, PATH_MAX, "%s/%s.webm", dir, id) < PATH_MAX;
}
static bool write_track(FILE *f, const Track *t, char kind) {
  const char *keys[] = {"id",    "title",    "artists",
                        "album", "duration", "thumbnail"};
  const char *fields[] = {t->id,    t->title,    t->artists,
                          t->album, t->duration, t->thumbnail};
  fprintf(f, "{\"kind\":\"%c\"", kind);
  for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
    char *value = json_quote(fields[i]);
    if (!value)
      return false;
    fprintf(f, ",\"%s\":%s", keys[i], value);
    free(value);
  }
  return fputs("}\n", f) >= 0;
}
// Replace just the list that changed, including when its last entry is removed.
bool state_store(const Queue *q, const Results *saved) {
  char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
  if (!base(dir) ||
      snprintf(path, sizeof path, "%s/%s", dir, q ? "queue" : "saved") >=
          PATH_MAX ||
      snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= PATH_MAX)
    return false;
  int fd = mkstemp(tmp);
  if (fd < 0)
    return false;
  FILE *f = fdopen(fd, "w");
  bool ok = f != NULL;
  if (f) {
    size_t count = q ? q->count : saved->count;
    for (size_t i = 0; ok && i < count; i++)
      ok = write_track(f, q ? &q->tracks[i] : &saved->tracks[i],
                       q ? q->kind[i] : '+');
    if (ferror(f))
      ok = false;
    if (fclose(f))
      ok = false;
  } else
    close(fd);
  if (ok && !rename(tmp, path))
    return true;
  unlink(tmp);
  return false;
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
    bool duplicate = false;
    for (size_t i = 0; i < *count; i++)
      if (!strcmp(tracks[i].id, id))
        duplicate = true;
    if (!valid(id) || strlen(kind) != 1 || !strchr("+*~", *kind) || duplicate ||
        *count == limit)
      ok = false;
    else {
      Track *t = &tracks[*count];
      strcpy(t->id, id);
      snprintf(t->title, sizeof t->title, "%s", str(j, "title"));
      snprintf(t->artists, sizeof t->artists, "%s", str(j, "artists"));
      snprintf(t->album, sizeof t->album, "%s", str(j, "album"));
      snprintf(t->duration, sizeof t->duration, "%s", str(j, "duration"));
      snprintf(t->thumbnail, sizeof t->thumbnail, "%s", str(j, "thumbnail"));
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
