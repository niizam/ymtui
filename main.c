#define _XOPEN_SOURCE 700
#include "engine.h"
#include "mpris.h"
#include "playback.h"
#include "queue_bus.h"
#include "roman.h"
#include "state.h"
#include "tracks.h"
#include "views.h"
#include "watch.h"
#include <curl/curl.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#define RESET "\033[0m"
#define RED "\033[1;91m"
#define DIM "\033[90m"
#define BOLD "\033[1m"
#define SELECT "\033[1;97;48;5;24m"
#define QUERY 512
static Results songs, saved, downloads;
// Explicit picks precede the web client's Up next queue, then recommendations.
static Queue queue;
static Views views;
static size_t pos[LYRICS + 1];
// The watch queue request belongs to the track the user started last.
static char watch_seed[12];
static bool waiting;
static Watch loaded, lyrics;
static char lyrics_id[12];
static bool lyrics_failed;
static bool romanized;
static char roman_error[160];
static struct RomanCache {
  struct RomanCache *next;
  char id[12];
  char *original, *text;
} *roman_cache;
static Order order;
static Session session;
static bool editing, plain, start_local;
static bool dialog;
static Track choice;
static char folder[PATH_MAX], filename[NAME_MAX + 1], dialog_error[160];
static bool edit_name;
static size_t cursor[2];
static char query[QUERY], draft[QUERY], notice[256];
static int rows, cols, page;
static struct termios original;
static volatile sig_atomic_t stop, resize, suspend_ui;
static void handle(int s) {
  if (s == SIGWINCH || s == SIGCONT)
    resize = 1;
  else if (s == SIGTSTP)
    suspend_ui = 1;
  else
    stop = 1;
}
static void restore(void) {
  tcsetattr(0, TCSANOW, &original);
  fputs(RESET "\033[?25h\033[?1049l", stdout);
  fflush(stdout);
}
static int enter(void) {
  struct termios raw = original;
  raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
  raw.c_iflag &= ~(IXON | ICRNL);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (tcsetattr(0, TCSANOW, &raw))
    return -1;
  fputs("\033[?1049h\033[?25l", stdout);
  return 0;
}
static void style(const char *s) {
  if (!plain || !strcmp(s, RESET))
    fputs(s, stdout);
  else if (!strcmp(s, SELECT))
    fputs("\033[7m", stdout);
}
static void line(int n) {
  style(RESET);
  printf("\033[%d;1H\033[2K", n);
}
// Treat remote metadata as text even when it contains terminal controls.
static int render(const char *s, int width) {
  int initial = width;
  mbstate_t state = {0};
  while (*s && width > 0) {
    wchar_t wc;
    size_t n = mbrtowc(&wc, s, MB_CUR_MAX, &state);
    if (n == (size_t)-2)
      break;
    if (n == (size_t)-1) {
      n = 1;
      wc = L'?';
      state = (mbstate_t){0};
    }
    int w = wcwidth(wc);
    if (w > width)
      break;
    if (w < 0 || wc == L'?') {
      putchar('?');
      w = 1;
    } else
      fwrite(s, 1, n, stdout);
    width -= w;
    s += n;
  }
  return initial - width;
}
static void field(const char *s, int width) {
  width -= render(s, width);
  while (width-- > 0)
    putchar(' ');
}
typedef struct {
  Track *tracks;
  size_t count;
} List;
static List view(void) {
  if (views.current == QUEUE)
    return (List){queue.tracks, queue.count};
  if (views.current == LYRICS)
    return (List){NULL, 0};
  Results *r = views.current == LOCAL   ? &downloads
               : views.current == SAVED ? &saved
                                        : &songs;
  return (List){r->tracks, r->count};
}
static void refresh_local(void) {
  playback_library(&downloads);
  if (pos[LOCAL] >= downloads.count)
    pos[LOCAL] = downloads.count ? downloads.count - 1 : 0;
}
static void toggle_local(void) {
  if (views.current == LOCAL) {
    views.current = SONGS;
    return;
  }
  views.current = LOCAL;
  refresh_local();
}
static size_t index_saved(const Track *t) {
  return track_index(saved.tracks, saved.count, t->id);
}
static struct RomanCache *roman_cached(void) {
  if (!lyrics.lyrics)
    return NULL;
  for (struct RomanCache *c = roman_cache; c; c = c->next)
    if (!strcmp(c->id, lyrics_id) && !strcmp(c->original, lyrics.lyrics))
      return c;
  return NULL;
}
static void roman_fetch(void) {
  *roman_error = 0;
  if (!roman_start(lyrics.lyrics))
    strcpy(roman_error, "Romanization failed: cannot start request");
}
static void toggle_roman(void) {
  if (romanized) {
    // On failure, return to the original lyrics. Pressing r again retries.
    romanized = false;
    *roman_error = 0;
    return;
  }
  if (lyrics_pending()) {
    strcpy(notice, "Lyrics are still loading");
    return;
  }
  if (!lyrics.lyrics || !*lyrics.lyrics) {
    strcpy(notice, "No lyrics to romanize");
    return;
  }
  if (!roman_has_cjk(lyrics.lyrics, strlen(lyrics.lyrics))) {
    romanized = false;
    *roman_error = 0;
    strcpy(notice, "No CJK lyrics to romanize");
    return;
  }
  romanized = true;
  if (!roman_cached() && !roman_pending())
    roman_fetch();
}
// Fit one row, preferring a word boundary when possible.
static const char *wrap_lyric(const char *text, const char *end, int width) {
  const char *p = text, *space = NULL;
  int used = 0;
  while (p < end) {
    wchar_t wc;
    int n = mbtowc(&wc, p, (size_t)(end - p));
    if (n <= 0) {
      n = 1;
      wc = L'?';
    }
    int w = wcwidth(wc);
    if (w < 0)
      w = 1;
    if (used + w > width && p > text)
      break;
    if (wc == L' ')
      space = p;
    used += w;
    p += n;
  }
  return p < end && space && space > text ? space : p;
}

