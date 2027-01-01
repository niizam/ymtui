#include "app.h"
#include "app_library.h"
#include "library_bus.h"
#include "mpris.h"
#include "playback.h"
#include "queue_bus.h"
#include "tracks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Remote membership stays intact; only the visible projection omits hidden IDs.
   Rebuild it after a successful mutation, not on each playback redraw. */
static List visible_playlist(App *app, const Playlist *p) {
  if (!p)
    return (List){0};
  if (!*p->source || app->playlist_show_hidden || !p->hidden_count)
    return (List){p->tracks, p->count};
  if (!app->playlist_filter_valid || app->playlist_filter_id != p->id ||
      app->playlist_filter_revision != app->playlists.revision) {
    Track *copy = p->count
                      ? realloc(app->playlist_filtered, p->count * sizeof *copy)
                      : app->playlist_filtered;
    if (p->count && !copy) {
      snprintf(app->notice, sizeof app->notice,
               "Cannot allocate playlist view");
      app->playlist_filter_valid = false;
      return (List){0};
    }
    app->playlist_filtered = copy;
    size_t n = 0;
    for (size_t i = 0; i < p->count; i++)
      if (!playlist_hidden(p, p->tracks[i].id))
        copy[n++] = p->tracks[i];
    app->playlist_filtered_count = n;
    app->playlist_filter_id = p->id;
    app->playlist_filter_revision = app->playlists.revision;
    app->playlist_filter_valid = true;
  }
  return (List){app->playlist_filtered, app->playlist_filtered_count};
}

size_t app_playlist_physical(const App *app, const Playlist *p, size_t index) {
  if (app->playlist_show_hidden || !*p->source)
    return index < p->count ? index : p->count;
  for (size_t i = 0; i < p->count; i++)
    if (!playlist_hidden(p, p->tracks[i].id) && index-- == 0)
      return i;
  return p->count;
}

List app_view(App *app) {
  if (app->views.current == PLAYLISTS)
    return visible_playlist(app, app_playlist(app));
  if (app->views.current == CATALOG) {
    CatalogPage *p = catalog_page(app);
    return p && p->mode == CATALOG_TRACKS
               ? (List){p->result.tracks, p->result.count}
               : (List){0};
  }
  if (app->views.current == QUEUE)
    return (List){app->queue.tracks, app->queue.count};
  if (app->views.current == LYRICS)
    return (List){NULL, 0};
  Results *r = app->views.current == LOCAL   ? &app->local
               : app->views.current == SAVED ? &app->saved
                                             : &app->search.results;
  return (List){r->tracks, r->count};
}

size_t app_saved_index(const App *app, const Track *t) {
  return track_index(app->saved.tracks, app->saved.count, t->id);
}

static void refresh_local(App *app) {
  playback_library(&app->local);
  if (app->pos[LOCAL] >= app->local.count)
    app->pos[LOCAL] = app->local.count ? app->local.count - 1 : 0;
}

static void toggle_local(App *app) {
  if (app->views.current == LOCAL) {
    app->views.current = SONGS;
    return;
  }
  app->views.current = LOCAL;
  refresh_local(app);
}

static void run_search(App *app) {
  app->views.current = SONGS;
  app->pos[SONGS] = 0;
  search_start(&app->search);
}

void app_checkpoint(App *app, bool force) {
  // Keep writes bounded during playback and flush the final position on exit.
  const Track *now = playback_current();
  bool changed = app->session.volume != player.volume ||
                 app->session.repeat != app->order.repeat ||
                 app->session.shuffle != app->order.shuffle;
  if (now) {
    bool track_changed = strcmp(app->session.track.id, now->id) != 0;
    int delta = player.ms - app->session.ms;
    if (track_changed || delta < 0 || delta >= 5000 ||
        app->checkpoint_paused != player.paused || (player.paused && delta) ||
        (force && delta) || changed) {
      app->session.track = *now;
      app->session.ms = player.ms;
      app->session.total = player.total;
      app->checkpoint_paused = player.paused;
      changed = true;
    }
  }
  if (!changed && !force)
    return;
  app->session.volume = player.volume;
  app->session.repeat = app->order.repeat;
  app->session.shuffle = app->order.shuffle;
  if (!session_store(&app->session))
    strcpy(app->notice, "Cannot write ~/.cache/ytm/state");
}

static const Playlist *sequence_playlist(const App *app) {
  return playlist_get_const(&app->playlists, app->sequence.playlist_id);
}

static void cancel_sequence(App *app) {
  recommend_cancel();
  sequence_free(&app->sequence);
}

static bool sequence_track_hidden(const App *app, const char *id) {
  const Playlist *p = sequence_playlist(app);
  return sequence_active(&app->sequence) && p && playlist_hidden(p, id);
}

