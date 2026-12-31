#include "search.h"
#include "term.h"
#include <string.h>

void search_begin_edit(Search *s) {
  s->editing = true;
  strcpy(s->draft, s->query);
}

bool search_edit(Search *s, int c) {
  size_t n = strlen(s->draft);
  if (c == 27)
    s->editing = false;
  else if (c == 21)
    *s->draft = 0;
  else if (c == 127 || c == 8)
    s->draft[utf8_prev(s->draft, n)] = 0;
  else if (c == 13 || c == 10) {
    const char *text = s->draft + strspn(s->draft, " ");
    if (*text) {
      strcpy(s->query, text);
      return true;
    }
  } else if (c >= 32 && c < 256 && n + 1 < sizeof s->draft) {
    s->draft[n] = (char)c;
    s->draft[n + 1] = 0;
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