static size_t lyric_rows;
static void draw_lyrics(void) {
  const char *text = lyrics.lyrics;
  const char *status = lyrics_pending()  ? "Loading lyrics..."
                       : !*lyrics_id     ? "Play a song to see its lyrics."
                       : lyrics_failed   ? "Cannot load lyrics"
                       : !text || !*text ? "No lyrics available"
                                         : NULL;
  if (!status && romanized) {
    struct RomanCache *c = roman_cached();
    if (c)
      text = c->text;
    else if (roman_pending())
      status = "Romanizing...";
    else if (*roman_error)
      status = roman_error;
  }
  int width = cols - 4;
  size_t row = 0, top = pos[LYRICS];
  lyric_rows = 0;
  for (int i = 0; i < page; i++)
    line(i + 4);
  if (status) {
    line(4);
    style(DIM);
    printf("  ");
    field(status, cols - 3);
    for (int i = 1; i < page; i++)
      line(i + 4);
    return;
  }
  while (*text) {
    const char *end = strchr(text, '\n');
    if (!end)
      end = text + strlen(text);
    do {
      const char *cut = wrap_lyric(text, end, width);
      if (row >= top && row < top + (size_t)page) {
        line((int)(row - top) + 4);
        printf("  ");
        const char *q = text;
        while (q < cut) {
          wchar_t wc;
          int n = mbtowc(&wc, q, (size_t)(cut - q));
          if (n <= 0 || (unsigned char)*q < 32 || *q == 127) {
            n = n <= 0 ? 1 : n;
            putchar(' ');
          } else
            fwrite(q, 1, (size_t)n, stdout);
          q += n;
        }
      }
      row++;
      text = cut;
      while (text < end && *text == ' ')
        text++;
    } while (text < end);
    if (*text == '\n')
      text++;
  }
  if (*lyrics.source) {
    if (row >= top && row + 1 < top + (size_t)page) {
      line((int)(row + 1 - top) + 4);
      style(DIM);
      printf("  ");
      field(lyrics.source, cols - 3);
    }
    row += 2;
  }
  lyric_rows = row;
  for (size_t i = row > top ? row - top : 0; i < (size_t)page; i++)
    line((int)i + 4);
}
static size_t previous_char(const char *text, size_t i) {
  if (i)
    i--;
  while (i && ((unsigned char)text[i] & 0xc0) == 0x80)
    i--;
  return i;
}
static size_t next_char(const char *text, size_t i) {
  if (text[i])
    i++;
  while (((unsigned char)text[i] & 0xc0) == 0x80)
    i++;
  return i;
}

static void draw_tabs(void) {
  line(1);
  style(RED);
  printf(" ymtui ");
  style(views.current == SONGS ? BOLD : DIM);
  printf("%cSongs %zu ", views.current == SONGS ? '>' : ' ', songs.count);
  style(views.current == SAVED ? BOLD : DIM);
  printf("%cSaved %zu ", views.current == SAVED ? '>' : ' ', saved.count);
  style(views.current == LOCAL ? BOLD : DIM);
  printf("%cLocal", views.current == LOCAL ? '>' : ' ');
  style(views.current == QUEUE ? BOLD : DIM);
  printf(" %cQueue", views.current == QUEUE ? '>' : ' ');
  if (cols >= 47)
    printf(" %zu", queue.count);
  style(views.current == LYRICS ? BOLD : DIM);
  printf(" %cLyrics", views.current == LYRICS ? '>' : ' ');
  if (cols >= 76) {
    style(BOLD);
    printf("  %s%s", order.shuffle ? "Shuffle " : "",
           order.repeat == REPEAT_ONE   ? "Repeat 1"
           : order.repeat == REPEAT_ALL ? "Repeat all"
                                        : "");
  }
}

static const char *view_title(void) {
  if (editing)
    return draft;
  switch (views.current) {
  case QUEUE:
    return "> current   + pick   * Up next   ~ recommended";
  case LYRICS:
    return romanized && roman_cached() ? "Romanized lyrics   r original"
                                       : "Lyrics of the current track";
  case LOCAL:
    return "Local downloads";
  case SAVED:
    return "Saved songs";
  case SONGS:
    return query;
  }
  return "";
}

static int draw_search_bar(void) {
  line(2);
  style(RED);
  printf("  / ");
  style(RESET);
  const char *text = view_title();
  if (!*text && !editing) {
    style(DIM);
    text = "Search songs and artists";
  }
  // Keep the insertion point visible when typing a long query.
  if (editing) {
    int width = 0;
    size_t start = strlen(text);
    while (start) {
      size_t prev = previous_char(text, start);
      wchar_t wc;
      int w = mbtowc(&wc, text + prev, start - prev) > 0 ? wcwidth(wc) : 1;
      width += w > 0 ? w : 1;
      if (width > cols - 6)
        break;
      start = prev;
    }
    text += start;
  }
  return render(text, cols - 5);
}

