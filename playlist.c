#include "playlist.h"
#include "json.h"
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char unavailable[] = "Playlist library unavailable";
static const char allocation[] = "Cannot allocate playlist";
static const char storage[] = "Cannot save playlists";
static const char missing[] = "Playlist not found";
static const char invalid_track[] = "Invalid playlist track";
static const char invalid_name[] = "Enter a valid playlist name";
static const char duplicate[] = "Playlist name already exists";
static const char full[] = "Playlist library full";
static const char readonly[] = "Imported playlist membership is read-only";

static bool source_valid(const char *source) {
  size_t n = strlen(source);
  return n == 0 || (n < PLAYLIST_SOURCE_SIZE &&
                    strspn(source, "0123456789abcdefghijklmnopqrstuvwxyz"
                                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == n);
}

static size_t hidden_index(const Playlist *p, const char *id) {
  for (size_t i = 0; i < p->hidden_count; i++)
    if (!strcmp(p->hidden[i], id))
      return i;
  return p->hidden_count;
}

bool playlist_hidden(const Playlist *p, const char *id) {
  return hidden_index(p, id) < p->hidden_count;
}

size_t playlist_hidden_rows(const Playlist *p) {
  size_t n = 0;
  for (size_t i = 0; i < p->count; i++)
    n += playlist_hidden(p, p->tracks[i].id);
  return n;
}

void playlist_free(PlaylistSet *set) {
  for (size_t i = 0; i < set->count; i++) {
    free(set->items[i].tracks);
    free(set->items[i].hidden);
  }
  free(set->items);
  *set = (PlaylistSet){0};
}

size_t playlist_find(const PlaylistSet *set, PlaylistId id) {
  for (size_t i = 0; i < set->count; i++)
    if (set->items[i].id == id)
      return i;
  return set->count;
}

Playlist *playlist_get(PlaylistSet *set, PlaylistId id) {
  size_t i = playlist_find(set, id);
  return i < set->count ? &set->items[i] : NULL;
}

const Playlist *playlist_get_const(const PlaylistSet *set, PlaylistId id) {
  size_t i = playlist_find(set, id);
  return i < set->count ? &set->items[i] : NULL;
}

static bool name_valid(const char *name) {
  if (!name || !*name || strlen(name) >= PLAYLIST_NAME_SIZE)
    return false;
  bool visible = false;
  for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
    if (*p < 32 || *p == 127)
      return false;
    if (*p != ' ')
      visible = true;
  }
  return visible;
}

static bool name_exists(const PlaylistSet *set, const char *name,
                        PlaylistId except) {
  for (size_t i = 0; i < set->count; i++)
    if (set->items[i].id != except && !strcmp(set->items[i].name, name))
      return true;
  return false;
}

static size_t track_total(const PlaylistSet *set) {
  size_t total = 0;
  for (size_t i = 0; i < set->count; i++)
    total += set->items[i].count;
  return total;
}

static bool track_valid(const Track *t) {
  return t && memchr(t->id, 0, sizeof t->id) && valid_id(t->id) &&
         memchr(t->title, 0, sizeof t->title) &&
         memchr(t->artists, 0, sizeof t->artists) &&
         memchr(t->album, 0, sizeof t->album) &&
         memchr(t->duration, 0, sizeof t->duration) &&
         memchr(t->thumbnail, 0, sizeof t->thumbnail) &&
         memchr(t->artist_id, 0, sizeof t->artist_id) &&
         memchr(t->album_id, 0, sizeof t->album_id);
}

