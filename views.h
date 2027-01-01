#ifndef YMTUI_VIEWS_H
#define YMTUI_VIEWS_H

enum View {
  SONGS,
  SAVED,
  LOCAL,
  QUEUE,
  LYRICS,
  PLAYLISTS,
  CATALOG,
  VIEW_COUNT
};
// origin is the Songs or Local view where the current cycle started.
typedef struct {
  enum View current, origin, queue_back;
} Views;

static inline void views_remember(Views *v) {
  if (v->current == SONGS || v->current == LOCAL)
    v->origin = v->current;
}
static inline void views_queue(Views *v) {
  if (v->current == QUEUE) {
    v->current = v->queue_back;
    return;
  }
  views_remember(v);
  v->queue_back = v->current;
  v->current = QUEUE;
}
static inline void views_lyrics(Views *v) {
  if (v->current == LYRICS) {
    v->current = v->origin;
    return;
  }
  views_remember(v);
  v->current = LYRICS;
}
static inline void views_cycle(Views *v) {
  switch (v->current) {
  case SONGS:
  case LOCAL:
    views_remember(v);
    v->current = SAVED;
    break;
  case SAVED:
    v->current = PLAYLISTS;
    break;
  case PLAYLISTS:
    views_queue(v);
    break;
  case QUEUE:
    views_lyrics(v);
    break;
  case LYRICS:
    v->current = v->origin;
    break;
  case CATALOG:
  case VIEW_COUNT:
    v->current = SONGS;
    break;
  }
}
#endif
