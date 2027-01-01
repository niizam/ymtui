#ifndef YMTUI_SEARCH_H
#define YMTUI_SEARCH_H

#include "engine.h"
#include <stdbool.h>

#define QUERY_LIMIT 512

typedef struct {
  Results results;
  char query[QUERY_LIMIT], draft[QUERY_LIMIT];
  size_t cursor;
  bool editing;
} Search;

void search_begin_edit(Search *s);
bool search_edit(Search *s, int key);
void search_start(Search *s);
void search_set_video(Search *s, const char *id);

#endif