static void open_song(App *app, const Track *t, int ms, bool local_only) {
  app->waiting = false;
  order_play(&app->order, t);
  sequence_played(&app->sequence, t->id);
  if (lyrics_select(&app->lyrics, t->id))
    app->pos[LYRICS] = 0;
  mpris_stop();
  if (playback_start(t, ms, local_only))
    strcpy(app->notice, "Looking for audio...");
  else
    strcpy(app->notice, "Cannot start audio worker");
}

static bool store_queue(App *app) {
  queue_bus_changed();
  if (state_store(&app->queue, NULL))
    return true;
  strcpy(app->notice, "Cannot write ~/.cache/ytm/queue");
  return false;
}

static bool remove_entry(App *app, size_t i) {
  if (i >= app->queue.count)
    return false;
  if (!strcmp(app->order.current, app->queue.tracks[i].id))
    app->order.gap = i;
  else if (i < app->order.gap)
    app->order.gap--;
  if (!strcmp(app->order.priority, app->queue.tracks[i].id))
    *app->order.priority = 0;
  sequence_removed(&app->sequence, app->queue.tracks[i].id);
  queue_remove(&app->queue, i);
  if (app->pos[QUEUE] && app->pos[QUEUE] >= app->queue.count)
    app->pos[QUEUE]--;
  return store_queue(app);
}

static const char *enqueue_track(App *app, Track t, bool first) {
  size_t old = queue_find(&app->queue, t.id), picks = 0;
  for (size_t j = 0; j < app->queue.count; j++)
    if (app->queue.kind[j] == '+' && j != old)
      picks++;
  if (picks >= LIMIT ||
      (old == app->queue.count && app->queue.count == QUEUE_LIMIT)) {
    strcpy(app->notice, "Queue full - remove a pick first");
    return QUEUE_INTERFACE ".Error.Full";
  }
  if (!strcmp(app->order.current, t.id) && old < app->queue.count) {
    app->queue.kind[old] = '+';
    strcpy(app->notice, "Current song kept in queue");
    return store_queue(app) ? NULL : QUEUE_INTERFACE ".Error.Storage";
  }
  if (old < app->order.gap)
    app->order.gap--;
  queue_remove(&app->queue, old);
  size_t cur = queue_find(&app->queue, app->order.current);
  size_t i = cur < app->queue.count ? cur + 1 : app->order.gap;
  if (first)
    strcpy(app->order.priority, t.id);
  else {
    if (!strcmp(app->order.priority, t.id))
      *app->order.priority = 0;
    for (size_t j = i; j < app->queue.count; j++)
      if (app->queue.kind[j] == '+')
        i = j + 1;
  }
  queue_insert(&app->queue, i, t, '+');
  app->pos[QUEUE] = app->views.current == QUEUE ? i : 0;
  snprintf(app->notice, sizeof app->notice, "%s  %.210s",
           first ? "Playing next" : "Queued", t.title);
  return store_queue(app) ? NULL : QUEUE_INTERFACE ".Error.Storage";
}

static void play_entry(App *app, size_t i) {
  if (i >= app->queue.count)
    return;
  if (sequence_track_hidden(app, app->queue.tracks[i].id)) {
    strcpy(app->notice, "Selected track is hidden");
    return;
  }
  app->pos[QUEUE] = i;
  open_song(app, &app->queue.tracks[i], 0, false);
}

static bool move_entry(App *app, size_t from, size_t to) {
  if (from == to)
    return true;
  queue_move(&app->queue, from, to);
  app->pos[QUEUE] = to;
  *app->order.priority = 0;
  return store_queue(app);
}

static bool clear_queue(App *app) {
  cancel_sequence(app);
  app->queue.count = app->pos[QUEUE] = 0;
  app->order =
      (Order){.shuffle = app->order.shuffle, .repeat = app->order.repeat};
  watch_cancel();
  *app->watch_seed = 0;
  app->waiting = false;
  strcpy(app->notice, "Queue cleared");
  return store_queue(app);
}

static Track resolve_track(const App *app, Track t, size_t index) {
  if (index < app->queue.count && strcmp(app->queue.tracks[index].title, t.id))
    return app->queue.tracks[index];
  if (*t.title)
    return t;
  const Results *lists[] = {&app->search.results, &app->saved, &app->local};
  for (size_t i = 0; i < sizeof lists / sizeof *lists; i++) {
    const Results *list = lists[i];
    size_t j = track_index(list->tracks, list->count, t.id);
    if (j < list->count)
      return list->tracks[j];
  }
  for (size_t i = 0; i < app->playlists.count; i++) {
    const Playlist *p = &app->playlists.items[i];
    size_t j = track_index(p->tracks, p->count, t.id);
    if (j < p->count)
      return p->tracks[j];
  }
  if (!strcmp(app->session.track.id, t.id))
    return app->session.track;
  strcpy(t.title, t.id);
  strcpy(t.duration, "--:--");
  return t;
}

