#include "term.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <wchar.h>

// Signal handlers cannot receive a context pointer.
static volatile sig_atomic_t stop_flag, resize_flag, suspend_flag;

static void handle_signal(int s) {
  if (s == SIGWINCH || s == SIGCONT)
    resize_flag = 1;
  else if (s == SIGTSTP)
    suspend_flag = 1;
  else
    stop_flag = 1;
}

bool term_init(Term *t, bool plain) {
  *t = (Term){.plain = plain,
              .unicode = wcwidth(L'─') == 1 && wcwidth(L'│') == 1 &&
                         wcwidth(L'›') == 1 && wcwidth(L'…') == 1 &&
                         wcwidth(L'█') == 1 && wcwidth(L'░') == 1 &&
                         wcwidth(L'◆') == 1 && wcwidth(L'●') == 1 &&
                         wcwidth(L'╭') == 1 && wcwidth(L'╮') == 1 &&
                         wcwidth(L'╰') == 1 && wcwidth(L'╯') == 1};
  return isatty(1) && !tcgetattr(0, &t->original);
}

void term_signals(void) {
  struct sigaction sa = {0};
  sa.sa_handler = handle_signal;
  sigemptyset(&sa.sa_mask);
  int signals[] = {SIGINT,  SIGTERM, SIGHUP,   SIGQUIT,
                   SIGTSTP, SIGCONT, SIGWINCH, SIGPIPE};
  for (size_t i = 0; i < sizeof signals / sizeof *signals; i++)
    sigaction(signals[i], &sa, NULL);
}

int term_enter(const Term *t) {
  struct termios raw = t->original;
  raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
  raw.c_iflag &= ~(IXON | ICRNL);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (tcsetattr(0, TCSANOW, &raw))
    return -1;
  fputs("\033[?1049h\033[?25l", stdout);
  return 0;
}

void term_restore(const Term *t) {
  tcsetattr(0, TCSANOW, &t->original);
  fputs(TERM_RESET "\033[?25h\033[?1049l", stdout);
  fflush(stdout);
}

void term_resize(Term *t) {
  struct winsize ws = {0};
  ioctl(1, TIOCGWINSZ, &ws);
  t->rows = ws.ws_row ? ws.ws_row : 24;
  t->cols = ws.ws_col ? ws.ws_col : 80;
  t->page = t->rows > 9 ? t->rows - 9 : 1;
}

bool term_stopped(void) { return stop_flag != 0; }
void term_stop(void) { stop_flag = 1; }

bool term_take_resize(void) {
  if (!resize_flag)
    return false;
  resize_flag = 0;
  return true;
}

bool term_take_suspend(void) {
  if (!suspend_flag)
    return false;
  suspend_flag = 0;
  return true;
}

void term_style(const Term *t, const char *s) {
  if (!t->plain || !strcmp(s, TERM_RESET))
    fputs(s, stdout);
  else if (!strcmp(s, TERM_SELECT) || !strcmp(s, TERM_BADGE))
    fputs("\033[0;7m", stdout);
  else if (!strcmp(s, TERM_BOLD))
    fputs("\033[0;1m", stdout);
  else
    fputs(TERM_RESET, stdout);
}

void term_line(const Term *t, int n) {
  term_style(t, TERM_RESET);
  printf("\033[%d;1H\033[2K", n);
}

// Treat remote metadata as text even when it contains terminal controls.
int term_render(const char *s, int width) {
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

int term_width(const char *s, size_t length) {
  mbstate_t state = {0};
  int width = 0;
  while (length && *s) {
    wchar_t wc;
    size_t n = mbrtowc(&wc, s, length, &state);
    if (n == (size_t)-2)
      break;
    if (n == (size_t)-1) {
      n = 1;
      wc = L'?';
      state = (mbstate_t){0};
    }
    if (!n)
      break;
    int w = wcwidth(wc);
    width += w < 0 ? 1 : w;
    s += n;
    length -= n;
  }
  return width;
}

/* Scroll an editable field just enough to keep its insertion point visible. */
size_t term_window(const char *s, size_t cursor, int width) {
  size_t start = cursor;
  while (start) {
    size_t prev = utf8_prev(s, start);
    int w = term_width(s + prev, start - prev);
    if (w > width)
      break;
    width -= w;
    start = prev;
  }
  return start;
}

void term_fit(const Term *t, const char *s, int width) {
  if (width <= 0)
    return;
  if (term_width(s, strlen(s)) <= width) {
    term_field(s, width);
    return;
  }
  term_field(s, width - 1);
  fputs(t->unicode ? "…" : "~", stdout);
}

void term_field(const char *s, int width) {
  width -= term_render(s, width);
  while (width-- > 0)
    putchar(' ');
}

int term_key(void) {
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
      return KEY_UP;
    if (c == 'B')
      return KEY_DOWN;
    if (c == 'C')
      return KEY_RIGHT;
    if (c == 'D')
      return KEY_LEFT;
    if (c == '~' && number == 3)
      return KEY_DELETE;
    if (c == 'H')
      return KEY_HOME;
    if (c == 'F')
      return KEY_END;
    if (c == '~' && number == 5)
      return KEY_PGUP;
    if (c == '~' && number == 6)
      return KEY_PGDOWN;
    if (c >= 64)
      break;
  }
  return 0;
}

size_t utf8_prev(const char *text, size_t i) {
  if (i)
    i--;
  while (i && ((unsigned char)text[i] & 0xc0) == 0x80)
    i--;
  return i;
}

size_t utf8_next(const char *text, size_t i) {
  if (text[i])
    i++;
  while (((unsigned char)text[i] & 0xc0) == 0x80)
    i++;
  return i;
}