static const char *empty_message(void) {
  if (views.current == QUEUE)
    return watch_pending() ? "Loading the Up next queue..."
                           : "Nothing queued. Press a on a song to add it.";
  if (views.current == SAVED)
    return "Press s on a song to save it.";
  if (views.current == LOCAL)
    return "No downloads found in YMTUI_LIBRARY";
  if (searching(UI_SEARCH))
    return "Searching YouTube Music...";
  if (*songs.error)
    return songs.error;
  return *query ? "No songs found. Try another search."
                : "Type a query and press Enter.";
}

static void draw_content(List v, size_t cur) {
  line(3);
  style(DIM);
  if (views.current == LYRICS) {
    const Track *now = playback_current();
    printf("  ");
    field(now          ? now->title
          : *lyrics_id ? lyrics_id
                       : "Nothing playing",
          cols - 3);
    draw_lyrics();
    return;
  }
  int left = cols - 14, artist = cols >= 62 ? left / 3 : 0,
      album = cols >= 100 ? left / 4 : 0, title = left - artist - album;
  size_t first = cur / (size_t)page * page;
  printf("    ");
  field("TITLE", title);
  field("ARTIST", artist);
  field("ALBUM", album);
  printf("TIME");
  for (int i = 0; i < page; i++) {
    line(i + 4);
    size_t k = first + i;
    if (k >= v.count) {
      if (i == 0) {
        style(DIM);
        printf("  ");
        field(empty_message(), cols - 3);
      }
      continue;
    }
    Track *t = &v.tracks[k];
    if (k == cur)
      style(SELECT);
    char marker = ' ';
    if (views.current == QUEUE)
      marker = !strcmp(t->id, order.current) ? '>' : queue.kind[k];
    else if (index_saved(t) < saved.count)
      marker = '*';
    printf(" %c  ", marker);
    field(t->title, title - 1);
    putchar(' ');
    if (artist) {
      field(t->artists, artist - 1);
      putchar(' ');
    }
    if (album) {
      field(t->album, album - 1);
      putchar(' ');
    }
    field(t->duration, 9);
  }
}

static void draw_progress(bool current) {
  line(rows - 3);
  if (current) {
    int sec = player.ms / 1000, total = player.total / 1000;
    char info[80];
    int n = snprintf(info, sizeof info, "  %d:%02d / %d:%02d   Vol %d%%  ",
                     sec / 60, sec % 60, total / 60, total % 60, player.volume);
    printf("%s", info);
    int width = cols - n - 2;
    int filled =
        player.total ? (int)((long long)width * player.ms / player.total) : 0;
    style(RED);
    for (int k = 0; k < filled; k++)
      putchar('=');
    style(DIM);
    for (int k = filled; k < width; k++)
      putchar('-');
  } else
    printf("  Volume %d%%", player.volume);
}

static const char *key_hints(void) {
  if (editing)
    return "Enter search   Esc cancel   ^U clear";
  if (views.current == LYRICS)
    return "j/k scroll  PgUp/PgDn page  g/G top/bottom  r romanize  L or Tab "
           "back";
  if (views.current == QUEUE)
    return "Enter play  J/K move  p next  r remove  C clear  d download  Q "
           "back";
  return "p play next  a add  Q queue  n skip  d download  l local  s save  "
         "Tab saved";
}

static void draw_footer(List v, size_t cur) {
  Track *t = v.count ? &v.tracks[cur] : NULL;
  line(rows - 5);
  style(BOLD);
  if (t) {
    char detail[1100];
    snprintf(detail, sizeof detail, "%s  /  %s%s%s", t->title, t->artists,
             *t->album ? "  /  " : "", t->album);
    printf("  ");
    field(detail, cols - 3);
  }
  line(rows - 4);
  style(DIM);
  const Track *current = playback_current();
  if (current) {
    char now[1100];
    snprintf(now, sizeof now, "%s   %s  /  %s",
             player.paused ? "Paused" : "Playing", current->title,
             current->artists);
    style(BOLD);
    printf("  ");
    field(now, cols - 3);
  } else if (t) {
    printf("  ");
    printf("%s", cols >= 48 ? WATCH : "Video ID  ");
    printf("%s", t->id);
  }
  draw_progress(current != NULL);
  line(rows - 2);
  style(RED);
  if (*notice) {
    printf("  ");
    field(notice, cols - 3);
  } else if (t)
    printf("  %zu / %zu", cur + 1, v.count);
  line(rows - 1);
  style(RESET);
  printf("  ");
  field(key_hints(), cols - 3);
  line(rows);
  style(DIM);
  printf("  ");
  if (editing)
    field("Backspace delete   ^C quit", cols - 3);
  else {
    field(cols >= 66 ? "Space pause  b/n prev/next  z shuffle  R repeat  <> "
                       "seek  +/- vol  x stop  / q"
                     : "Space pause  <> seek  +/- vol  / find  q",
          cols - 3);
  }
}

static void draw_download(void) {
  int w = cols - 4 < 90 ? cols - 4 : 90, margin = (cols - w) / 2,
      top = (rows - 9) / 2 + 1;
  const char *labels[] = {"Download Opus / WebM",
                          choice.title,
                          "Folder",
                          folder,
                          "Filename",
                          filename,
                          dialog_error,
                          "Tab switch   Ctrl-U clear",
                          "Enter save   Esc cancel"};
  int active_row = edit_name ? 5 : 3;
  int caret = 0;
  for (int j = 0; j < 9; j++) {
    printf("\033[%d;%dH", top + j, margin + 1);
    style(SELECT);
    printf("  ");
    if (j == active_row) {
      style(RESET);
      const char *text = labels[j];
      size_t end = cursor[edit_name], start = end;
      int space = w - 5;
      while (start) {
        size_t prev = previous_char(text, start);
        wchar_t ch;
        int width =
            mbtowc(&ch, text + prev, start - prev) > 0 ? wcwidth(ch) : 1;
        if (width < 0)
          width = 1;
        if (width > space)
          break;
        space -= width;
        start = prev;
      }
      caret = margin + 3 + w - 5 - space;
      field(text + start, w - 4);
      style(SELECT);
    } else
      field(labels[j], w - 4);
    printf("  ");
    style(RESET);
  }
  printf("\033[%d;%dH\033[?25h", top + active_row, caret);
}

