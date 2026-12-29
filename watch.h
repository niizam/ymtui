#ifndef WATCH_H
#define WATCH_H
#include "engine.h"
#include <stdbool.h>

#define WATCH_QUEUE_LIMIT 100
#define LYRICS_LIMIT 65536
typedef struct {
  Track tracks[WATCH_QUEUE_LIMIT];
  size_t count;
} WatchList;
// The web client's Up next queue and Related "You might also like" songs
// for one video, plus that video's lyrics.
typedef struct {
  char id[12];
  WatchList queue, recommended;
  char *lyrics, source[128];
  char error[160];
} Watch;

/* Loads the watch page queue, recommendations and lyrics synchronously. */
void watch_load(const char *id, Watch *out, bool full);
void watch_free(Watch *w);
/* Runs watch_load in a child process. A new request replaces the old one. */
bool watch_start(const char *id);
void watch_cancel(void);
bool watch_pending(void);
/* Receives a finished request. Returns true once per request. */
bool watch_poll(Watch *out);
/* Lyrics of the playing track, fetched separately from the queue. */
bool lyrics_start(const char *id);
bool lyrics_pending(void);
void lyrics_cancel(void);
bool lyrics_poll(Watch *out);

#define QUEUE_LIMIT (LIMIT + 2 * WATCH_QUEUE_LIMIT)
#define PLAYED_LIMIT QUEUE_LIMIT
// Explicit picks, then the web client's Up next queue, then recommendations.
typedef struct {
  Track tracks[QUEUE_LIMIT];
  size_t count, picks, queued;
} Queue;
typedef enum { QUEUE_PLAY, QUEUE_WAIT, QUEUE_STOP } QueueStep;
void queue_append(Queue *q, const WatchList *list, bool recommended,
                  const char *seed, const char played[][12], size_t played_count);
/* Chooses what follows the current track: the next queue entry, waiting for
   the Up next queue, recommendations once the queue is used up, or a stop. */
QueueStep queue_next(Queue *q, bool pending, bool failed, bool seeded,
                     bool *recommended_phase, const WatchList *recommended,
                     const char played[][12], size_t played_count, Track *next);

void parse_watch_shell(Watch *w, const char *data, char *playlist, size_t psize,
                       char *params, size_t qsize, char *context, size_t csize,
                       char *lyrics_id, size_t lsize, char *related_id,
                       size_t rsize);
void parse_watch_queue(WatchList *out, const char *data, bool continuation);
void parse_lyrics(Watch *w, const char *data);
void parse_related(WatchList *out, const char *data);
#endif