static const char *set_saved(App *app, Track t, bool keep) {
  size_t j = app_saved_index(app, &t);
  bool exists = j < app->saved.count;
  // Upgrade an ID-only entry once a search or playback resolves its title.
  bool enrich = exists && !strcmp(app->saved.tracks[j].title, t.id) &&
                *t.title && strcmp(t.title, t.id);
  if (keep == exists && !(keep && enrich))
    return NULL;
  if (keep && !exists && app->saved.count == LIMIT) {
    strcpy(app->notice, "Saved list full");
    return QUEUE_INTERFACE ".Error.Full";
  }
  Results updated = app->saved;
  if (keep) {
    updated.tracks[j] = t;
    if (!exists)
      updated.count++;
  } else {
    updated.count--;
    memmove(updated.tracks + j, updated.tracks + j + 1,
            (updated.count - j) * sizeof t);
  }
  if (!state_store(NULL, &updated)) {
    strcpy(app->notice, "Cannot write ~/.cache/ytm/saved");
    return QUEUE_INTERFACE ".Error.Storage";
  }
  app->saved = updated;
  if (app->pos[SAVED] && app->pos[SAVED] >= app->saved.count)
    app->pos[SAVED]--;
  if (!keep || !exists)
    strcpy(app->notice, keep ? "Saved" : "Removed from saved");
  queue_bus_saved_changed();
  return NULL;
}

static void start_autoplay(App *app, const Track *t, bool local_only) {
  cancel_sequence(app);
  bool pick = false;
  for (size_t i = app->queue.count; i > 0; i--) {
    bool match = !strcmp(app->queue.tracks[i - 1].id, t->id);
    if (match && app->queue.kind[i - 1] == '+')
      pick = true;
    if (match || app->queue.kind[i - 1] != '+')
      queue_remove(&app->queue, i - 1);
  }
  queue_insert(&app->queue, 0, *t, pick ? '+' : '*');
  app->order =
      (Order){.shuffle = app->order.shuffle, .repeat = app->order.repeat};
  strcpy(app->watch_seed, t->id);
  app->waiting = false;
  app->pos[QUEUE] = 0;
  store_queue(app);
  watch_start(t->id);
  open_song(app, t, 0, local_only);
}

static const char *play_tracks(App *app, const Track *tracks, size_t count,
                               size_t index, const Playlist *playlist) {
  Sequence draft;
  size_t selected;
  const char *error =
      sequence_prepare(&draft, tracks, count, index, playlist, &selected);
  if (error)
    return error;
  Queue *next = calloc(1, sizeof *next);
  if (!next) {
    sequence_free(&draft);
    return "Cannot allocate playlist queue";
  }
  size_t row = sequence_seed(&draft, next, selected, playlist);
  if (row >= next->count || !state_store(next, NULL)) {
    sequence_free(&draft);
    free(next);
    return "Cannot save playlist queue";
  }
  // Commit the staged queue before changing playback or cancelling previous
  // work. A failed allocation/store leaves the existing playback unchanged.
  cancel_sequence(app);
  watch_queue_cancel();
  *app->watch_seed = 0;
  app->waiting = false;
  app->sequence = draft;
  app->queue = *next;
  free(next);
  app->order =
      (Order){.shuffle = app->order.shuffle, .repeat = app->order.repeat};
  queue_bus_changed();
  play_entry(app, row);
  return playback_active() ? NULL : "Cannot start playlist playback";
}

const char *app_play_tracks(App *app, const Track *tracks, size_t count,
                            size_t index) {
  return play_tracks(app, tracks, count, index, NULL);
}

const char *app_play_playlist(App *app, PlaylistId id, size_t physical_index) {
  const Playlist *p = playlist_get_const(&app->playlists, id);
  if (!p)
    return "Playlist not found";
  return play_tracks(app, p->tracks, p->count, physical_index, p);
}

static const char *bus_download(void *ctx, const Track *t, const char *dir,
                                const char *name) {
  App *app = ctx;
  if (download_active())
    return QUEUE_INTERFACE ".Error.Busy";
  Track choice = resolve_track(app, *t, queue_find(&app->queue, t->id));
  if (!download_start(&choice, dir, name, app->notice, sizeof app->notice))
    return QUEUE_INTERFACE ".Error.DownloadFailed";
  return NULL;
}

