#include "lyrics.h"
#include "roman.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct RomanCache {
  struct RomanCache *next;
  char id[12];
  char *original, *text;
};

static RomanCache *roman_cached(const Lyrics *l) {
  if (!l->data.lyrics)
    return NULL;
  for (RomanCache *c = l->cache; c; c = c->next)
    if (!strcmp(c->id, l->id) && !strcmp(c->original, l->data.lyrics))
      return c;
  return NULL;
}

static void roman_fetch(Lyrics *l) {
  *l->error = 0;
  if (!roman_start(l->data.lyrics))
    strcpy(l->error, "Romanization failed: cannot start request");
}

bool lyrics_select(Lyrics *l, const char *id) {
  if (!strcmp(l->id, id))
    return false;
  strcpy(l->id, id);
  roman_cancel();
  *l->error = 0;
  watch_free(&l->data);
  l->failed = !lyrics_start(id);
  return true;
}

void lyrics_toggle_roman(Lyrics *l, char *notice, size_t nsize) {
  if (l->romanized) {
    // On failure, return to the original lyrics. Pressing r again retries.
    l->romanized = false;
    *l->error = 0;
    return;
  }
  if (lyrics_pending()) {
    snprintf(notice, nsize, "Lyrics are still loading");
    return;
  }
  if (!l->data.lyrics || !*l->data.lyrics) {
    snprintf(notice, nsize, "No lyrics to romanize");
    return;
  }
  if (!roman_has_cjk(l->data.lyrics, strlen(l->data.lyrics))) {
    l->romanized = false;
    *l->error = 0;
    snprintf(notice, nsize, "No CJK lyrics to romanize");
    return;
  }
  l->romanized = true;
  if (!roman_cached(l) && !roman_pending())
    roman_fetch(l);
}

static bool poll_fetch(Lyrics *l) {
  if (!lyrics_poll(&l->data))
    return false;
  if (strcmp(l->data.id, l->id)) {
    watch_free(&l->data);
    return true;
  }
  l->failed = *l->data.error != 0;
  if (l->romanized && l->data.lyrics &&
      roman_has_cjk(l->data.lyrics, strlen(l->data.lyrics)) && !roman_cached(l))
    roman_fetch(l);
  return true;
}

static bool poll_roman(Lyrics *l) {
  char *text = NULL;
  if (!roman_poll(&text, l->error))
    return false;
  if (!text || !l->data.lyrics) {
    free(text);
    return true;
  }
  RomanCache *entry = malloc(sizeof *entry);
  char *source = strdup(l->data.lyrics);
  if (!entry || !source) {
    free(entry);
    free(source);
    free(text);
    strcpy(l->error, "Romanization failed: out of memory");
    return true;
  }
  strcpy(entry->id, l->id);
  entry->original = source;
  entry->text = text;
  entry->next = l->cache;
  l->cache = entry;
  return true;
}

bool lyrics_poll_state(Lyrics *l) {
  bool dirty = false;
  if (poll_fetch(l))
    dirty = true;
  if (poll_roman(l))
    dirty = true;
  return dirty;
}

const char *lyrics_title(const Lyrics *l) {
  return l->romanized && roman_cached(l) ? "Romanized lyrics   r original"
                                         : "Lyrics of the current track";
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

void lyrics_draw(Lyrics *l, const Term *t, size_t top) {
  const char *text = l->data.lyrics;
  const char *status = lyrics_pending()  ? "Loading lyrics..."
                       : !*l->id         ? "Play a song to see its lyrics."
                       : l->failed       ? "Cannot load lyrics"
                       : !text || !*text ? "No lyrics available"
                                         : NULL;
  if (!status && l->romanized) {
    RomanCache *c = roman_cached(l);
    if (c)
      text = c->text;
    else if (roman_pending())
      status = "Romanizing...";
    else if (*l->error)
      status = l->error;
  }
  int width = t->cols - 4;
  if (width > 78)
    width = 78;
  int margin = (t->cols - width) / 2;
  size_t row = 0;
  l->rows = 0;
  for (int i = 0; i < t->page; i++)
    term_line(t, i + 4);
  if (status) {
    term_line(t, 4);
    term_style(t, TERM_DIM);
    printf("  ");
    term_field(status, t->cols - 3);
    for (int i = 1; i < t->page; i++)
      term_line(t, i + 4);
    return;
  }
  while (*text) {
    const char *end = strchr(text, '\n');
    if (!end)
      end = text + strlen(text);
    do {
      const char *cut = wrap_lyric(text, end, width);
      if (row >= top && row < top + (size_t)t->page) {
        term_line(t, (int)(row - top) + 4);
        printf("\033[%dG", margin + 1);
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
  if (*l->data.source) {
    if (row >= top && row + 1 < top + (size_t)t->page) {
      term_line(t, (int)(row + 1 - top) + 4);
      term_style(t, TERM_DIM);
      printf("\033[%dG", margin + 1);
      term_fit(t, l->data.source, width);
    }
    row += 2;
  }
  l->rows = row;
  for (size_t i = row > top ? row - top : 0; i < (size_t)t->page; i++)
    term_line(t, (int)i + 4);
}

void lyrics_free(Lyrics *l) {
  lyrics_cancel();
  roman_cancel();
  watch_free(&l->data);
  while (l->cache) {
    RomanCache *c = l->cache;
    l->cache = c->next;
    free(c->original);
    free(c->text);
    free(c);
  }
}
