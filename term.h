#ifndef YMTUI_TERM_H
#define YMTUI_TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <termios.h>

#define TERM_RESET "\033[0m"
/* The canvas stays on the terminal's own background. */
#define TERM_ACCENT "\033[0;38;5;210m"
#define TERM_DIM "\033[0;38;5;245m"
#define TERM_RULE "\033[0;38;5;239m"
#define TERM_BOLD "\033[0;1m"
#define TERM_SELECT "\033[0;1;38;5;217;48;5;237m"
#define TERM_BADGE "\033[0;1;38;5;234;48;5;210m"
#define TERM_ALERT "\033[0;38;5;216m"
#define TERM_PANEL "\033[0;38;5;252;48;5;235m"

enum Key {
  KEY_UP = 256,
  KEY_DOWN,
  KEY_HOME,
  KEY_END,
  KEY_PGUP,
  KEY_PGDOWN,
  KEY_LEFT,
  KEY_RIGHT,
  KEY_DELETE
};

typedef struct {
  int rows, cols, page;
  bool plain, unicode;
  struct termios original;
} Term;

bool term_init(Term *t, bool plain);
void term_signals(void);
int term_enter(const Term *t);
void term_restore(const Term *t);
void term_resize(Term *t);
bool term_stopped(void);
void term_stop(void);
bool term_take_resize(void);
bool term_take_suspend(void);

void term_style(const Term *t, const char *s);
void term_line(const Term *t, int n);
int term_render(const char *s, int width);
int term_width(const char *s, size_t length);
size_t term_window(const char *s, size_t cursor, int width);
void term_fit(const Term *t, const char *s, int width);
void term_field(const char *s, int width);
int term_key(void);

size_t utf8_prev(const char *text, size_t i);
size_t utf8_next(const char *text, size_t i);

#endif
