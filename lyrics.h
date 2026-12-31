#ifndef YMTUI_LYRICS_H
#define YMTUI_LYRICS_H

#include "term.h"
#include "watch.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct RomanCache RomanCache;

typedef struct {
  Watch data;
  char id[12];
  bool failed, romanized;
  char error[160];
  size_t rows;
  RomanCache *cache;
} Lyrics;

bool lyrics_select(Lyrics *l, const char *id);
void lyrics_toggle_roman(Lyrics *l, char *notice, size_t nsize);
bool lyrics_poll_state(Lyrics *l);
const char *lyrics_title(const Lyrics *l);
void lyrics_draw(Lyrics *l, const Term *t, size_t top);
void lyrics_free(Lyrics *l);

#endif