static void draw(void) {
  struct winsize ws = {0};
  ioctl(1, TIOCGWINSZ, &ws);
  rows = ws.ws_row ? ws.ws_row : 24;
  cols = ws.ws_col ? ws.ws_col : 80;
  page = rows - 9;
  fputs("\033[?25l\033[H", stdout);
  if (cols < 42 || rows < 10) {
    page = 1;
    fputs("\033[2J", stdout);
    field("Resize to 42x10   ^C quit", cols - 1);
    fflush(stdout);
    return;
  }
  List list = view();
  size_t selected = pos[views.current];
  draw_tabs();
  int used = draw_search_bar();
  draw_content(list, selected);
  draw_footer(list, selected);
  if (dialog)
    draw_download();
  style(RESET);
  if (editing) {
    printf("\033[2;%dH", 5 + used);
    fputs("\033[?25h", stdout);
  }
  fflush(stdout);
}
static void search(void) {
  views.current = SONGS;
  pos[SONGS] = 0;
  editing = false;
  start_search(UI_SEARCH, query, &songs);
}
static void checkpoint(bool force) {
  // Keep writes bounded during playback and flush the final position on exit.
  static bool paused;
  const Track *now = playback_current();
  bool changed = session.volume != player.volume ||
                 session.repeat != order.repeat ||
                 session.shuffle != order.shuffle;
  if (now) {
    bool track_changed = strcmp(session.track.id, now->id) != 0;
    int delta = player.ms - session.ms;
    if (track_changed || delta < 0 || delta >= 5000 ||
        paused != player.paused || (player.paused && delta) ||
        (force && delta) || changed) {
      session.track = *now;
      session.ms = player.ms;
      session.total = player.total;
      paused = player.paused;
      changed = true;
    }
  }
  if (!changed && !force)
    return;
  session.volume = player.volume;
  session.repeat = order.repeat;
  session.shuffle = order.shuffle;
  if (!session_store(&session))
    strcpy(notice, "Cannot write ~/.cache/ytm/state");
}
static void open_song(const Track *t, int ms, bool local_only) {
  waiting = false;
  order_play(&order, t);
  if (strcmp(lyrics_id, t->id)) {
    strcpy(lyrics_id, t->id);
    roman_cancel();
    *roman_error = 0;
    watch_free(&lyrics);
    lyrics_failed = !lyrics_start(t->id);
    pos[LYRICS] = 0;
  }
  mpris_stop();
  if (playback_start(t, ms, local_only)) {
    strcpy(notice, "Looking for audio...");
  } else
    strcpy(notice, "Cannot start audio worker");
}

