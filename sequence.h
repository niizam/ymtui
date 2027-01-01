#ifndef YMTUI_SEQUENCE_H
#define YMTUI_SEQUENCE_H

#include "playlist.h"
#include "watch.h"

#define SEQUENCE_WINDOW (QUEUE_LIMIT - LIMIT)
#define SEQUENCE_RETAIN 16
#define SEQUENCE_RECOMMEND_COUNT 5
#define SEQUENCE_HISTORY 512

// An immutable snapshot of playlist metadata, with bounded, materialized
// queue windows. No playback worker owns a pointer into the snapshot.
typedef struct {
  Track *tracks;
  char (*hidden_ids)[12];
  size_t count, next, hidden_count;
  PlaylistId playlist_id;
  bool played[PLAYLIST_TRACK_LIMIT], dropped[PLAYLIST_TRACK_LIMIT];
  char seen[SEQUENCE_HISTORY][12], attempted[SEQUENCE_HISTORY][12];
  size_t seen_count, seen_next, attempted_count, attempted_next;
  char seed[12];
  bool pending, waiting, exhausted;
} Sequence;

void sequence_free(Sequence *s);
bool sequence_active(const Sequence *s);
// p may be NULL for an album or other track list. When supplied, hidden
// playlist rows are excluded even if the UI displays them.
const char *sequence_prepare(Sequence *out, const Track *tracks, size_t count,
                             size_t index, const Playlist *p, size_t *selected);
// Initial queue from a selected snapshot row. Retain a small preceding window
// to support Previous. Return selected queue row, or queue.count on failure.
size_t sequence_seed(Sequence *s, Queue *q, size_t selected, const Playlist *p);
// At an exhausted queue, append the next snapshot window. Retain recent
// played queue entries for Previous and room for explicit picks.
size_t sequence_refill(Sequence *s, Queue *q, Order *o, const Playlist *p);
// Repeat-all starts a new cycle of the original list, not recommendations.
size_t sequence_repeat(Sequence *s, Queue *q, Order *o, const Playlist *p);

void sequence_played(Sequence *s, const char *id);
void sequence_removed(Sequence *s, const char *id);
bool sequence_prune_hidden(Sequence *s, Queue *q, Order *o, const Playlist *p);
bool sequence_can_recommend(const Sequence *s, const char *seed);
void sequence_request(Sequence *s, const char *seed);
void sequence_failed(Sequence *s);
// Consume exactly one result, append at most five unique recommendations.
// Never evict upcoming tracks if the user has added picks during the lookup.
size_t sequence_recommend(Sequence *s, Queue *q, Order *o, const Watch *result,
                          const Playlist *p);
#endif