static const char *bus_command(void *ctx, enum QueueAction action,
                               const Track *t, size_t from, size_t to) {
  App *app = ctx;
  const char *storage = QUEUE_INTERFACE ".Error.Storage";
  switch (action) {
  case SAVE_ID:
  case UNSAVE_ID:
    return set_saved(app,
                     resolve_track(app, *t, queue_find(&app->queue, t->id)),
                     action == SAVE_ID);
  case START_AUTOPLAY:
  case PLAY_LOCAL:
  case PLAY_SAVED: {
    Track seed = action == START_AUTOPLAY
                     ? resolve_track(app, *t, queue_find(&app->queue, t->id))
                     : *t;
    start_autoplay(app, &seed, action == PLAY_LOCAL);
    return playback_active() ? NULL : QUEUE_INTERFACE ".Error.Playback";
  }
  case CLEAR_QUEUE:
    return clear_queue(app) ? NULL : storage;
  case MOVE_ENTRY:
    return move_entry(app, from, to) ? NULL : storage;
  case REMOVE_AT:
    return remove_entry(app, from) ? NULL : storage;
  case PLAY_AT:
    break;
  case ADD_ID:
  case NEXT_ID:
  case PLAY_ID:
    from = queue_find(&app->queue, t->id);
    if (action != PLAY_ID || from == app->queue.count) {
      const char *error =
          enqueue_track(app, resolve_track(app, *t, from), action == NEXT_ID);
      if (error || action != PLAY_ID)
        return error;
      from = queue_find(&app->queue, t->id);
    }
    break;
  }
  if (from < app->queue.count &&
      sequence_track_hidden(app, app->queue.tracks[from].id))
    return QUEUE_INTERFACE ".Error.Hidden";
  *app->order.priority = 0;
  play_entry(app, from);
  return playback_active() ? NULL : QUEUE_INTERFACE ".Error.Playback";
}

static void play_selection(App *app, const Track *selected) {
  if (app->views.current == QUEUE) {
    *app->order.priority = 0;
    play_entry(app, app->pos[QUEUE]);
    return;
  }
  if (app->views.current == PLAYLISTS) {
    const Playlist *p = app_playlist(app);
    const char *error =
        p ? app_play_playlist(
                app, p->id, app_playlist_physical(app, p, app->pos[PLAYLISTS]))
          : "Playlist not found";
    if (error)
      snprintf(app->notice, sizeof app->notice, "%s", error);
    return;
  }
  if (app->views.current == CATALOG) {
    const CatalogPage *p = catalog_current(app);
    if (p && (p->kind == BROWSE_ALBUM || p->kind == BROWSE_PLAYLIST)) {
      const char *error = app_play_tracks(app, p->result.tracks,
                                          p->result.count, app->pos[CATALOG]);
      if (error)
        snprintf(app->notice, sizeof app->notice, "%s", error);
      return;
    }
  }
  start_autoplay(app, selected, app->views.current == LOCAL);
}

static void prune_hidden_queue(App *app) {
  if (!sequence_prune_hidden(&app->sequence, &app->queue, &app->order,
                             sequence_playlist(app)))
    return;
  if (app->pos[QUEUE] >= app->queue.count)
    app->pos[QUEUE] = app->queue.count ? app->queue.count - 1 : 0;
  store_queue(app);
}

static void previous_track(App *app) {
  prune_hidden_queue(app);
  size_t i = order_previous(&app->queue, &app->order, true);
  if (i < app->queue.count)
    play_entry(app, i);
  else
    strcpy(app->notice, "No previous song");
}

static void wait_recommendations(App *app) {
  // Like the existing radio path, mark a user/natural skip as waiting instead
  // of playing something unrelated. The worker is only started at exhaustion.
  if (!app->sequence.waiting) {
    playback_stop();
    mpris_stop();
    app->sequence.waiting = true;
  }
}

static void advance_sequence(App *app) {
  Sequence *s = &app->sequence;
  const Playlist *p = sequence_playlist(app);
  if (sequence_refill(s, &app->queue, &app->order, p)) {
    store_queue(app);
    size_t i = order_next(&app->queue, &app->order, false, true);
    if (i < app->queue.count) {
      play_entry(app, i);
      return;
    }
  }
  if (app->order.repeat == REPEAT_ALL) {
    // If repeat was enabled while a recommendation lookup was outstanding,
    // cancel that lookup; repeat the original playlist instead.
    if (s->pending) {
      recommend_cancel();
      sequence_failed(s);
    }
    size_t i = sequence_repeat(s, &app->queue, &app->order, p);
    if (i < app->queue.count) {
      if (app->order.shuffle)
        i = order_next(&app->queue, &app->order, false, true);
      store_queue(app);
      play_entry(app, i);
      return;
    }
  } else if (app->order.repeat == REPEAT_OFF) {
    if (s->pending) {
      wait_recommendations(app);
      return;
    }
    if (sequence_can_recommend(s, app->order.current)) {
      sequence_request(s, app->order.current);
      if (recommend_start(s->seed)) {
        wait_recommendations(app);
        return;
      }
      sequence_failed(s);
    }
  }
  strcpy(app->notice, "End of playlist");
}