static bool set_valid(const PlaylistSet *set) {
  if (!set->ready || set->count > PLAYLIST_LIMIT || (set->count && !set->items))
    return false;
  size_t total = 0;
  for (size_t i = 0; i < set->count; i++) {
    const Playlist *p = &set->items[i];
    if (!p->id || (set->next_id && p->id >= set->next_id) ||
        playlist_find(set, p->id) != i || !memchr(p->name, 0, sizeof p->name) ||
        !name_valid(p->name) || name_exists(set, p->name, p->id) ||
        p->count > PLAYLIST_TRACK_LIMIT || (p->count && !p->tracks) ||
        p->count > PLAYLIST_TOTAL_TRACK_LIMIT - total ||
        !memchr(p->source, 0, sizeof p->source) || !source_valid(p->source) ||
        p->hidden_count > PLAYLIST_HIDDEN_LIMIT ||
        (p->hidden_count && (!p->hidden || !*p->source)))
      return false;
    total += p->count;
    if (*p->source)
      for (size_t j = 0; j < i; j++)
        if (!strcmp(set->items[j].source, p->source))
          return false;
    for (size_t j = 0; j < p->hidden_count; j++)
      if (!memchr(p->hidden[j], 0, sizeof p->hidden[j]) ||
          !valid_id(p->hidden[j]) || hidden_index(p, p->hidden[j]) != j)
        return false;
    for (size_t j = 0; j < p->count; j++)
      if (!track_valid(&p->tracks[j]))
        return false;
  }
  return true;
}

bool playlist_clone(const PlaylistSet *set, PlaylistSet *draft) {
  *draft = (PlaylistSet){.next_id = set->next_id, .ready = set->ready};
  if (!set->ready)
    return false;
  if (set->count && !(draft->items = calloc(set->count, sizeof *draft->items)))
    return false;
  for (size_t i = 0; i < set->count; i++) {
    const Playlist *p = &set->items[i];
    Playlist *q = &draft->items[draft->count++];
    *q = *p;
    q->tracks = NULL;
    q->hidden = NULL;
    if (p->count) {
      q->tracks = malloc(p->count * sizeof *q->tracks);
      if (!q->tracks) {
        playlist_free(draft);
        return false;
      }
      memcpy(q->tracks, p->tracks, p->count * sizeof *q->tracks);
    }
    if (p->hidden_count) {
      q->hidden = malloc(p->hidden_count * sizeof *q->hidden);
      if (!q->hidden) {
        playlist_free(draft);
        return false;
      }
      memcpy(q->hidden, p->hidden, p->hidden_count * sizeof *q->hidden);
    }
  }
  return true;
}

static bool path_for(char path[PATH_MAX]) {
  const char *home = getenv("HOME");
  if (!home || !*home ||
      snprintf(path, PATH_MAX, "%s/.cache", home) >= PATH_MAX ||
      (mkdir(path, 0700) && errno != EEXIST) ||
      snprintf(path, PATH_MAX, "%s/.cache/ytm", home) >= PATH_MAX ||
      (mkdir(path, 0700) && errno != EEXIST))
    return false;
  return snprintf(path, PATH_MAX, "%s/.cache/ytm/playlists", home) < PATH_MAX;
}

static bool field(FILE *f, const char *key, const char *value) {
  char *quoted = json_quote(value);
  if (!quoted)
    return false;
  bool ok = fprintf(f, ",\"%s\":%s", key, quoted) >= 0;
  free(quoted);
  return ok;
}

static bool write_track(FILE *f, const Track *t) {
  return fputs("{\"type\":\"track\"", f) >= 0 && field(f, "id", t->id) &&
         field(f, "title", t->title) && field(f, "artists", t->artists) &&
         field(f, "album", t->album) && field(f, "duration", t->duration) &&
         field(f, "thumbnail", t->thumbnail) &&
         field(f, "artist_id", t->artist_id) &&
         field(f, "album_id", t->album_id) && fputs("}\n", f) >= 0;
}

