#ifndef YMTUI_TERM_H
#define YMTUI_TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <termios.h>

#define TERM_RESET "\033[0m"
#define TERM_RED "\033[1;91m"
#define TERM_DIM "\033[90m"
#define TERM_BOLD "\033[1m"
#define TERM_SELECT "\033[1;97;48;5;24m"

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
  bool plain;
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
void term_field(const char *s, int width);
int term_key(void);

size_t utf8_prev(const char *text, size_t i);
size_t utf8_next(const char *text, size_t i);

#endif