static void advance_track(App *app) {
  prune_hidden_queue(app);
  size_t i = order_next(&app->queue, &app->order, false, true);
  if (sequence_active(&app->sequence)) {
    if (i < app->queue.count)
      play_entry(app, i);
    else
      advance_sequence(app);
    return;
  }
  if (i == app->queue.count && watch_pending()) {
    playback_stop();
    mpris_stop();
    app->waiting = true;
    strcpy(app->notice, "Loading the Up next queue...");
    return;
  }
  app->waiting = false;
  if (app->queue.count && i == app->queue.count &&
      app->order.repeat == REPEAT_ALL) {
    i = order_next(&app->queue, &app->order, true, true);
    play_entry(app, i);
    app->order.cycle = app->order.used;
    return;
  }
  if (i < app->queue.count)
    play_entry(app, i);
  else
    strcpy(app->notice, app->queue.count ? "End of queue" : "Queue empty");
}

static void set_paused(App *app, bool pause) {
  if (playback_active()) {
    playback_pause(pause);
  } else if (!pause) {
    if (playback_current()) {
      Track t = *playback_current();
      open_song(app, &t, player.ms, false);
    } else if (*app->session.track.id) {
      open_song(app, &app->session.track, app->session.ms, false);
    } else if (app->queue.count)
      advance_track(app);
  }
}

static void stop_track(App *app) {
  cancel_sequence(app);
  strcpy(app->notice, "Stopped");
  app_checkpoint(app, true);
  playback_stop();
  mpris_stop();
  app->waiting = false;
}

static void mpris_next(void *ctx) { advance_track(ctx); }
static void mpris_previous(void *ctx) { previous_track(ctx); }
static void mpris_pause(void *ctx, bool pause) { set_paused(ctx, pause); }
static void mpris_stop_cb(void *ctx) { stop_track(ctx); }

// In a list the cursor selects a track. In Lyrics it selects the top row.
bool app_navigate(int c, size_t *index, size_t last, int page) {
  size_t step = page > 0 ? (size_t)page : 1;
  switch (c) {
  case 'g':
  case KEY_HOME:
    *index = 0;
    break;
  case 'G':
  case KEY_END:
    *index = last;
    break;
  case 'k':
  case KEY_UP:
    if (*index)
      (*index)--;
    break;
  case 'j':
  case KEY_DOWN:
    if (*index < last)
      (*index)++;
    break;
  case KEY_PGUP:
    *index = *index > step ? *index - step : 0;
    break;
  case KEY_PGDOWN:
    *index = *index + step < last ? *index + step : last;
    break;
  default:
    return false;
  }
  return true;
}