static bool store_queue(void) {
  queue_bus_changed();
  if (state_store(&queue, NULL))
    return true;
  strcpy(notice, "Cannot write ~/.cache/ytm/queue");
  return false;
}
static bool remove_entry(size_t i) {
  if (i >= queue.count)
    return false;
  if (!strcmp(order.current, queue.tracks[i].id))
    order.gap = i;
  else if (i < order.gap)
    order.gap--;
  if (!strcmp(order.priority, queue.tracks[i].id))
    *order.priority = 0;
  queue_remove(&queue, i);
  if (pos[QUEUE] && pos[QUEUE] >= queue.count)
    pos[QUEUE]--;
  return store_queue();
}
static const char *enqueue_track(Track t, bool first) {
  size_t old = queue_find(&queue, t.id), picks = 0;
  for (size_t j = 0; j < queue.count; j++)
    if (queue.kind[j] == '+' && j != old)
      picks++;
  if (picks >= LIMIT || (old == queue.count && queue.count == QUEUE_LIMIT)) {
    strcpy(notice, "Queue full - remove a pick first");
    return QUEUE_INTERFACE ".Error.Full";
  }
  if (!strcmp(order.current, t.id) && old < queue.count) {
    queue.kind[old] = '+';
    strcpy(notice, "Current song kept in queue");
    return store_queue() ? NULL : QUEUE_INTERFACE ".Error.Storage";
  }
  if (old < order.gap)
    order.gap--;
  queue_remove(&queue, old);
  size_t cur = queue_find(&queue, order.current);
  size_t i = cur < queue.count ? cur + 1 : order.gap;
  if (first)
    strcpy(order.priority, t.id);
  else {
    if (!strcmp(order.priority, t.id))
      *order.priority = 0;
    for (size_t j = i; j < queue.count; j++)
      if (queue.kind[j] == '+')
        i = j + 1;
  }
  queue_insert(&queue, i, t, '+');
  pos[QUEUE] = views.current == QUEUE ? i : 0;
  snprintf(notice, sizeof notice, "%s  %.210s",
           first ? "Playing next" : "Queued", t.title);
  return store_queue() ? NULL : QUEUE_INTERFACE ".Error.Storage";
}
static void play_entry(size_t i) {
  if (i >= queue.count)
    return;
  pos[QUEUE] = i;
  open_song(&queue.tracks[i], 0, false);
}
static bool move_entry(size_t from, size_t to) {
  if (from == to)
    return true;
  queue_move(&queue, from, to);
  pos[QUEUE] = to;
  *order.priority = 0;
  return store_queue();
}
static bool clear_queue(void) {
  queue.count = pos[QUEUE] = 0;
  order = (Order){.shuffle = order.shuffle, .repeat = order.repeat};
  watch_cancel();
  *watch_seed = 0;
  waiting = false;
  strcpy(notice, "Queue cleared");
  return store_queue();
}
static Track resolve_track(Track t, size_t index) {
  if (index < queue.count && strcmp(queue.tracks[index].title, t.id))
    return queue.tracks[index];
  if (*t.title)
    return t;
  const Results *lists[] = {&songs, &saved, &downloads};
  for (size_t i = 0; i < sizeof lists / sizeof *lists; i++) {
    const Results *list = lists[i];
    size_t j = track_index(list->tracks, list->count, t.id);
    if (j < list->count)
      return list->tracks[j];
  }
  if (!strcmp(session.track.id, t.id))
    return session.track;
  strcpy(t.title, t.id);
  strcpy(t.duration, "--:--");
  return t;
}
static const char *set_saved(Track t, bool keep) {
  size_t j = index_saved(&t);
  bool exists = j < saved.count;
  // Upgrade an ID-only entry once a search or playback resolves its title.
  bool enrich = exists && !strcmp(saved.tracks[j].title, t.id) && *t.title &&
                strcmp(t.title, t.id);
  if (keep == exists && !(keep && enrich))
    return NULL;
  if (keep && !exists && saved.count == LIMIT) {
    strcpy(notice, "Saved list full");
    return QUEUE_INTERFACE ".Error.Full";
  }
  Results updated = saved;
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
    strcpy(notice, "Cannot write ~/.cache/ytm/saved");
    return QUEUE_INTERFACE ".Error.Storage";
  }
  saved = updated;
  if (pos[SAVED] && pos[SAVED] >= saved.count)
    pos[SAVED]--;
  if (!keep || !exists)
    strcpy(notice, keep ? "Saved" : "Removed from saved");
  queue_bus_saved_changed();
  return NULL;
}
const char *queue_download(const Track *t, const char *dir, const char *name) {
  if (download_active())
    return QUEUE_INTERFACE ".Error.Busy";
  Track choice_track = resolve_track(*t, queue_find(&queue, t->id));
  if (!download_start(&choice_track, dir, name, notice, sizeof notice))
    return QUEUE_INTERFACE ".Error.DownloadFailed";
  return NULL;
}
static void start_autoplay(const Track *t, bool local_only) {
  bool pick = false;
  for (size_t i = queue.count; i > 0; i--) {
    bool match = !strcmp(queue.tracks[i - 1].id, t->id);
    if (match && queue.kind[i - 1] == '+')
      pick = true;
    if (match || queue.kind[i - 1] != '+')
      queue_remove(&queue, i - 1);
  }
  queue_insert(&queue, 0, *t, pick ? '+' : '*');
  order = (Order){.shuffle = order.shuffle, .repeat = order.repeat};
  strcpy(watch_seed, t->id);
  waiting = false;
  pos[QUEUE] = 0;
  store_queue();
  watch_start(t->id);
  open_song(t, 0, local_only);
}

const char *queue_command(enum QueueAction action, const Track *t, size_t from,
                          size_t to) {
  const char *storage = QUEUE_INTERFACE ".Error.Storage";
  switch (action) {
  case SAVE_ID:
  case UNSAVE_ID:
    return set_saved(resolve_track(*t, queue_find(&queue, t->id)),
                     action == SAVE_ID);
  case START_AUTOPLAY:
  case PLAY_LOCAL:
  case PLAY_SAVED: {
    Track seed = action == START_AUTOPLAY
                     ? resolve_track(*t, queue_find(&queue, t->id))
                     : *t;
    start_autoplay(&seed, action == PLAY_LOCAL);
    return playback_active() ? NULL : QUEUE_INTERFACE ".Error.Playback";
  }
  case CLEAR_QUEUE:
    return clear_queue() ? NULL : storage;
  case MOVE_ENTRY:
    return move_entry(from, to) ? NULL : storage;
  case REMOVE_AT:
    return remove_entry(from) ? NULL : storage;
  case PLAY_AT:
    break;
  case ADD_ID:
  case NEXT_ID:
  case PLAY_ID:
    from = queue_find(&queue, t->id);
    if (action != PLAY_ID || from == queue.count) {
      const char *error =
          enqueue_track(resolve_track(*t, from), action == NEXT_ID);
      if (error || action != PLAY_ID)
        return error;
      from = queue_find(&queue, t->id);
    }
    break;
  }
  *order.priority = 0;
  play_entry(from);
  return playback_active() ? NULL : QUEUE_INTERFACE ".Error.Playback";
}
static void play_selection(const Track *selected) {
  if (views.current == QUEUE) {
    *order.priority = 0;
    play_entry(pos[QUEUE]);
    return;
  }
  start_autoplay(selected, views.current == LOCAL);
}
static void previous(void) {
  size_t i = order_previous(&queue, &order, true);
  if (i < queue.count)
    play_entry(i);
  else
    strcpy(notice, "No previous song");
}
static void advance(void) {
  size_t i = order_next(&queue, &order, false, true);
  if (i == queue.count && watch_pending()) {
    playback_stop();
    mpris_stop();
    waiting = true;
    strcpy(notice, "Loading the Up next queue...");
    return;
  }
  waiting = false;
  if (queue.count && i == queue.count && order.repeat == REPEAT_ALL) {
    i = order_next(&queue, &order, true, true);
    play_entry(i);
    order.cycle = order.used;
    return;
  }
  if (i < queue.count)
    play_entry(i);
  else
    strcpy(notice, queue.count ? "End of queue" : "Queue empty");
}
static void set_paused(bool pause) {
  if (playback_active()) {
    playback_pause(pause);
  } else if (!pause) {
    if (playback_current()) {
      Track t = *playback_current();
      open_song(&t, player.ms, false);
    } else if (*session.track.id) {
      open_song(&session.track, session.ms, false);
    } else if (queue.count)
      advance();
  }
}
static void stop_track(void) {
  strcpy(notice, "Stopped");
  checkpoint(true);
  playback_stop();
  mpris_stop();
  waiting = false;
}
enum { UP = 256, DOWN, HOME, END, PGUP, PGDOWN, LEFT, RIGHT, DELETE_KEY };
static int key(void) {
  unsigned char c;
  if (read(0, &c, 1) != 1)
    return -1;
  if (c != 27)
    return c;
  struct pollfd f = {0, POLLIN, 0};
  if (poll(&f, 1, 45) <= 0 || read(0, &c, 1) != 1 || (c != '[' && c != 'O'))
    return 27;
  int number = 0;
  for (int i = 0; i < 12 && poll(&f, 1, 45) > 0; i++) {
    if (read(0, &c, 1) != 1)
      break;
    if (c >= '0' && c <= '9') {
      number = (number * 10 + c - '0') % 1000;
      continue;
    }
    if (c == 'A')
      return UP;
    if (c == 'B')
      return DOWN;
    if (c == 'C')
      return RIGHT;
    if (c == 'D')
      return LEFT;
    if (c == '~' && number == 3)
      return DELETE_KEY;
    if (c == 'H')
      return HOME;
    if (c == 'F')
      return END;
    if (c == '~' && number == 5)
      return PGUP;
    if (c == '~' && number == 6)
      return PGDOWN;
    if (c >= 64)
      break;
  }
  return 0;
}

