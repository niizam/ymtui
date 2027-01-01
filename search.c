#include "search.h"
#include "term.h"
#include <string.h>

void search_begin_edit(Search *s) {
  s->editing = true;
  strcpy(s->draft, s->query);
  s->cursor = strlen(s->draft);
}

bool search_edit(Search *s, int c) {
  size_t n = strlen(s->draft);
  size_t *i = &s->cursor;
  switch (c) {
  case 27:
    s->editing = false;
    break;
  case 21:
    *s->draft = 0;
    *i = 0;
    break;
  case KEY_HOME:
  case 1:
    *i = 0;
    break;
  case KEY_END:
  case 5:
    *i = n;
    break;
  case KEY_LEFT:
    *i = utf8_prev(s->draft, *i);
    break;
  case KEY_RIGHT:
    *i = utf8_next(s->draft, *i);
    break;
  case 127:
  case 8: {
    size_t prev = utf8_prev(s->draft, *i);
    memmove(s->draft + prev, s->draft + *i, n - *i + 1);
    *i = prev;
    break;
  }
  case KEY_DELETE: {
    size_t end = utf8_next(s->draft, *i);
    memmove(s->draft + *i, s->draft + end, n - end + 1);
    break;
  }
  case 13:
  case 10: {
    const char *text = s->draft + strspn(s->draft, " ");
    if (*text) {
      strcpy(s->query, text);
      return true;
    }
    break;
  }
  default:
    if (c >= 32 && c < 256 && n + 1 < sizeof s->draft) {
      memmove(s->draft + *i + 1, s->draft + *i, n - *i + 1);
      s->draft[(*i)++] = (char)c;
    }
    break;
  }
  return false;
}

void search_start(Search *s) {
  s->editing = false;
  start_search(UI_SEARCH, s->query, &s->results);
}

void search_set_video(Search *s, const char *id) {
  s->results.count = 1;
  strcpy(s->results.tracks[0].id, id);
  strcpy(s->results.tracks[0].title, id);
  strcpy(s->results.tracks[0].duration, "--:--");
  strcpy(s->query, id);
}
