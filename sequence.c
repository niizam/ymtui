#include "sequence.h"
#include "tracks.h"
#include <stdlib.h>
#include <string.h>

void sequence_free(Sequence *s) {
  free(s->tracks);
  free(s->hidden_ids);
  *s = (Sequence){0};
}

bool sequence_active(const Sequence *s) { return s->tracks != NULL; }

static bool hidden(const Playlist *p, const char *id) {
  return p && playlist_hidden(p, id);
}

const char *sequence_prepare(Sequence *out, const Track *tracks, size_t count,
                             size_t index, const Playlist *p,
                             size_t *selected) {
  *out = (Sequence){0};
  if (!tracks || index >= count || count > PLAYLIST_TRACK_LIMIT)
    return "Invalid playlist selection";
  if (!valid_id(tracks[index].id) || hidden(p, tracks[index].id))
    return "Selected track is hidden or unavailable";
  out->tracks = malloc(count * sizeof *tracks);
  if (!out->tracks)
    return "Cannot allocate playback list";
  out->playlist_id = p ? p->id : 0;
  if (p && p->hidden_count) {
    out->hidden_ids = malloc(p->hidden_count * sizeof *out->hidden_ids);
    if (!out->hidden_ids) {
      sequence_free(out);
      return "Cannot allocate hidden tracks";
    }
    memcpy(out->hidden_ids, p->hidden,
           p->hidden_count * sizeof *out->hidden_ids);
    out->hidden_count = p->hidden_count;
  }
  // Queue navigation is by video ID. Collapse repeated IDs, retaining the
  // explicitly selected occurrence rather than an earlier duplicate of it.
  for (size_t i = 0; i < count; i++) {
    const Track *t = &tracks[i];
    if (!valid_id(t->id) || (i < index && !strcmp(t->id, tracks[index].id)) ||
        track_index(out->tracks, out->count, t->id) < out->count)
      continue;
    if (i == index)
      *selected = out->count;
    out->dropped[out->count] = hidden(p, t->id);
    out->tracks[out->count++] = *t;
  }
  return NULL;
}

static bool in_history(const char ids[][12], size_t count, const char *id) {
  for (size_t i = 0; i < count; i++)
    if (!strcmp(ids[i], id))
      return true;
  return false;
}

static void remember(char ids[][12], size_t *count, size_t *next,
                     const char *id) {
  if (!valid_id(id) || in_history((const char (*)[12])ids, *count, id))
    return;
  strcpy(ids[*next], id);
  *next = (*next + 1) % SEQUENCE_HISTORY;
  if (*count < SEQUENCE_HISTORY)
    (*count)++;
}

void sequence_played(Sequence *s, const char *id) {
  if (!sequence_active(s))
    return;
  s->waiting = false;
  size_t i = track_index(s->tracks, s->count, id);
  if (i < s->count)
    s->played[i] = true;
  else
    remember(s->seen, &s->seen_count, &s->seen_next, id);
}

void sequence_removed(Sequence *s, const char *id) {
  if (!sequence_active(s))
    return;
  size_t i = track_index(s->tracks, s->count, id);
  if (i < s->count)
    s->dropped[i] = true;
  else
    remember(s->seen, &s->seen_count, &s->seen_next, id);
}

static bool eligible(const Sequence *s, size_t i, const Playlist *p) {
  return !s->played[i] && !s->dropped[i] && !hidden(p, s->tracks[i].id);
}

size_t sequence_seed(Sequence *s, Queue *q, size_t selected,
                     const Playlist *p) {
  if (selected >= s->count || !eligible(s, selected, p))
    return q->count;
  q->count = 0;
  s->next = selected > SEQUENCE_RETAIN ? selected - SEQUENCE_RETAIN : 0;
  size_t row = 0;
  while (s->next < s->count && q->count < SEQUENCE_WINDOW) {
    size_t i = s->next++;
    if (eligible(s, i, p)) {
      if (i == selected)
        row = q->count;
      queue_insert(q, q->count, s->tracks[i], '*');
    }
  }
  return row;
}

// Preserve only actual recently played entries and the current row. When
// current was removed from the queue, its former gap is the end of the
// retained history so the next appended row can still be played.
static void retain_recent(Queue *q, Order *o, const Playlist *p) {
  Track saved[SEQUENCE_RETAIN + 1];
  char kinds[SEQUENCE_RETAIN + 1];
  size_t n = 0;
  for (size_t i = o->used; i && n < SEQUENCE_RETAIN; i--) {
    const char *id = o->history[i - 1];
    size_t row = queue_find(q, id);
    if (row < q->count && strcmp(id, o->current) && !hidden(p, id) &&
        track_index(saved, n, id) == n) {
      saved[n] = q->tracks[row];
      kinds[n++] = q->kind[row];
    }
  }
  size_t current = queue_find(q, o->current);
  bool keep_current = current < q->count && !hidden(p, o->current);
  Track now = {0};
  char kind = 0;
  if (keep_current) {
    now = q->tracks[current];
    kind = q->kind[current];
  }
  q->count = 0;
  while (n) {
    n--;
    queue_insert(q, q->count, saved[n], kinds[n]);
  }
  if (keep_current)
    queue_insert(q, q->count, now, kind);
  o->gap = keep_current ? 0 : q->count;
  *o->priority = 0;
  o->cycle = 0;
}

