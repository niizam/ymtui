#include "dialog.h"
#include "playback.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

void dialog_open(Dialog *d, const Track *selected, char *notice, size_t nsize) {
  if (download_active()) {
    snprintf(notice, nsize, "Download active - press D to cancel");
    return;
  }
  if (!selected)
    return;
  const Track *now = playback_current();
  d->track = now && !strcmp(now->id, selected->id) ? *now : *selected;
  d->open = download_defaults(&d->track, d->folder, sizeof d->folder,
                              d->filename, sizeof d->filename);
  d->edit_name = false;
  d->cursor[0] = strlen(d->folder);
  d->cursor[1] = strlen(d->filename);
  *d->error = 0;
  if (!d->open)
    snprintf(notice, nsize, "Invalid library path");
}

void dialog_key(Dialog *d, int c, char *notice, size_t nsize) {
  char *text = d->edit_name ? d->filename : d->folder;
  size_t *i = d->cursor + d->edit_name, n = strlen(text);
  size_t capacity = d->edit_name ? sizeof d->filename : sizeof d->folder;
  *d->error = 0;
  switch (c) {
  case 27:
    d->open = false;
    break;
  case 9:
  case KEY_UP:
  case KEY_DOWN:
    d->edit_name = !d->edit_name;
    break;
  case 13:
  case 10:
    if (download_start(&d->track, d->folder, d->filename, notice, nsize))
      d->open = false;
    else
      snprintf(d->error, sizeof d->error, "%.159s", notice);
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
    *i = utf8_prev(text, *i);
    break;
  case KEY_RIGHT:
    *i = utf8_next(text, *i);
    break;
  case 21:
    *text = 0;
    *i = 0;
    break;
  case 8:
  case 127: {
    size_t prev = utf8_prev(text, *i);
    memmove(text + prev, text + *i, n - *i + 1);
    *i = prev;
    break;
  }
  case KEY_DELETE: {
    size_t end = utf8_next(text, *i);
    memmove(text + *i, text + end, n - end + 1);
    break;
  }
  default:
    if (c >= 32 && c < 256) {
      if (n + 1 >= capacity) {
        strcpy(d->error, "Field too long");
        break;
      }
      memmove(text + *i + 1, text + *i, n - *i + 1);
      text[(*i)++] = (char)c;
    }
  }
}

static void dialog_border(const Term *t, int w, bool bottom) {
  term_style(t, TERM_ACCENT);
  fputs(t->unicode ? (bottom ? "╰" : "╭") : "+", stdout);
  for (int k = 0; k < w - 2; k++)
    fputs(t->unicode ? "─" : "-", stdout);
  fputs(t->unicode ? (bottom ? "╯" : "╮") : "+", stdout);
  term_style(t, TERM_RESET);
}

void dialog_draw(const Dialog *d, const Term *t) {
  int w = t->cols - 4 < 90 ? t->cols - 4 : 90, margin = (t->cols - w) / 2,
      top = (t->rows - 9) / 2 + 1;
  char heading[560];
  snprintf(heading, sizeof heading, "DOWNLOAD / %s", d->track.title);
  const char *labels[] = {"",
                          heading,
                          "Folder",
                          d->folder,
                          "Filename",
                          d->filename,
                          *d->error ? d->error : "Tab switch   Ctrl-U clear",
                          "Enter save   Esc cancel",
                          ""};
  int active_row = d->edit_name ? 5 : 3;
  int caret = margin + 3;
  for (int j = 0; j < 9; j++) {
    printf("\033[%d;%dH", top + j, margin + 1);
    if (j == 0 || j == 8) {
      dialog_border(t, w, j == 8);
      continue;
    }
    term_style(t, TERM_ACCENT);
    fputs(t->unicode ? "│" : "|", stdout);
    term_style(t, TERM_PANEL);
    putchar(' ');
    if (j == active_row) {
      const char *text = labels[j];
      size_t end = d->cursor[d->edit_name];
      size_t start = term_window(text, end, w - 5);
      caret += term_width(text + start, end - start);
      term_style(t, TERM_SELECT);
      term_field(text + start, w - 4);
    } else
      term_fit(t, labels[j], w - 4);
    term_style(t, TERM_PANEL);
    putchar(' ');
    term_style(t, TERM_ACCENT);
    fputs(t->unicode ? "│" : "|", stdout);
    term_style(t, TERM_RESET);
  }
  printf("\033[%d;%dH\033[?25h", top + active_row, caret);
}