static void edit_download(int c) {
  char *text = edit_name ? filename : folder;
  size_t *i = cursor + edit_name, n = strlen(text);
  size_t capacity = edit_name ? sizeof filename : sizeof folder;
  *dialog_error = 0;
  switch (c) {
  case 27:
    dialog = false;
    break;
  case 9:
  case UP:
  case DOWN:
    edit_name = !edit_name;
    break;
  case 13:
  case 10:
    if (download_start(&choice, folder, filename, notice, sizeof notice))
      dialog = false;
    else
      snprintf(dialog_error, sizeof dialog_error, "%.159s", notice);
    break;
  case HOME:
  case 1:
    *i = 0;
    break;
  case END:
  case 5:
    *i = n;
    break;
  case LEFT:
    *i = previous_char(text, *i);
    break;
  case RIGHT:
    *i = next_char(text, *i);
    break;
  case 21:
    *text = 0;
    *i = 0;
    break;
  case 8:
  case 127: {
    size_t prev = previous_char(text, *i);
    memmove(text + prev, text + *i, n - *i + 1);
    *i = prev;
    break;
  }
  case DELETE_KEY: {
    size_t end = next_char(text, *i);
    memmove(text + *i, text + end, n - end + 1);
    break;
  }
  default:
    if (c >= 32 && c < 256) {
      if (n + 1 >= capacity) {
        strcpy(dialog_error, "Field too long");
        break;
      }
      memmove(text + *i + 1, text + *i, n - *i + 1);
      text[(*i)++] = (char)c;
    }
  }
}
static void begin_download(const Track *selected) {
  if (download_active()) {
    strcpy(notice, "Download active - press D to cancel");
    return;
  }
  if (!selected)
    return;
  const Track *now = playback_current();
  choice = now && !strcmp(now->id, selected->id) ? *now : *selected;
  dialog = download_defaults(&choice, folder, sizeof folder, filename,
                             sizeof filename);
  edit_name = false;
  cursor[0] = strlen(folder);
  cursor[1] = strlen(filename);
  *dialog_error = 0;
  if (!dialog)
    strcpy(notice, "Invalid library path");
}

static void edit_query(int c) {
  size_t n = strlen(draft);
  if (c == 27)
    editing = false;
  else if (c == 21)
    *draft = 0;
  else if (c == 127 || c == 8)
    draft[previous_char(draft, n)] = 0;
  else if (c == 13 || c == 10) {
    const char *text = draft + strspn(draft, " ");
    if (*text) {
      strcpy(query, text);
      search();
    }
  } else if (c >= 32 && c < 256 && n + 1 < sizeof draft) {
    draft[n] = (char)c;
    draft[n + 1] = 0;
  }
}

// In a list the cursor selects a track. In Lyrics it selects the top row.
static bool navigate(int c, size_t *index, size_t last) {
  size_t step = (size_t)page;
  switch (c) {
  case 'g':
  case HOME:
    *index = 0;
    break;
  case 'G':
  case END:
    *index = last;
    break;
  case 'k':
  case UP:
    if (*index)
      (*index)--;
    break;
  case 'j':
  case DOWN:
    if (*index < last)
      (*index)++;
    break;
  case PGUP:
    *index = *index > step ? *index - step : 0;
    break;
  case PGDOWN:
    *index = *index + step < last ? *index + step : last;
    break;
  default:
    return false;
  }
  return true;
}