size_t sequence_refill(Sequence *s, Queue *q, Order *o, const Playlist *p) {
  if (!sequence_active(s))
    return 0;
  size_t append[SEQUENCE_WINDOW - SEQUENCE_RETAIN - 1], n = 0;
  while (s->next < s->count && n < sizeof append / sizeof *append) {
    size_t i = s->next++;
    if (eligible(s, i, p))
      append[n++] = i;
  }
  if (n) {
    retain_recent(q, o, p);
    for (size_t i = 0; i < n; i++)
      queue_insert(q, q->count, s->tracks[append[i]], '*');
  }
  return n;
}

size_t sequence_repeat(Sequence *s, Queue *q, Order *o, const Playlist *p) {
  if (!sequence_active(s))
    return q->count;
  memset(s->played, 0, sizeof s->played);
  size_t i = 0;
  while (i < s->count && !eligible(s, i, p))
    i++;
  if (i == s->count)
    return q->count;
  *o = (Order){.shuffle = o->shuffle, .repeat = o->repeat};
  // Retain recommendation history across cycles; don't retry a failed seed
  // in the same running playlist session.
  return sequence_seed(s, q, i, p);
}

bool sequence_prune_hidden(Sequence *s, Queue *q, Order *o, const Playlist *p) {
  if (!sequence_active(s) || !p || !p->hidden_count)
    return false;
  bool changed = false;
  for (size_t i = q->count; i > 0; i--) {
    size_t row = i - 1;
    if (!hidden(p, q->tracks[row].id))
      continue;
    if (!strcmp(o->current, q->tracks[row].id))
      o->gap = row;
    else if (row < o->gap)
      o->gap--;
    if (!strcmp(o->priority, q->tracks[row].id))
      *o->priority = 0;
    queue_remove(q, row);
    changed = true;
  }
  return changed;
}

bool sequence_can_recommend(const Sequence *s, const char *seed) {
  return sequence_active(s) && s->next >= s->count && !s->pending &&
         !s->exhausted && valid_id(seed) &&
         !in_history(s->attempted, s->attempted_count, seed);
}

void sequence_request(Sequence *s, const char *seed) {
  strcpy(s->seed, seed);
  remember(s->attempted, &s->attempted_count, &s->attempted_next, seed);
  s->pending = true;
}

void sequence_failed(Sequence *s) {
  s->pending = false;
  s->waiting = false;
  s->exhausted = true;
  *s->seed = 0;
}

size_t sequence_recommend(Sequence *s, Queue *q, Order *o, const Watch *result,
                          const Playlist *p) {
  if (!s->pending)
    return 0;
  if (*result->error || strcmp(s->seed, result->id)) {
    sequence_failed(s);
    return 0;
  }
  s->pending = false;
  *s->seed = 0;
  // Reservoir sampling gives later entries the same chance as earlier ones.
  // Filter against the entire original list (not just the queue window),
  // the latest local playlist, hidden tombstones and recent accepted IDs.
  Track choices[SEQUENCE_RECOMMEND_COUNT];
  size_t candidates = 0;
  for (size_t i = 0; i < result->recommended.count; i++) {
    const Track *t = &result->recommended.tracks[i];
    if (!valid_id(t->id) || !strcmp(t->id, o->current) || hidden(p, t->id) ||
        queue_find(q, t->id) < q->count ||
        track_index(s->tracks, s->count, t->id) < s->count ||
        (p && track_index(p->tracks, p->count, t->id) < p->count) ||
        in_history((const char (*)[12])s->hidden_ids, s->hidden_count, t->id) ||
        in_history((const char (*)[12])s->seen, s->seen_count, t->id) ||
        track_index(result->recommended.tracks, i, t->id) < i)
      continue;
    size_t slot = candidates++;
    if (slot >= SEQUENCE_RECOMMEND_COUNT)
      slot = (size_t)rand() % candidates;
    if (slot < SEQUENCE_RECOMMEND_COUNT)
      choices[slot] = *t;
  }
  size_t n = candidates < SEQUENCE_RECOMMEND_COUNT ? candidates
                                                   : SEQUENCE_RECOMMEND_COUNT;
  // Random order matters even when the candidate set has at most five items.
  for (size_t i = n; i > 1; i--) {
    size_t j = (size_t)rand() % i;
    Track tmp = choices[i - 1];
    choices[i - 1] = choices[j];
    choices[j] = tmp;
  }
  if (n > QUEUE_LIMIT - q->count && order_next(q, o, false, false) == q->count)
    retain_recent(q, o, p);
  if (n > QUEUE_LIMIT - q->count)
    n = QUEUE_LIMIT - q->count;
  for (size_t i = 0; i < n; i++) {
    queue_insert(q, q->count, choices[i], '~');
    remember(s->seen, &s->seen_count, &s->seen_next, choices[i].id);
  }
  if (!n)
    sequence_failed(s);
  return n;
}