static bool write_set(FILE *f, const PlaylistSet *set) {
  if (fprintf(f, "{\"version\":2,\"next_id\":\"%" PRIu32 "\"}\n",
              set->next_id) < 0)
    return false;
  for (size_t i = 0; i < set->count; i++) {
    const Playlist *p = &set->items[i];
    if (fprintf(f,
                "{\"type\":\"playlist\",\"id\":\"%" PRIu32 "\",\"count\":%zu",
                p->id, p->count) < 0 ||
        !field(f, "name", p->name) || !field(f, "source", p->source) ||
        fprintf(f, ",\"hidden_count\":%zu}\n", p->hidden_count) < 0)
      return false;
    for (size_t j = 0; j < p->count; j++)
      if (!write_track(f, &p->tracks[j]))
        return false;
    for (size_t j = 0; j < p->hidden_count; j++)
      if (fputs("{\"type\":\"hidden\"", f) < 0 ||
          !field(f, "id", p->hidden[j]) || fputs("}\n", f) < 0)
        return false;
  }
  return true;
}

static bool store(const PlaylistSet *set) {
  char path[PATH_MAX], tmp[PATH_MAX];
  if (!path_for(path) ||
      snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= (int)sizeof tmp)
    return false;
  int fd = mkstemp(tmp);
  if (fd < 0)
    return false;
  FILE *f = fdopen(fd, "w");
  if (!f) {
    close(fd);
    unlink(tmp);
    return false;
  }
  bool ok = write_set(f, set) && !fflush(f) && !fsync(fd);
  if (fclose(f))
    ok = false;
  if (ok && !rename(tmp, path))
    return true;
  unlink(tmp);
  return false;
}

const char *playlist_commit(PlaylistSet *set, PlaylistSet *draft) {
  if (!set->ready)
    return unavailable;
  if (set == draft || !set_valid(draft))
    return "Invalid playlist library";
  if (!store(draft))
    return storage;
  uint64_t revision = set->revision + 1;
  playlist_free(set);
  *set = *draft;
  set->revision = revision;
  *draft = (PlaylistSet){0};
  return NULL;
}

// The largest line contains the escaped metadata for one track, not an
// entire playlist. A missing newline is an incomplete or overlong record.
#define LINE_LIMIT 32768
static JsonDoc read_doc(FILE *f, char line[LINE_LIMIT]) {
  if (!fgets(line, LINE_LIMIT, f) || !strchr(line, '\n'))
    return (JsonDoc){0};
  return json_parse(line);
}

static bool copy_field(Json *j, const char *name, char *dst, size_t cap) {
  const char *src = str(j, name);
  if (!get(j, name) || strlen(src) >= cap)
    return false;
  strcpy(dst, src);
  return true;
}

static bool read_track(Json *j, Track *t) {
  return !strcmp(str(j, "type"), "track") &&
         copy_field(j, "id", t->id, sizeof t->id) &&
         copy_field(j, "title", t->title, sizeof t->title) &&
         copy_field(j, "artists", t->artists, sizeof t->artists) &&
         copy_field(j, "album", t->album, sizeof t->album) &&
         copy_field(j, "duration", t->duration, sizeof t->duration) &&
         copy_field(j, "thumbnail", t->thumbnail, sizeof t->thumbnail) &&
         (!get(j, "artist_id") ||
          copy_field(j, "artist_id", t->artist_id, sizeof t->artist_id)) &&
         (!get(j, "album_id") ||
          copy_field(j, "album_id", t->album_id, sizeof t->album_id)) &&
         track_valid(t);
}