static void input(int c) {
  *notice = 0;
  if (dialog) {
    edit_download(c);
    return;
  }
  if (editing) {
    edit_query(c);
    return;
  }

  List list = view();
  size_t *index = &pos[views.current];
  size_t last = list.count ? list.count - 1 : 0;
  if (views.current == LYRICS)
    last = lyric_rows > (size_t)page ? lyric_rows - (size_t)page : 0;
  if (navigate(c, index, last))
    return;
  const Track *selected = list.count ? &list.tracks[*index] : NULL;
  switch (c) {
  case 'Q':
    views_queue(&views);
    break;
  case 'L':
    views_lyrics(&views);
    break;
  case 'a':
  case 'p':
    if (selected)
      enqueue_track(*selected, c == 'p');
    break;
  case 'n':
    advance();
    break;
  case 'b':
    previous();
    break;
  case 'z':
    order.shuffle = !order.shuffle;
    strcpy(notice, order.shuffle ? "Shuffle on" : "Shuffle off");
    break;
  case 'R':
    order.repeat = (order.repeat + 1) % 3;
    strcpy(notice, order.repeat == REPEAT_ONE   ? "Repeat one"
                   : order.repeat == REPEAT_ALL ? "Repeat all"
                                                : "Repeat off");
    break;
  case 'J':
    if (views.current == QUEUE && *index < last)
      move_entry(*index, *index + 1);
    break;
  case 'K':
    if (views.current == QUEUE && *index > 0)
      move_entry(*index, *index - 1);
    break;
  case 'r':
    if (views.current == LYRICS) {
      toggle_roman();
      break;
    }
    // fall through
  case DELETE_KEY:
    if (views.current == QUEUE && selected)
      remove_entry(*index);
    break;
  case 'C':
    if (views.current == QUEUE)
      clear_queue();
    break;
  case 'd':
    if (views.current != LYRICS)
      begin_download(selected);
    break;
  case 'D':
    if (download_active()) {
      download_cancel();
      queue_bus_download_done(QUEUE_INTERFACE ".Error.Cancelled");
      strcpy(notice, "Download cancelled");
    }
    break;
  case ' ':
    set_paused(playback_current() && !player.paused);
    break;
  case LEFT:
  case '<':
    playback_seek(player.ms - 10000);
    break;
  case RIGHT:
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
    toggle_local();
    break;
  case 'x':
    stop_track();
    break;
  case 'q':
    stop = 1;
    break;
  case '/':
    editing = true;
    strcpy(draft, query);
    break;
  case 9:
    views_cycle(&views);
    break;
  case 13:
  case 10:
    if (selected)
      play_selection(selected);
    break;
  case 's':
    if (selected)
      set_saved(*selected, index_saved(selected) == saved.count);
    break;
  }
}

static void start_session(void) {
  srand((unsigned)time(NULL) ^ (unsigned)getpid());
  if (!state_load(&queue, &saved))
    strcpy(notice, "Could not restore all queue or saved entries");
  session.volume = player.volume;
  if (!session_load(&session))
    strcpy(notice, "Cannot restore ~/.cache/ytm/state");
  player.volume = session.volume;
  order.shuffle = session.shuffle;
  order.repeat = session.repeat;
  queue_bus_init(&queue, &order, &saved);
  mpris_init(&order, advance, previous, set_paused, stop_track);
  if (!songs.count && *session.track.id) {
    size_t i = queue_find(&queue, session.track.id);
    if (i < queue.count)
      pos[QUEUE] = i;
    order_play(&order, &session.track);
    playback_restore(&session.track, session.ms, session.total);
    mpris_set_track(&session.track);
  }
  if (songs.count) {
    start_autoplay(&songs.tracks[0], false);
  } else if (start_local)
    toggle_local();
  else if (*query)
    search();
  else if (playback_current())
    views_queue(&views);
  else
    editing = true;
}

static bool poll_playback(void) {
  bool finished;
  enum SaveStatus status;
  if (!playback_poll(notice, sizeof notice, &finished, &status))
    return false;
  if (status != SAVE_NONE) {
    queue_bus_download_done(
        status == SAVE_OK ? NULL : QUEUE_INTERFACE ".Error.DownloadFailed");
    if (status == SAVE_OK)
      refresh_local();
  }
  const Track *now = playback_current();
  if (now) {
    mpris_set_track(now);
    if (index_saved(now) < saved.count)
      set_saved(*now, true);
    // Cache hits skip the player request that resolves --video metadata.
    size_t i = queue_find(&queue, now->id);
    if (i < queue.count && memcmp(&queue.tracks[i], now, sizeof *now)) {
      queue.tracks[i] = *now;
      store_queue();
    }
  } else if (!playback_active())
    mpris_stop();
  if (finished) {
    session.ms = 0;
    checkpoint(true);
    size_t i = queue_find(&queue, order.current);
    if (order.repeat == REPEAT_ONE && i < queue.count)
      play_entry(i);
    else
      advance();
  }
  return true;
}

static bool poll_up_next(void) {
  if (!watch_poll(&loaded))
    return false;
  if (strcmp(loaded.id, watch_seed)) {
    watch_free(&loaded);
    return true;
  }
  queue_append(&queue, &loaded.queue, '*');
  queue_append(&queue, &loaded.recommended, '~');
  store_queue();
  if (waiting && !playback_active())
    advance();
  else if (*loaded.error)
    snprintf(notice, sizeof notice, "Up next queue: %.200s", loaded.error);
  return true;
}

static bool poll_lyrics(void) {
  if (!lyrics_poll(&lyrics))
    return false;
  if (strcmp(lyrics.id, lyrics_id)) {
    watch_free(&lyrics);
    return true;
  }
  lyrics_failed = *lyrics.error != 0;
  if (romanized && lyrics.lyrics &&
      roman_has_cjk(lyrics.lyrics, strlen(lyrics.lyrics)) && !roman_cached())
    roman_fetch();
  return true;
}