void app_input(App *app, int c) {
  if (app->help) {
    switch (c) {
    case '?':
    case 27:
    case 'q':
      app->help = false;
      break;
    case 'j':
    case KEY_DOWN:
      app->help_top++;
      break;
    case 'k':
    case KEY_UP:
      if (app->help_top)
        app->help_top--;
      break;
    case KEY_PGUP:
      app->help_top = app->help_top > (size_t)app->term.page
                          ? app->help_top - app->term.page
                          : 0;
      break;
    case KEY_PGDOWN:
      app->help_top += app->term.page;
      break;
    case 'g':
    case KEY_HOME:
      app->help_top = 0;
      break;
    case 'G':
    case KEY_END:
      app->help_top = 1000; /* Clamped by the renderer. */
      break;
    }
    return;
  }
  *app->notice = 0;
  if (playlist_dialog_key(app, c))
    return;
  if (app->dialog.open) {
    dialog_key(&app->dialog, c, app->notice, sizeof app->notice);
    return;
  }
  if (app->search.editing) {
    if (search_edit(&app->search, c))
      run_search(app);
    return;
  }

  if (catalog_key(app, c))
    return;
  if (playlist_directory(app) && playlist_ui_key(app, c, NULL))
    return;
  List list = app_view(app);
  size_t *index = &app->pos[app->views.current];
  size_t last = list.count ? list.count - 1 : 0;
  if (app->views.current == LYRICS)
    last = app->lyrics.rows > (size_t)app->term.page
               ? app->lyrics.rows - (size_t)app->term.page
               : 0;
  if (*index > last)
    *index = last;
  if (app_navigate(c, index, last, app->term.page))
    return;
  const Track *selected = list.count ? &list.tracks[*index] : NULL;
  if (playlist_ui_key(app, c, selected))
    return;
  switch (c) {
  case 'i':
    if (selected && *selected->artist_id) {
      const char *error = app_browse_page(
          app, BROWSE_ARTIST, selected->artist_id, NULL, selected->artists);
      if (error)
        snprintf(app->notice, sizeof app->notice, "%s", error);
    } else
      strcpy(app->notice,
             "Artist reference unavailable; I opens an artist by ID");
    break;
  case 'I':
    playlist_prompt(app, PL_DIALOG_ARTIST, NULL);
    break;
  case 'o':
    if (selected && *selected->album_id) {
      const char *error = app_browse_page(app, BROWSE_ALBUM, selected->album_id,
                                          NULL, selected->album);
      if (error)
        snprintf(app->notice, sizeof app->notice, "%s", error);
    } else
      strcpy(app->notice,
             "Album reference unavailable; O opens an album by ID");
    break;
  case 'O':
    playlist_prompt(app, PL_DIALOG_ALBUM, NULL);
    break;
  case '?':
    app->help = true;
    app->help_top = 0;
    break;
  case 'Q':
    views_queue(&app->views);
    break;
  case 'L':
    views_lyrics(&app->views);
    break;
  case 'a':
  case 'p':
    if (selected)
      enqueue_track(app, *selected, c == 'p');
    break;
  case 'n':
    advance_track(app);
    break;
  case 'b':
    previous_track(app);
    break;
  case 'z':
    app->order.shuffle = !app->order.shuffle;
    strcpy(app->notice, app->order.shuffle ? "Shuffle on" : "Shuffle off");
    break;
  case 'R':
    app->order.repeat = (app->order.repeat + 1) % 3;
    strcpy(app->notice, app->order.repeat == REPEAT_ONE   ? "Repeat one"
                        : app->order.repeat == REPEAT_ALL ? "Repeat all"
                                                          : "Repeat off");
    break;
  case 'J':
    if (app->views.current == QUEUE && *index < last)
      move_entry(app, *index, *index + 1);
    break;
  case 'K':
    if (app->views.current == QUEUE && *index > 0)
      move_entry(app, *index, *index - 1);
    break;
  case 'r':
    if (app->views.current == LYRICS) {
      lyrics_toggle_roman(&app->lyrics, app->notice, sizeof app->notice);
      break;
    }
    // fall through
  case KEY_DELETE:
    if (app->views.current == QUEUE && selected)
      remove_entry(app, *index);
    break;
  case 'C':
    if (app->views.current == QUEUE)
      clear_queue(app);
    break;
  case 'd':
    if (app->views.current != LYRICS)
      dialog_open(&app->dialog, selected, app->notice, sizeof app->notice);
    break;
  case 'D':
    if (download_active()) {
      download_cancel();
      queue_bus_download_done(QUEUE_INTERFACE ".Error.Cancelled");
      strcpy(app->notice, "Download cancelled");
    }
    break;
  case ' ':
    set_paused(app, playback_current() && !player.paused);
    break;
  case KEY_LEFT:
  case '<':
    playback_seek(player.ms - 10000);
    break;
  case KEY_RIGHT:
  case '>':
    playback_seek(player.ms + 10000);
    break;
  case '+':
  case '=':
    playback_volume(player.volume + 5);
    break;
  case '-':
    playback_volume(player.volume - 5);
    break;
  case 'l':
    toggle_local(app);
    break;
  case 'x':
    stop_track(app);
    break;
  case 'q':
    term_stop();
    break;
  case '/':
    search_begin_edit(&app->search);
    break;
  case 9:
    views_cycle(&app->views);
    break;
  case 13:
  case 10:
    if (selected)
      play_selection(app, selected);
    break;
  case 's':
    if (selected)
      set_saved(app, *selected,
                app_saved_index(app, selected) == app->saved.count);
    break;
  }
}

void app_start(App *app, bool start_local) {
  srand((unsigned)time(NULL) ^ (unsigned)getpid());
  if (!state_load(&app->queue, &app->saved))
    strcpy(app->notice, "Could not restore all queue or saved entries");
  const char *playlist_error = playlist_load(&app->playlists);
  if (playlist_error)
    snprintf(app->notice, sizeof app->notice, "%s", playlist_error);
  app->session.volume = player.volume;
  if (!session_load(&app->session))
    strcpy(app->notice, "Cannot restore ~/.cache/ytm/state");
  player.volume = app->session.volume;
  app->order.shuffle = app->session.shuffle;
  app->order.repeat = app->session.repeat;
  queue_bus_init(&app->queue, &app->order, &app->saved, app, bus_command,
                 bus_download);
  app_library_init(app);
  mpris_init(&app->order, app, mpris_next, mpris_previous, mpris_pause,
             mpris_stop_cb);
  if (!app->search.results.count && *app->session.track.id) {
    size_t i = queue_find(&app->queue, app->session.track.id);
    if (i < app->queue.count)
      app->pos[QUEUE] = i;
    order_play(&app->order, &app->session.track);
    playback_restore(&app->session.track, app->session.ms, app->session.total);
    mpris_set_track(&app->session.track);
  }
  if (app->search.results.count)
    start_autoplay(app, &app->search.results.tracks[0], false);
  else if (start_local)
    toggle_local(app);
  else if (*app->search.query)
    run_search(app);
  else if (playback_current())
    views_queue(&app->views);
  else
    app->search.editing = true;
}