static bool read_set(FILE *f, PlaylistSet *set) {
  char line[LINE_LIMIT];
  JsonDoc header = read_doc(f, line);
  long long next = 0, version = 0;
  bool ok = json_integer_checked(header.root, "next_id", &next) &&
            json_integer_checked(header.root, "version", &version) &&
            (version == 1 || version == 2) && next >= 0 && next <= UINT32_MAX;
  json_free(&header);
  if (!ok)
    return false;
  set->next_id = (PlaylistId)next;
  size_t total = 0;
  for (;;) {
    int c = fgetc(f);
    if (c == EOF)
      break;
    if (ungetc(c, f) == EOF || set->count == PLAYLIST_LIMIT)
      return false;
    JsonDoc rec = read_doc(f, line);
    long long id = 0, count = 0, hidden = 0;
    bool numbers = json_integer_checked(rec.root, "id", &id) &&
                   json_integer_checked(rec.root, "count", &count) &&
                   (version == 1 ||
                    json_integer_checked(rec.root, "hidden_count", &hidden));
    Playlist p = {0};
    ok = numbers && !strcmp(str(rec.root, "type"), "playlist") && id > 0 &&
         id <= UINT32_MAX && get(rec.root, "count") && count >= 0 &&
         count <= PLAYLIST_TRACK_LIMIT &&
         (size_t)count <= PLAYLIST_TOTAL_TRACK_LIMIT - total &&
         copy_field(rec.root, "name", p.name, sizeof p.name) &&
         name_valid(p.name) &&
         (version == 1 ||
          (copy_field(rec.root, "source", p.source, sizeof p.source) &&
           source_valid(p.source) && get(rec.root, "hidden_count") &&
           hidden >= 0 && hidden <= PLAYLIST_HIDDEN_LIMIT &&
           (!hidden || *p.source)));
    json_free(&rec);
    if (!ok)
      return false;
    p.id = (PlaylistId)id;
    p.count = (size_t)count;
    p.hidden_count = (size_t)hidden;
    Playlist *more = realloc(set->items, (set->count + 1) * sizeof *more);
    if (!more)
      return false;
    set->items = more;
    set->items[set->count++] = p;
    Playlist *entry = &set->items[set->count - 1];
    if (entry->count &&
        !(entry->tracks = calloc(entry->count, sizeof *entry->tracks)))
      return false;
    for (size_t j = 0; j < entry->count; j++) {
      JsonDoc row = read_doc(f, line);
      ok = read_track(row.root, &entry->tracks[j]);
      json_free(&row);
      if (!ok)
        return false;
    }
    if (entry->hidden_count &&
        !(entry->hidden = calloc(entry->hidden_count, sizeof *entry->hidden)))
      return false;
    for (size_t j = 0; j < entry->hidden_count; j++) {
      JsonDoc row = read_doc(f, line);
      ok = !strcmp(str(row.root, "type"), "hidden") &&
           copy_field(row.root, "id", entry->hidden[j],
                      sizeof entry->hidden[j]) &&
           valid_id(entry->hidden[j]);
      json_free(&row);
      if (!ok)
        return false;
    }
    total += entry->count;
  }
  return !ferror(f) && set_valid(set);
}

const char *playlist_load(PlaylistSet *set) {
  playlist_free(set);
  char path[PATH_MAX];
  if (!path_for(path))
    return unavailable;
  FILE *f = fopen(path, "r");
  if (!f) {
    if (errno == ENOENT) {
      set->ready = true;
      set->next_id = 1;
      return NULL;
    }
    return unavailable;
  }
  PlaylistSet loaded = {.ready = true};
  bool ok = read_set(f, &loaded);
  if (fclose(f))
    ok = false;
  if (!ok) {
    playlist_free(&loaded);
    return "Cannot read playlists; file left unchanged";
  }
  *set = loaded;
  return NULL;
}

static const char *publish(PlaylistSet *set, PlaylistSet *draft) {
  const char *error = playlist_commit(set, draft);
  playlist_free(draft);
  return error;
}

const char *playlist_create(PlaylistSet *set, const char *name,
                            const Track *first, PlaylistId *id) {
  if (!set->ready)
    return unavailable;
  if (!name_valid(name))
    return invalid_name;
  if (name_exists(set, name, 0))
    return duplicate;
  if (set->count == PLAYLIST_LIMIT || !set->next_id ||
      (first && track_total(set) == PLAYLIST_TOTAL_TRACK_LIMIT))
    return full;
  if (first && !track_valid(first))
    return invalid_track;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *more = realloc(draft.items, (draft.count + 1) * sizeof *more);
  if (!more) {
    playlist_free(&draft);
    return allocation;
  }
  draft.items = more;
  PlaylistId new_id = draft.next_id++;
  Playlist *p = &draft.items[draft.count++];
  *p = (Playlist){.id = new_id};
  strcpy(p->name, name);
  if (first) {
    if (!(p->tracks = malloc(sizeof *first))) {
      playlist_free(&draft);
      return allocation;
    }
    p->tracks[0] = *first;
    p->count = 1;
  }
  const char *error = publish(set, &draft);
  if (!error && id)
    *id = new_id;
  return error;
}

