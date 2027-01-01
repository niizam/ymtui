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
/* Independent read-only requests for the bus, separate from playback. */
enum Preview { RADIO, RELATED, ORIGINAL_TEXT, ROMAN_TEXT, PREVIEW_COUNT };
bool preview_start(enum Preview kind, const char *id);
bool preview_poll(enum Preview kind, Watch *out);
void preview_cancel(void);
void watch_free(Watch *w);
/* Loads the queue in a child process. A new request replaces the old one. */
bool watch_start(const char *id);
void watch_cancel(void);
void watch_queue_cancel(void);
/* End-of-playlist continuation, separate from radio and bus previews. */
bool recommend_start(const char *id);
bool recommend_poll(Watch *out);
void recommend_cancel(void);
bool watch_pending(void);
/* Receives a finished request. Returns true once per request. */
bool watch_poll(Watch *out);
/* Lyrics of the playing track, fetched separately from the queue. */
bool lyrics_start(const char *id);
bool lyrics_pending(void);
void lyrics_cancel(void);
bool lyrics_poll(Watch *out);

#define QUEUE_LIMIT (LIMIT + 2 * WATCH_QUEUE_LIMIT)
enum Repeat { REPEAT_OFF, REPEAT_ONE, REPEAT_ALL };
typedef struct {
  Track tracks[QUEUE_LIMIT];
  char kind[QUEUE_LIMIT]; // + explicit pick, * radio, ~ recommendation
  size_t count;
} Queue;
typedef struct {
  char current[12], priority[12], history[QUEUE_LIMIT][12];
  size_t used;  // Number of entries in history.
  size_t cycle; // First history entry in this shuffle cycle.
  size_t gap;   // Next index when the current entry was removed.
  bool shuffle;
  enum Repeat repeat;
} Order;
size_t queue_find(const Queue *q, const char *id);
void queue_remove(Queue *q, size_t i);
void queue_insert(Queue *q, size_t i, Track t, char kind);
void queue_move(Queue *q, size_t from, size_t to);
void queue_append(Queue *q, const WatchList *list, char kind);
void order_play(Order *o, const Track *t);
size_t order_next(const Queue *q, const Order *o, bool wrap, bool choose);
size_t order_previous(const Queue *q, Order *o, bool commit);

void parse_watch_shell(Watch *w, const char *data, char *playlist, size_t psize,
                       char *params, size_t qsize, char *context, size_t csize,
                       char *lyrics_id, size_t lsize, char *related_id,
                       size_t rsize);
void parse_watch_queue(WatchList *out, const char *data, bool continuation);
void parse_lyrics(Watch *w, const char *data);
void parse_related(WatchList *out, const char *data);
#endif
