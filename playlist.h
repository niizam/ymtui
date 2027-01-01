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

typedef uint32_t PlaylistId; // Zero denotes no playlist.

typedef struct {
  PlaylistId id;
  char name[PLAYLIST_NAME_SIZE];
  Track *tracks;
  size_t count;
} Playlist;

typedef struct {
  Playlist *items;
  size_t count;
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
#endif