const char *playlist_rename(PlaylistSet *set, PlaylistId id, const char *name) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (!name_valid(name))
    return invalid_name;
  if (name_exists(set, name, id))
    return duplicate;
  if (!strcmp(p->name, name))
    return NULL;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  strcpy(playlist_get(&draft, id)->name, name);
  return publish(set, &draft);
}

const char *playlist_delete(PlaylistSet *set, PlaylistId id) {
  size_t i = playlist_find(set, id);
  if (i == set->count)
    return missing;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  free(draft.items[i].tracks);
  free(draft.items[i].hidden);
  draft.count--;
  memmove(draft.items + i, draft.items + i + 1,
          (draft.count - i) * sizeof *draft.items);
  return publish(set, &draft);
}

const char *playlist_add(PlaylistSet *set, PlaylistId id, const Track *track) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (*p->source)
    return readonly;
  if (!track_valid(track))
    return invalid_track;
  if (p->count == PLAYLIST_TRACK_LIMIT ||
      track_total(set) == PLAYLIST_TOTAL_TRACK_LIMIT)
    return full;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *q = playlist_get(&draft, id);
  Track *more = realloc(q->tracks, (q->count + 1) * sizeof *more);
  if (!more) {
    playlist_free(&draft);
    return allocation;
  }
  q->tracks = more;
  q->tracks[q->count++] = *track;
  return publish(set, &draft);
}

const char *playlist_remove(PlaylistSet *set, PlaylistId id, size_t index) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (*p->source)
    return readonly;
  if (index >= p->count)
    return invalid_track;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *q = playlist_get(&draft, id);
  q->count--;
  memmove(q->tracks + index, q->tracks + index + 1,
          (q->count - index) * sizeof *q->tracks);
  return publish(set, &draft);
}

const char *playlist_move(PlaylistSet *set, PlaylistId id, size_t from,
                          size_t to) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (*p->source)
    return readonly;
  if (from >= p->count || to >= p->count)
    return invalid_track;
  if (from == to)
    return NULL;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *q = playlist_get(&draft, id);
  Track t = q->tracks[from];
  if (from < to)
    memmove(q->tracks + from, q->tracks + from + 1,
            (to - from) * sizeof *q->tracks);
  else
    memmove(q->tracks + to + 1, q->tracks + to,
            (from - to) * sizeof *q->tracks);
  q->tracks[to] = t;
  return publish(set, &draft);
}

static bool tracks_valid(const Track *tracks, size_t count) {
  if (count > PLAYLIST_TRACK_LIMIT || (count && !tracks))
    return false;
  for (size_t i = 0; i < count; i++)
    if (!track_valid(&tracks[i]))
      return false;
  return true;
}

static bool replace_tracks(Playlist *p, const Track *tracks, size_t count) {
  Track *copy = count ? malloc(count * sizeof *copy) : NULL;
  if (count && !copy)
    return false;
  if (count)
    memcpy(copy, tracks, count * sizeof *copy);
  free(p->tracks);
  p->tracks = copy;
  p->count = count;
  return true;
}

/* Remote titles are metadata, not trusted filenames. Normalize controls and
   truncate on a UTF-8 boundary, leaving room for a duplicate-name suffix. */
