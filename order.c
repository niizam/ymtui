#include "tracks.h"
#include "watch.h"
#include <stdlib.h>
#include <string.h>

size_t queue_find(const Queue *q, const char *id) {
  return track_index(q->tracks, q->count, id);
}
void queue_remove(Queue *q, size_t i) {
  if (i >= q->count)
    return;
  q->count--;
  size_t n = q->count - i;
  memmove(q->tracks + i, q->tracks + i + 1, n * sizeof(Track));
  memmove(q->kind + i, q->kind + i + 1, n);
}
void queue_insert(Queue *q, size_t i, Track t, char kind) {
  if (i > q->count || q->count == QUEUE_LIMIT)
    return;
  size_t n = q->count - i;
  memmove(q->tracks + i + 1, q->tracks + i, n * sizeof t);
  memmove(q->kind + i + 1, q->kind + i, n);
  q->tracks[i] = t;
  q->kind[i] = kind;
  q->count++;
}
void queue_move(Queue *q, size_t from, size_t to) {
  if (from == to || from >= q->count || to >= q->count)
    return;
  Track t = q->tracks[from];
  char kind = q->kind[from];
  queue_remove(q, from);
  queue_insert(q, to, t, kind);
}
void queue_append(Queue *q, const WatchList *list, char kind) {
  for (size_t i = 0; i < list->count; i++) {
    const Track *t = &list->tracks[i];
    if (queue_find(q, t->id) == q->count)
      queue_insert(q, q->count, *t, kind);
  }
}

// IDs keep navigation stable when queue entries move.
void order_play(Order *o, const Track *t) {
  if (!strcmp(o->priority, t->id))
    *o->priority = 0;
  if (!strcmp(o->current, t->id))
    return;
  if (*o->current) {
    if (o->used == QUEUE_LIMIT) {
      o->used--;
      if (o->cycle)
        o->cycle--;
      memmove(o->history, o->history + 1, o->used * sizeof o->history[0]);
    }
    strcpy(o->history[o->used++], o->current);
  }
  o->gap = 0;
  strcpy(o->current, t->id);
}
static bool played_this_cycle(const Order *o, const char *id) {
  for (size_t i = o->cycle; i < o->used; i++)
    if (!strcmp(o->history[i], id))
      return true;
  return false;
}
size_t order_next(const Queue *q, const Order *o, bool wrap, bool choose) {
  size_t cur = queue_find(q, o->current), priority = queue_find(q, o->priority);
  if (priority < q->count && priority != cur)
    return priority;
  if (!o->shuffle) {
    // If the current track was removed, continue at its former position.
    size_t next = cur == q->count ? o->gap : cur + 1;
    if (next < q->count)
      return next;
    return wrap ? 0 : q->count;
  }

  // Reservoir sampling chooses uniformly without building a second list.
  // Capability checks (choose == false) must not consume random numbers.
  size_t pick = q->count, candidates = 0;
  for (size_t i = 0; i < q->count; i++) {
    if (i == cur || (!wrap && played_this_cycle(o, q->tracks[i].id)))
      continue;
    if (!choose)
      return i;
    candidates++;
    if (rand() % candidates == 0)
      pick = i;
  }
  return wrap && pick == q->count ? cur : pick;
}
size_t order_previous(const Queue *q, Order *o, bool commit) {
  for (size_t i = o->used; i; i--) {
    size_t j = queue_find(q, o->history[i - 1]);
    if (j < q->count && strcmp(o->current, q->tracks[j].id)) {
      if (commit) {
        o->used = i - 1;
        if (o->cycle > o->used)
          o->cycle = o->used;
        strcpy(o->priority, o->current);
        *o->current = 0;
      }
      return j;
    }
  }
  size_t cur = queue_find(q, o->current);
  if (cur == q->count || o->shuffle)
    return q->count;
  if (cur == 0 && o->repeat != REPEAT_ALL)
    return q->count;
  if (commit)
    *o->current = 0;
  return cur ? cur - 1 : q->count - 1;
}