static bool poll_romanization(void) {
  char *text = NULL;
  if (!roman_poll(&text, roman_error))
    return false;
  if (!text || !lyrics.lyrics) {
    free(text);
    return true;
  }
  struct RomanCache *entry = malloc(sizeof *entry);
  char *source = strdup(lyrics.lyrics);
  if (!entry || !source) {
    free(entry);
    free(source);
    free(text);
    strcpy(roman_error, "Romanization failed: out of memory");
    return true;
  }
  strcpy(entry->id, lyrics_id);
  entry->original = source;
  entry->text = text;
  entry->next = roman_cache;
  roman_cache = entry;
  return true;
}

static bool poll_remote_controls(void) {
  bool can_play = *session.track.id || queue.count || playback_current();
  bool wrap = order.repeat == REPEAT_ALL;
  bool can_next =
      order_next(&queue, &order, wrap, false) < queue.count || watch_pending();
  bool can_previous = order_previous(&queue, &order, false) < queue.count;
  return mpris_poll(can_play, can_next, can_previous);
}

static int interactive(void) {
  if (!isatty(1) || tcgetattr(0, &original)) {
    fprintf(stderr,
            "ymtui requires a terminal. Use --list QUERY for text output.\n");
    return 1;
  }
  struct sigaction sa = {0};
  sa.sa_handler = handle;
  sigemptyset(&sa.sa_mask);
  int signals[] = {SIGINT,  SIGTERM, SIGHUP,   SIGQUIT,
                   SIGTSTP, SIGCONT, SIGWINCH, SIGPIPE};
  for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
    sigaction(signals[i], &sa, NULL);
  if (enter())
    return 1;
  start_session();
  bool dirty = true;
  while (!stop) {
    if (suspend_ui) {
      suspend_ui = 0;
      restore();
      raise(SIGSTOP);
      if (enter())
        break;
      dirty = true;
    }
    // Poll every source even when another has already requested a redraw.
    if (poll_playback())
      dirty = true;
    if (poll_up_next())
      dirty = true;
    if (poll_lyrics())
      dirty = true;
    if (poll_romanization())
      dirty = true;
    if (poll_remote_controls())
      dirty = true;
    checkpoint(false);
    if (dirty || resize) {
      resize = 0;
      draw();
      dirty = false;
    }
    int ready;
    if (searching(UI_SEARCH)) {
      ready = pump(UI_SEARCH, 0, 150);
      if (!searching(UI_SEARCH))
        dirty = true;
    } else {
      struct pollfd f = {0, POLLIN, 0};
      ready = poll(&f, 1, 80);
      if (ready < 0 && errno != EINTR)
        break;
    }
    if (ready > 0) {
      int c = key();
      if (c < 0)
        break;
      input(c);
      dirty = true;
    }
  }
  checkpoint(true);
  restore();
  download_cancel();
  playback_stop();
  mpris_close();
  watch_cancel();
  roman_cancel();
  watch_free(&loaded);
  watch_free(&lyrics);
  while (roman_cache) {
    struct RomanCache *c = roman_cache;
    roman_cache = c->next;
    free(c->original);
    free(c->text);
    free(c);
  }
  return 0;
}
static int list(void) {
  search();
  while (searching(UI_SEARCH))
    pump(UI_SEARCH, -1, 500);
  if (*songs.error) {
    fprintf(stderr, "%s\n", songs.error);
    return 1;
  }
  for (size_t i = 0; i < songs.count; i++) {
    Track *t = &songs.tracks[i];
    render(t->title, 1024);
    printf("\t");
    render(t->artists, 1024);
    printf("\t");
    render(t->album, 1024);
    printf("\t%s\t%s%s\n", t->duration, WATCH, t->id);
  }
  return 0;
}
int main(int argc, char **argv) {
  setlocale(LC_CTYPE, "");
  plain = getenv("NO_COLOR") != NULL;
  bool batch = argc > 1 && !strcmp(argv[1], "--list");
  if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    puts("Usage: ymtui [QUERY ...]\n       ymtui --list QUERY ...\n       "
         "ymtui --local\n       ymtui --video VIDEO_ID");
    return 0;
  }
  for (int i = batch ? 2 : 1; i < argc; i++) {
    if (strlen(query) + strlen(argv[i]) + 2 > sizeof query) {
      fprintf(stderr, "Query too long\n");
      return 2;
    }
    if (*query)
      strcat(query, " ");
    strcat(query, argv[i]);
  }
  if ((batch || argc > 1) && !query[strspn(query, " \t\r\n")]) {
    fprintf(stderr, "Expected a search query\n");
    return 2;
  }
  if (argc > 1 && !strcmp(argv[1], "--video")) {
    if (argc != 3 || !valid_id(argv[2])) {
      fprintf(stderr, "Expected an 11-character video ID\n");
      return 2;
    }
    songs.count = 1;
    strcpy(songs.tracks[0].id, argv[2]);
    strcpy(songs.tracks[0].title, argv[2]);
    strcpy(songs.tracks[0].duration, "--:--");
    strcpy(query, argv[2]);
  }
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
    return 1;
  start_local = argc == 2 && !strcmp(argv[1], "--local");
  if (start_local)
    *query = 0;
  int rc = batch ? list() : interactive();
  cancel_search(UI_SEARCH);
  curl_global_cleanup();
  return rc;
}