static void snapshot_name(const PlaylistSet *set, const char *name,
                          char out[PLAYLIST_NAME_SIZE]) {
  char base[PLAYLIST_NAME_SIZE - 12] = {0};
  size_t n = strlen(name);
  if (n >= sizeof base) {
    n = sizeof base - 1;
    while (n && ((unsigned char)name[n] & 0xc0) == 0x80)
      n--;
  }
  for (size_t i = 0; i < n; i++)
    base[i] = (unsigned char)name[i] < 32 || name[i] == 127 ? ' ' : name[i];
  if (!name_valid(base))
    strcpy(base, "Untitled playlist");
  strcpy(out, base);
  for (unsigned suffix = 2; name_exists(set, out, 0); suffix++)
    snprintf(out, PLAYLIST_NAME_SIZE, "%s (%u)", base, suffix);
}

const char *playlist_snapshot(PlaylistSet *set, const char *name,
                              const char *source, const Track *tracks,
                              size_t count, PlaylistId *id) {
  if (!set->ready)
    return unavailable;
  if (!source || !source_valid(source) || !name || !tracks_valid(tracks, count))
    return "Invalid playlist snapshot";
  if (set->count == PLAYLIST_LIMIT || !set->next_id ||
      count > PLAYLIST_TOTAL_TRACK_LIMIT - track_total(set))
    return full;
  for (size_t i = 0; *source && i < set->count; i++)
    if (!strcmp(source, set->items[i].source))
      return "Playlist already imported; refresh it instead";
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *more = realloc(draft.items, (draft.count + 1) * sizeof *more);
  if (!more) {
    playlist_free(&draft);
    return allocation;
  }
  draft.items = more;
  PlaylistId new_id = draft.next_id++;
  Playlist *p = &draft.items[draft.count++];
  *p = (Playlist){.id = new_id};
  snapshot_name(set, name, p->name);
  strcpy(p->source, source);
  if (!replace_tracks(p, tracks, count)) {
    playlist_free(&draft);
    return allocation;
  }
  const char *error = publish(set, &draft);
  if (!error && id)
    *id = new_id;
  return error;
}

const char *playlist_refresh(PlaylistSet *set, PlaylistId id,
                             const char *source, const Track *tracks,
                             size_t count) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (!source || !*p->source || strcmp(p->source, source))
    return "Playlist source has changed";
  if (!tracks_valid(tracks, count))
    return "Invalid playlist snapshot";
  if (count > PLAYLIST_TOTAL_TRACK_LIMIT - (track_total(set) - p->count))
    return full;
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  if (!replace_tracks(playlist_get(&draft, id), tracks, count)) {
    playlist_free(&draft);
    return allocation;
  }
  return publish(set, &draft);
}

const char *playlist_set_hidden(PlaylistSet *set, PlaylistId id,
                                const char *video_id, bool hidden) {
  const Playlist *p = playlist_get_const(set, id);
  if (!p)
    return missing;
  if (!*p->source)
    return "Only imported playlists have hidden tracks";
  if (!video_id || !valid_id(video_id))
    return invalid_track;
  size_t i = hidden_index(p, video_id);
  if ((i < p->hidden_count) == hidden)
    return NULL;
  if (hidden) {
    bool found = false;
    for (size_t j = 0; j < p->count; j++)
      if (!strcmp(p->tracks[j].id, video_id)) {
        found = true;
        break;
      }
    if (!found)
      return invalid_track;
    if (p->hidden_count == PLAYLIST_HIDDEN_LIMIT)
      return "Hidden track limit reached";
  }
  PlaylistSet draft;
  if (!playlist_clone(set, &draft))
    return allocation;
  Playlist *q = playlist_get(&draft, id);
  if (hidden) {
    void *more = realloc(q->hidden, (q->hidden_count + 1) * sizeof *q->hidden);
    if (!more) {
      playlist_free(&draft);
      return allocation;
    }
    q->hidden = more;
    strcpy(q->hidden[q->hidden_count++], video_id);
  } else {
    q->hidden_count--;
    memmove(q->hidden + i, q->hidden + i + 1,
            (q->hidden_count - i) * sizeof *q->hidden);
  }
  return publish(set, &draft);
}
