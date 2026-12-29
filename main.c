#define _XOPEN_SOURCE 700
#include "engine.h"
#include "mpris.h"
#include "playback.h"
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
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

#define RESET "\033[0m"
#define RED "\033[1;91m"
#define DIM "\033[90m"
#define BOLD "\033[1m"
#define SELECT "\033[1;97;48;5;24m"
#define QUERY 512
static Results songs, saved, downloads, queue;
enum View { SONGS, SAVED, LOCAL };
static enum View tab, before_saved;
static size_t pos[3], queued;
static unsigned generation, queue_generation;
static bool editing, plain, start_local;
static bool dialog;
static Track choice;
static char target[PATH_MAX];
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
  if (!plain)
    fputs(s, stdout);
  else if (!strcmp(s, SELECT))
    fputs("\033[7m", stdout);
  else if (!strcmp(s, RESET))
    fputs(s, stdout);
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
static Results *view(void) {
  return tab == LOCAL ? &downloads : tab == SAVED ? &saved : &songs;
}
static void toggle_local(void) {
  if (tab == LOCAL) {
    tab = SONGS;
    return;
  }
  tab = LOCAL;
  playback_library(&downloads);
  if (pos[LOCAL] >= downloads.count)
    pos[LOCAL] = downloads.count ? downloads.count - 1 : 0;
}
static size_t index_saved(const Track *t) {
  for (size_t i = 0; i < saved.count; i++)
    if (!strcmp(saved.tracks[i].id, t->id))
      return i;
  return saved.count;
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
  Results *v = view();
  size_t cur = pos[tab], top = cur / (size_t)page * page;
  line(1);
  style(RED);
  printf(" ymtui  ");
  style(tab == SONGS ? BOLD : DIM);
  printf("%cSongs %zu  ", tab == SONGS ? '>' : ' ', songs.count);
  style(tab == SAVED ? BOLD : DIM);
  printf("%cSaved %zu  ", tab == SAVED ? '>' : ' ', saved.count);
  style(tab == LOCAL ? BOLD : DIM);
  printf("%cLocal", tab == LOCAL ? '>' : ' ');
  line(2);
  style(RED);
  printf("  / ");
  style(RESET);
  const char *s = editing        ? draft
                  : tab == LOCAL ? "Local downloads"
                  : tab == SAVED ? "Saved songs"
                                 : query;
  if (!*s && !editing) {
    style(DIM);
    s = "Search songs and artists";
  }
  if (editing) {
    // Keep the insertion point visible when typing a long query.
    int width = 0;
    const char *p = s + strlen(s);
    while (p > s) {
      const char *prev = p - 1;
      while (prev > s && (*prev & 0xc0) == 0x80)
        prev--;
      wchar_t wc;
      int w = mbtowc(&wc, prev, p - prev) > 0 ? wcwidth(wc) : 1;
      width += w > 0 ? w : 1;
      if (width > cols - 6)
        break;
      p = prev;
    }
    s = p;
  }
  int used = render(s, cols - 5);
  int left = cols - 14, artist = cols >= 62 ? left / 3 : 0,
      album = cols >= 100 ? left / 4 : 0, title = left - artist - album;
  line(3);
  style(DIM);
  printf("    ");
  field("TITLE", title);
  field("ARTIST", artist);
  field("ALBUM", album);
  printf("TIME");
  for (int i = 0; i < page; i++) {
    line(i + 4);
    size_t k = top + i;
    if (k >= v->count) {
      if (i == 0) {
        style(DIM);
        printf("  ");
        field(tab == SAVED   ? "Press s on a song to save it."
              : tab == LOCAL ? "No downloads found in YMTUI_LIBRARY"
              : searching()  ? "Searching YouTube Music..."
              : *songs.error ? songs.error
              : *query       ? "No songs found. Try another search."
                             : "Type a query and press Enter.",
              cols - 3);
      }
      continue;
    }
    Track *t = &v->tracks[k];
    if (k == cur)
      style(SELECT);
    printf(" %c  ", index_saved(t) < saved.count ? '*' : ' ');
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
  Track *t = v->count ? &v->tracks[cur] : NULL;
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
  line(rows - 2);
  style(RED);
  if (*notice) {
    printf("  ");
    field(notice, cols - 3);
  } else if (t)
    printf("  %zu / %zu", cur + 1, v->count);
  line(rows - 1);
  style(RESET);
  printf("  ");
  field(editing ? "Enter search   Esc cancel   ^U clear"
        : tab == LOCAL
            ? "Enter play  l search results  s save  Tab saved  x stop"
            : "Enter play  d download  l local  s save  Tab saved  x stop",
        cols - 3);
  line(rows);
  style(DIM);
  printf("  ");
  if (editing)
    field("Backspace delete   ^C quit", cols - 3);
  else {
    field(cols >= 66
              ? "Space pause   <-/-> seek 10s   +/- volume   / search   q quit"
              : "Space pause  <> seek  +/- vol  / find  q",
          cols - 3);
  }
  if (dialog) {
    int w = cols - 6 < 82 ? cols - 6 : 82;
    int margin = (cols - w) / 2;
    const char *lines[] = {"Download Opus / WebM",
                           choice.title,
                           choice.artists,
                           "Save to",
                           target,
                           "Enter save    Esc cancel",
                           ""};
    for (int j = 0; j < 7; j++) {
      printf("\033[%d;%dH", (rows - 7) / 2 + 1 + j, margin + 1);
      style(SELECT);
      printf("  ");
      field(lines[j], w - 4);
      printf("  ");
      style(RESET);
    }
  }
  style(RESET);
  if (editing) {
    printf("\033[2;%dH", 5 + used);
    fputs("\033[?25h", stdout);
  }
  fflush(stdout);
}
static void search(void) {
  tab = SONGS;
  generation++;
  pos[SONGS] = 0;
  editing = false;
  start_search(query, &songs);
}
static void open_song(const Track *t) {
  mpris_stop();
  if (playback_start(t)) {
    strcpy(notice, "Looking for audio...");
  } else
    strcpy(notice, "Cannot start audio worker");
}
// Keep the order at play time even while another search replaces the view.
static void play_selection(void) {
  queue.count = 0;
  if (tab == SONGS) {
    queue = songs;
    queued = pos[SONGS];
    queue_generation = generation;
  }
  open_song(&view()->tracks[pos[tab]]);
}
static void advance(void) {
  if (!queue.count || queued + 1 >= queue.count)
    return;
  if (queue_generation == generation && pos[SONGS] == queued)
    pos[SONGS]++;
  open_song(&queue.tracks[++queued]);
}
enum { UP = 256, DOWN, HOME, END, PGUP, PGDOWN };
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
      return '>';
    if (c == 'D')
      return '<';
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
static void input(int c) {
  *notice = 0;
  if (dialog) {
    if (c == 13 || c == 10 || c == 'y') {
      download_start(&choice, notice, sizeof notice);
      dialog = false;
    } else if (c == 27 || c == 'n' || c == 'q')
      dialog = false;
    return;
  }
  if (editing) {
    size_t n = strlen(draft);
    if (c == 27)
      editing = false;
    else if (c == 21)
      *draft = 0;
    else if (c == 127 || c == 8) {
      if (n) {
        while (--n && ((draft[n] & 0xc0) == 0x80)) {
        }
        draft[n] = 0;
      }
    } else if (c == 13 || c == 10) {
      char *p = draft + strspn(draft, " ");
      if (*p) {
        strcpy(query, p);
        search();
      }
    } else if (c >= 32 && c < 256 && n + 1 < QUERY) {
      draft[n] = c;
      draft[n + 1] = 0;
    }
    return;
  }
  Results *v = view();
  size_t *i = &pos[tab];
  switch (c) {
  case 'd':
    if (download_active())
      strcpy(notice, "Download active - press D to cancel");
    else if (v->count) {
      choice = v->tracks[*i];
      const Track *now = playback_current();
      if (now && !strcmp(now->id, choice.id))
        choice = *now;
      dialog = download_path(&choice, target, sizeof target);
      if (!dialog)
        strcpy(notice, "Invalid library path");
    }
    break;
  case 'D':
    if (download_active()) {
      download_cancel();
      strcpy(notice, "Download cancelled");
    }
    break;
  case ' ':
    playback_pause(!player.paused);
    break;
  case '<':
    playback_seek(player.ms - 10000);
    break;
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
    playback_stop();
    mpris_stop();
    strcpy(notice, "Stopped");
    break;
  case 'q':
    stop = 1;
    break;
  case '/':
    editing = true;
    strcpy(draft, query);
    break;
  case 9:
    if (tab == SAVED)
      tab = before_saved;
    else {
      before_saved = tab;
      tab = SAVED;
    }
    break;
  case 'g':
  case HOME:
    *i = 0;
    break;
  case 'G':
  case END:
    if (v->count)
      *i = v->count - 1;
    break;
  case 'k':
  case UP:
    if (*i)
      (*i)--;
    break;
  case 'j':
  case DOWN:
    if (*i + 1 < v->count)
      (*i)++;
    break;
  case PGUP:
    *i = *i > (size_t)page ? *i - page : 0;
    break;
  case PGDOWN:
    if (v->count)
      *i = *i + page < v->count ? *i + page : v->count - 1;
    break;
  case 13:
  case 10:
    if (v->count)
      play_selection();
    break;
  case 's':
    if (!v->count)
      break;
    Track *t = &v->tracks[*i];
    size_t j = index_saved(t);
    if (j < saved.count) {
      saved.count--;
      memmove(saved.tracks + j, saved.tracks + j + 1,
              (saved.count - j) * sizeof *t);
      if (pos[SAVED] && pos[SAVED] >= saved.count)
        pos[SAVED]--;
      strcpy(notice, "Removed from saved");
    } else if (saved.count < LIMIT) {
      saved.tracks[saved.count++] = *t;
      strcpy(notice, "Saved for this session");
    } else
      strcpy(notice, "Saved list full");
  }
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
  bool dirty = true;
  mpris_init();
  if (songs.count)
    open_song(&songs.tracks[0]);
  else if (start_local)
    toggle_local();
  else if (*query)
    search();
  else
    editing = true;
  while (!stop) {
    if (suspend_ui) {
      suspend_ui = 0;
      restore();
      raise(SIGSTOP);
      if (enter())
        break;
      dirty = true;
    }
    bool finished = false;
    if (playback_poll(notice, sizeof notice, &finished)) {
      if (playback_current())
        mpris_set_track(playback_current());
      else if (!playback_active())
        mpris_stop();
      if (finished)
        advance();
      dirty = true;
    }
    if (mpris_poll())
      dirty = true;
    if (dirty || resize) {
      resize = 0;
      draw();
      dirty = false;
    }
    int ready;
    if (searching()) {
      ready = pump(0, 150);
      if (!searching())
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
  restore();
  download_cancel();
  playback_stop();
  mpris_close();
  return 0;
}
static int list(void) {
  search();
  while (searching())
    pump(-1, 500);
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
    if (argc != 3 || strlen(argv[2]) != 11 ||
        strspn(argv[2], "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz01"
                        "23456789_-") != 11) {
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
  cancel_search();
  curl_global_cleanup();
  return rc;
}
