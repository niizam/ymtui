#ifndef YMTUI_DIALOG_H
#define YMTUI_DIALOG_H

#include "engine.h"
#include "term.h"
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
  bool open, edit_name;
  Track track;
  char folder[PATH_MAX], filename[NAME_MAX + 1], error[160];
  size_t cursor[2];
} Dialog;

void dialog_open(Dialog *d, const Track *selected, char *notice, size_t nsize);
void dialog_key(Dialog *d, int key, char *notice, size_t nsize);
void dialog_draw(const Dialog *d, const Term *t);

#endif