const char *app_import_playlist(App *app, const char *input) {
  char source[BROWSE_ID_SIZE];
  if (!browse_playlist_id(input, source))
    return "Enter a YouTube playlist URL or list ID";
  if (app->metadata_action != META_NONE || browse_pending())
    return "Metadata request already running";
  for (size_t i = 0; i < app->playlists.count; i++)
    if (!strcmp(app->playlists.items[i].source, source))
      return "Playlist already imported; refresh it instead";
  if (!browse_start(BROWSE_PLAYLIST, source, NULL))
    return "Cannot start playlist lookup";
  app->metadata_action = META_IMPORT;
  snprintf(app->notice, sizeof app->notice, "Importing playlist metadata...");
  return NULL;
}

const char *app_refresh_playlist(App *app, PlaylistId id) {
  const Playlist *p = playlist_get_const(&app->playlists, id);
  if (!p || !*p->source)
    return "Select an imported playlist to refresh";
  if (app->metadata_action != META_NONE || browse_pending())
    return "Metadata request already running";
  if (!browse_start(BROWSE_PLAYLIST, p->source, NULL))
    return "Cannot start playlist refresh";
  app->metadata_action = META_REFRESH;
  app->metadata_playlist = id;
  snprintf(app->notice, sizeof app->notice, "Refreshing playlist metadata...");
  return NULL;
}

const char *app_browse_page(App *app, enum BrowseKind kind, const char *id,
                            const char *params, const char *title) {
  if (app->metadata_action != META_NONE || browse_pending())
    return "Metadata request already running";
  enum BrowseKind request_kind = kind;
  char album_list[BROWSE_ID_SIZE];
  if (kind == BROWSE_ALBUM && browse_playlist_id(id, album_list) &&
      !strncmp(album_list, "OLAK5uy_", 8)) {
    request_kind = BROWSE_PLAYLIST;
    id = album_list;
  }
  if (!browse_start(request_kind, id, params))
    return "Invalid browse reference or lookup unavailable";
  app->metadata_action = META_VISIT;
  app->metadata_kind = kind;
  snprintf(app->metadata_title, sizeof app->metadata_title, "%s",
           title ? title : "");
  snprintf(app->notice, sizeof app->notice, "Loading %s metadata...",
           catalog_kind_name(kind));
  return NULL;
}

static bool poll_metadata(App *app) {
  BrowseResult result = {0};
  if (app->metadata_action == META_NONE || !browse_poll(&result))
    return false;
  const enum MetadataAction action = app->metadata_action;
  PlaylistId id = app->metadata_playlist;
  bool remote = app->metadata_bus;
  app->metadata_bus = false;
  app->metadata_action = META_NONE;
  app->metadata_playlist = 0;
  const char *error = *result.error ? result.error : NULL;
  const char *bus_error_name =
      error ? QUEUE_INTERFACE ".Error.LookupFailed" : NULL;
  if (action == META_VISIT) {
    if (error) {
      snprintf(app->notice, sizeof app->notice, "%s", error);
      if (remote)
        library_bus_complete(bus_error_name, 0);
    } else if (remote) {
      app_library_publish_browse(app, &result);
      *app->notice = 0;
    } else {
      catalog_accept(app, &result, app->metadata_kind, app->metadata_title);
      *app->notice = 0;
    }
    browse_free(&result);
    return true;
  }
  if (!error) {
    if (action == META_IMPORT)
      error = playlist_snapshot(&app->playlists, result.title, result.id,
                                result.tracks, result.count, &id);
    else
      error = playlist_refresh(&app->playlists, id, result.id, result.tracks,
                               result.count);
    if (error)
      bus_error_name = app_library_model_error(error);
  }
  if (error)
    snprintf(app->notice, sizeof app->notice, "%s", error);
  else {
    library_bus_changed(id);
    if (!remote && action == META_IMPORT && app->views.current == PLAYLISTS)
      playlist_open(app, id);
    const Playlist *p = playlist_get_const(&app->playlists, id);
    snprintf(app->notice, sizeof app->notice, "%s: %zu tracks, %zu hidden",
             action == META_IMPORT ? "Imported" : "Refreshed", result.count,
             p ? playlist_hidden_rows(p) : 0);
  }
  if (remote)
    library_bus_complete(bus_error_name, id);
  browse_free(&result);
  return true;
}

