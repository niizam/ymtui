#include "sequence.h"
#include "tracks.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Track make_track(char prefix, size_t n) {
  Track t = {0};
  snprintf(t.id, sizeof t.id, "%c%010zu", prefix, n);
  strcpy(t.title, t.id);
  return t;
}

static void played(Sequence *s, Queue *q, Order *o, size_t i) {
  assert(i < q->count);
  order_play(o, &q->tracks[i]);
  sequence_played(s, q->tracks[i].id);
}

static void large_list(void) {
  const size_t count = 500;
  Track *tracks = calloc(count, sizeof *tracks);
  Queue *q = calloc(1, sizeof *q);
  Sequence *s = calloc(1, sizeof *s);
  assert(tracks && q && s);
  for (size_t i = 0; i < count; i++)
    tracks[i] = make_track('p', i);
  // Keep one duplicate after the first occurrence.
  tracks[250] = tracks[12];
  char hidden[2][12];
  strcpy(hidden[0], tracks[22].id);
  strcpy(hidden[1], "tombstone00");
  Playlist p = {.id = 7,
                .tracks = tracks,
                .count = count,
                .hidden = hidden,
                .hidden_count = 2};
  strcpy(p.source, "PLtest");
  size_t selected = 0;
  assert(sequence_prepare(s, tracks, count, 22, &p, &selected));
  assert(!sequence_active(s));
  assert(!sequence_prepare(s, tracks, count, 0, &p, &selected) &&
         selected == 0);
  assert(s->playlist_id == p.id && s->count == count - 1);
  Order order = {0};
  size_t next = sequence_seed(s, q, selected, &p);
  assert(next == 0 && q->count == SEQUENCE_WINDOW);
  assert(!sequence_can_recommend(s, tracks[0].id));
  size_t expected = 0, total_played = 0, refills = 0;
  for (;;) {
    while (expected == 22 || expected == 250)
      expected++;
    assert(expected < count);
    assert(!strcmp(q->tracks[next].id, tracks[expected++].id));
    played(s, q, &order, next);
    total_played++;
    next = order_next(q, &order, false, true);
    if (next == q->count) {
      if (!sequence_refill(s, q, &order, &p))
        break;
      refills++;
      next = order_next(q, &order, false, true);
      assert(q->count <= SEQUENCE_WINDOW);
      assert(order_previous(q, &order, false) < q->count);
    }
  }
  assert(total_played == count - 2 && expected == count && refills >= 2);
  assert(sequence_can_recommend(s, order.current));
  // Repeat All starts the original list again, not the last window.
  order.repeat = REPEAT_ALL;
  next = sequence_repeat(s, q, &order, &p);
  assert(next < q->count && !strcmp(q->tracks[next].id, tracks[0].id));
  assert(!order.current[0] && order.repeat == REPEAT_ALL);
  // Explicit removals affect the current snapshot even across refills.
  sequence_removed(s, tracks[490].id);
  sequence_free(s);
  // Selecting a repeated video chooses its selected occurrence, not its first.
  assert(!sequence_prepare(s, tracks, count, 250, &p, &selected));
  assert(selected == 249);
  assert(!strcmp(s->tracks[selected].id, tracks[250].id));
  assert(track_index(s->tracks, selected, tracks[250].id) == selected);
  sequence_free(s);
  free(s);
  free(q);
  free(tracks);
}

static void recommendations(void) {
  Track tracks[4] = {make_track('p', 0), make_track('p', 1), make_track('p', 2),
                     make_track('p', 3)};
  char blocked[2][12];
  strcpy(blocked[0], tracks[0].id);
  strcpy(blocked[1], "tombstone00");
  Playlist p = {.id = 1,
                .tracks = tracks,
                .count = 4,
                .hidden = blocked,
                .hidden_count = 2};
  strcpy(p.source, "PLtest");
  Queue *q = calloc(1, sizeof *q);
  Watch *w = calloc(1, sizeof *w);
  Sequence *s = calloc(1, sizeof *s);
  assert(q && w && s);
  // The selected track is at the end of the playlist. Earlier and hidden
  // members must still be rejected by the recommendation sampler.
  strcpy(w->id, tracks[3].id);
  for (size_t i = 0; i < 4; i++)
    w->recommended.tracks[w->recommended.count++] = tracks[i];
  Track tombstone = {0};
  strcpy(tombstone.id, blocked[1]);
  w->recommended.tracks[w->recommended.count++] = tombstone;
  for (size_t i = 0; i < 12; i++)
    w->recommended.tracks[w->recommended.count++] = make_track('r', i);
  w->recommended.tracks[w->recommended.count++] = make_track('r', 0);
  bool later_entry = false, changed = false;
  char first[SEQUENCE_RECOMMEND_COUNT][12] = {{0}};
  for (unsigned seed = 0; seed < 16; seed++) {
    size_t selected = 0;
    assert(!sequence_prepare(s, tracks, 4, 3, &p, &selected));
    Order o = {0};
    size_t row = sequence_seed(s, q, selected, &p);
    played(s, q, &o, row);
    assert(order_next(q, &o, false, true) == q->count);
    assert(sequence_can_recommend(s, o.current));
    sequence_request(s, o.current);
    assert(!sequence_can_recommend(s, o.current)); // no concurrent request
    size_t before = q->count;
    srand(seed);
    assert(sequence_recommend(s, q, &o, w, &p) == SEQUENCE_RECOMMEND_COUNT);
    assert(q->count == before + 5 && !s->pending);
    assert(!sequence_can_recommend(s, o.current)); // no duplicate seed
    char accepted[5][12];
    for (size_t i = 0; i < 5; i++) {
      const Track *t = &q->tracks[before + i];
      strcpy(accepted[i], t->id);
      assert(t->id[0] == 'r' && q->kind[before + i] == '~');
      later_entry |= atoi(t->id + 1) >= 5;
      for (size_t j = 0; j < i; j++)
        assert(strcmp(t->id, q->tracks[before + j].id));
      if (!seed)
        strcpy(first[i], t->id);
      else if (strcmp(first[i], t->id))
        changed = true;
    }
    // The queue can be traversed, then request again using the final new
    // track. Previously accepted recommendations remain excluded even if
    // their rows are removed from the active queue.
    size_t end = q->count - 1;
    played(s, q, &o, end);
    strcpy(w->id, o.current);
    assert(sequence_can_recommend(s, o.current));
    sequence_request(s, o.current);
    q->count = 0;
    o.gap = 0;
    assert(sequence_recommend(s, q, &o, w, &p) == 5);
    for (size_t i = 0; i < q->count; i++) {
      assert(q->tracks[i].id[0] == 'r');
      for (size_t j = 0; j < 5; j++)
        assert(strcmp(accepted[j], q->tracks[i].id));
    }
    // An invalid response ends lazy continuation; don't churn the API.
    sequence_request(s, o.current);
    size_t fixture_count = w->recommended.count;
    if (seed % 2)
      strcpy(w->error, "fixture failure");
    else
      w->recommended.count = 0;
    assert(!sequence_recommend(s, q, &o, w, &p));
    assert(!s->pending && s->exhausted);
    assert(!sequence_can_recommend(s, tracks[3].id));
    *w->error = 0;
    w->recommended.count = fixture_count;
    strcpy(w->id, tracks[3].id);
    sequence_free(s);
  }
  assert(later_entry && changed);
  free(s);
  free(w);
  free(q);
}

int main(void) {
  large_list();
  recommendations();
  puts("playlist playback tests passed");
}
