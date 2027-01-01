#ifndef YMTUI_PLAYLIST_H
#define YMTUI_PLAYLIST_H

#include "engine.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PLAYLIST_LIMIT 64
#define PLAYLIST_TRACK_LIMIT 2000
#define PLAYLIST_TOTAL_TRACK_LIMIT 8000
#define PLAYLIST_NAME_SIZE 128
#define PLAYLIST_SOURCE_SIZE 128
#define PLAYLIST_HIDDEN_LIMIT 4000

typedef uint32_t PlaylistId; // Zero denotes no playlist.

typedef struct {
  PlaylistId id;
  char name[PLAYLIST_NAME_SIZE];
  Track *tracks;
  size_t count;
  char source[PLAYLIST_SOURCE_SIZE]; /* nonempty: imported, read-only membership
                                      */
  char (*hidden)[12]; /* video IDs, retained even if absent upstream */
  size_t hidden_count;
} Playlist;

typedef struct {
  Playlist *items;
  size_t count;
  uint64_t revision;  /* memory-only mutation counter */
  PlaylistId next_id; // Zero means the ID space is exhausted.
  bool ready;         // A failed load prevents overwriting the on-disk file.
} PlaylistSet;

// Zero-initialize before loading. All operation functions return NULL on
// success, or a static diagnostic; no failed mutation changes the live set.
const char *playlist_load(PlaylistSet *set);
void playlist_free(PlaylistSet *set);
size_t playlist_find(const PlaylistSet *set, PlaylistId id);
Playlist *playlist_get(PlaylistSet *set, PlaylistId id);
const Playlist *playlist_get_const(const PlaylistSet *set, PlaylistId id);

// Prepare a deep copy, mutate it and publish it atomically. The caller owns
// the draft until commit succeeds (which empties it). Both sets are unchanged
// by a failed commit; always free the draft after use.
bool playlist_clone(const PlaylistSet *set, PlaylistSet *draft);
const char *playlist_commit(PlaylistSet *set, PlaylistSet *draft);

// Optional first track lets callers atomically create a playlist with a song.
const char *playlist_create(PlaylistSet *set, const char *name,
                            const Track *first, PlaylistId *id);
const char *playlist_rename(PlaylistSet *set, PlaylistId id, const char *name);
const char *playlist_delete(PlaylistSet *set, PlaylistId id);
const char *playlist_add(PlaylistSet *set, PlaylistId id, const Track *track);
const char *playlist_remove(PlaylistSet *set, PlaylistId id, size_t index);
const char *playlist_move(PlaylistSet *set, PlaylistId id, size_t from,
                          size_t to);
// Import is a local metadata snapshot. Refresh replaces only remote membership,
// preserving the local name and hidden IDs. A snapshot with an empty source is
// editable (e.g. a saved album). All mutations remain transactional.
const char *playlist_snapshot(PlaylistSet *set, const char *name,
                              const char *source, const Track *tracks,
                              size_t count, PlaylistId *id);
const char *playlist_refresh(PlaylistSet *set, PlaylistId id,
                             const char *source, const Track *tracks,
                             size_t count);
bool playlist_hidden(const Playlist *p, const char *id);
size_t playlist_hidden_rows(const Playlist *p);
const char *playlist_set_hidden(PlaylistSet *set, PlaylistId id,
                                const char *video_id, bool hidden);
#endif