static bool poll_playback(App *app) {
  bool finished;
  enum SaveStatus status;
  if (!playback_poll(app->notice, sizeof app->notice, &finished, &status))
    return false;
  if (status != SAVE_NONE) {
    queue_bus_download_done(
        status == SAVE_OK ? NULL : QUEUE_INTERFACE ".Error.DownloadFailed");
    if (status == SAVE_OK)
      refresh_local(app);
  }
  const Track *now = playback_current();
  if (now) {
    mpris_set_track(now);
    if (app_saved_index(app, now) < app->saved.count)
      set_saved(app, *now, true);
    // Cache hits skip the player request that resolves --video metadata.
    size_t i = queue_find(&app->queue, now->id);
    if (i < app->queue.count &&
        memcmp(&app->queue.tracks[i], now, sizeof *now)) {
      app->queue.tracks[i] = *now;
      store_queue(app);
    }
  } else if (!playback_active())
    mpris_stop();
  if (finished) {
    app->session.ms = 0;
    app_checkpoint(app, true);
    size_t i = queue_find(&app->queue, app->order.current);
    if (app->order.repeat == REPEAT_ONE && i < app->queue.count &&
        !sequence_track_hidden(app, app->order.current))
      play_entry(app, i);
    else
      advance_track(app);
  }
  return true;
}

static bool poll_up_next(App *app) {
  Watch *loaded = calloc(1, sizeof *loaded);
  if (!loaded || !watch_poll(loaded)) {
    free(loaded);
    return false;
  }
  if (!strcmp(loaded->id, app->watch_seed)) {
    queue_append(&app->queue, &loaded->queue, '*');
    queue_append(&app->queue, &loaded->recommended, '~');
    store_queue(app);
    if (app->waiting && !playback_active())
      advance_track(app);
    else if (*loaded->error)
      snprintf(app->notice, sizeof app->notice, "Up next queue: %.200s",
               loaded->error);
  }
  watch_free(loaded);
  free(loaded);
  return true;
}

static bool poll_recommendations(App *app) {
  Sequence *s = &app->sequence;
  if (!s->pending)
    return false;
  bool resume = s->waiting && !playback_active();
  if (app->order.repeat != REPEAT_OFF) {
    recommend_cancel();
    sequence_failed(s);
    if (resume) {
      size_t i = queue_find(&app->queue, app->order.current);
      if (app->order.repeat == REPEAT_ONE && i < app->queue.count &&
          !sequence_track_hidden(app, app->order.current))
        play_entry(app, i);
      else
        advance_track(app);
    }
    return true;
  }
  Watch *result = calloc(1, sizeof *result);
  if (!result || !recommend_poll(result)) {
    free(result);
    return false;
  }
  // A queue selection/previous command may already have started playback.
  // open_song clears waiting, so a late result cannot interrupt that song.
  s->waiting = false;
  if (sequence_recommend(s, &app->queue, &app->order, result,
                         sequence_playlist(app)))
    store_queue(app);
  if (resume)
    advance_track(app);
  watch_free(result);
  free(result);
  return true;
}

static bool poll_remote_controls(const App *app) {
  bool can_play =
      *app->session.track.id || app->queue.count || playback_current();
  bool wrap = app->order.repeat == REPEAT_ALL;
  bool can_next =
      order_next(&app->queue, &app->order, wrap, false) < app->queue.count ||
      watch_pending() ||
      (sequence_active(&app->sequence) &&
       (app->sequence.next < app->sequence.count ||
        (app->order.repeat == REPEAT_OFF &&
         (app->sequence.pending ||
          sequence_can_recommend(&app->sequence, app->order.current)))));
  bool can_previous = order_previous(&app->queue, (Order *)&app->order, false) <
                      app->queue.count;
  return mpris_poll(can_play, can_next, can_previous);
}

bool app_poll(App *app) {
  // Poll every source even when another has already requested a redraw.
  bool dirty = false;
  if (poll_playback(app))
    dirty = true;
  if (poll_metadata(app))
    dirty = true;
  if (poll_up_next(app))
    dirty = true;
  if (poll_recommendations(app))
    dirty = true;
  if (lyrics_poll_state(&app->lyrics))
    dirty = true;
  if (poll_remote_controls(app))
    dirty = true;
  app_checkpoint(app, false);
  return dirty;
}

void app_close(App *app) {
  app_checkpoint(app, true);
  download_cancel();
  playback_stop();
  mpris_close();
  watch_cancel();
  cancel_sequence(app);
  lyrics_free(&app->lyrics);
  browse_cancel();
  browse_free(&app->bus_catalog);
  catalog_free(&app->catalog);
  free(app->playlist_filtered);
  playlist_free(&app->playlists);
}
