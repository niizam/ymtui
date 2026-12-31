#define _XOPEN_SOURCE 700
#include "ui.h"
#include "playback.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void draw_tabs(const App *app) {
  const Term *t = &app->term;
  term_line(t, 1);
  term_style(t, TERM_RED);
  printf(" ymtui ");
  term_style(t, app->views.current == SONGS ? TERM_BOLD : TERM_DIM);
  printf("%cSongs %zu ", app->views.current == SONGS ? '>' : ' ',
         app->search.results.count);
  term_style(t, app->views.current == SAVED ? TERM_BOLD : TERM_DIM);
  printf("%cSaved %zu ", app->views.current == SAVED ? '>' : ' ',
         app->saved.count);
  term_style(t, app->views.current == LOCAL ? TERM_BOLD : TERM_DIM);
  printf("%cLocal", app->views.current == LOCAL ? '>' : ' ');
  term_style(t, app->views.current == QUEUE ? TERM_BOLD : TERM_DIM);
  printf(" %cQueue", app->views.current == QUEUE ? '>' : ' ');
  if (t->cols >= 47)
    printf(" %zu", app->queue.count);
  term_style(t, app->views.current == LYRICS ? TERM_BOLD : TERM_DIM);
  printf(" %cLyrics", app->views.current == LYRICS ? '>' : ' ');
  if (t->cols >= 76) {
    term_style(t, TERM_BOLD);
    printf("  %s%s", app->order.shuffle ? "Shuffle " : "",
           app->order.repeat == REPEAT_ONE   ? "Repeat 1"
           : app->order.repeat == REPEAT_ALL ? "Repeat all"
                                             : "");
  }
}

static const char *view_title(const App *app) {
  if (app->search.editing)
    return app->search.draft;
  switch (app->views.current) {
  case QUEUE:
    return "> current   + pick   * Up next   ~ recommended";
  case LYRICS:
    return lyrics_title(&app->lyrics);
  case LOCAL:
    return "Local downloads";
  case SAVED:
    return "Saved songs";
  case SONGS:
    return app->search.query;
  }
  return "";
}

static int draw_search_bar(const App *app) {
  const Term *t = &app->term;
  term_line(t, 2);
  term_style(t, TERM_RED);
  printf("  / ");
  term_style(t, TERM_RESET);
  const char *text = view_title(app);
  if (!*text && !app->search.editing) {
    term_style(t, TERM_DIM);
    text = "Search songs and artists";
  }
  // Keep the insertion point visible when typing a long query.
  if (app->search.editing) {
    int width = 0;
    size_t start = strlen(text);
    while (start) {
      size_t prev = utf8_prev(text, start);
      wchar_t wc;
      int w = mbtowc(&wc, text + prev, start - prev) > 0 ? wcwidth(wc) : 1;
      width += w > 0 ? w : 1;
      if (width > t->cols - 6)
        break;
      start = prev;
    }
    text += start;
  }
  return term_render(text, t->cols - 5);
}

static const char *empty_message(const App *app) {
  if (app->views.current == QUEUE)
    return watch_pending() ? "Loading the Up next queue..."
                           : "Nothing queued. Press a on a song to add it.";
  if (app->views.current == SAVED)
    return "Press s on a song to save it.";
  if (app->views.current == LOCAL)
    return "No downloads found in YMTUI_LIBRARY";
  if (searching(UI_SEARCH))
    return "Searching YouTube Music...";
  if (*app->search.results.error)
    return app->search.results.error;
  return *app->search.query ? "No songs found. Try another search."
                            : "Type a query and press Enter.";
}

static void draw_content(App *app, List v, size_t cur) {
  const Term *t = &app->term;
  term_line(t, 3);
  term_style(t, TERM_DIM);
  if (app->views.current == LYRICS) {
    const Track *now = playback_current();
    printf("  ");
    term_field(now               ? now->title
               : *app->lyrics.id ? app->lyrics.id
                                 : "Nothing playing",
               t->cols - 3);
    lyrics_draw(&app->lyrics, t, cur);
    return;
  }
  int left = t->cols - 14, artist = t->cols >= 62 ? left / 3 : 0,
      album = t->cols >= 100 ? left / 4 : 0, title = left - artist - album;
  size_t first = cur / (size_t)t->page * t->page;
  printf("    ");
  term_field("TITLE", title);
  term_field("ARTIST", artist);
  term_field("ALBUM", album);
  printf("TIME");
  for (int i = 0; i < t->page; i++) {
    term_line(t, i + 4);
    size_t k = first + i;
    if (k >= v.count) {
      if (i == 0) {
        term_style(t, TERM_DIM);
        printf("  ");
        term_field(empty_message(app), t->cols - 3);
      }
      continue;
    }
    Track *track = &v.tracks[k];
    if (k == cur)
      term_style(t, TERM_SELECT);
    char marker = ' ';
    if (app->views.current == QUEUE)
      marker =
          !strcmp(track->id, app->order.current) ? '>' : app->queue.kind[k];
    else if (app_saved_index(app, track) < app->saved.count)
      marker = '*';
    printf(" %c  ", marker);
    term_field(track->title, title - 1);
    putchar(' ');
    if (artist) {
      term_field(track->artists, artist - 1);
      putchar(' ');
    }
    if (album) {
      term_field(track->album, album - 1);
      putchar(' ');
    }
    term_field(track->duration, 9);
  }
}

static void draw_progress(const Term *t, bool current) {
  term_line(t, t->rows - 3);
  if (current) {
    int sec = player.ms / 1000, total = player.total / 1000;
    char info[80];
    int n = snprintf(info, sizeof info, "  %d:%02d / %d:%02d   Vol %d%%  ",
                     sec / 60, sec % 60, total / 60, total % 60, player.volume);
    printf("%s", info);
    int width = t->cols - n - 2;
    int filled =
        player.total ? (int)((long long)width * player.ms / player.total) : 0;
    term_style(t, TERM_RED);
    for (int k = 0; k < filled; k++)
      putchar('=');
    term_style(t, TERM_DIM);
    for (int k = filled; k < width; k++)
      putchar('-');
  } else
    printf("  Volume %d%%", player.volume);
}

static const char *key_hints(const App *app) {
  if (app->search.editing)
    return "Enter search   Esc cancel   ^U clear";
  if (app->views.current == LYRICS)
    return "j/k scroll  PgUp/PgDn page  g/G top/bottom  r romanize  L or Tab "
           "back";
  if (app->views.current == QUEUE)
    return "Enter play  J/K move  p next  r remove  C clear  d download  Q "
           "back";
  return "p play next  a add  Q queue  n skip  d download  l local  s save  "
         "Tab saved";
}

static void draw_footer(const App *app, List v, size_t cur) {
  const Term *t = &app->term;
  Track *selected = v.count ? &v.tracks[cur] : NULL;
  term_line(t, t->rows - 5);
  term_style(t, TERM_BOLD);
  if (selected) {
    char detail[1100];
    snprintf(detail, sizeof detail, "%s  /  %s%s%s", selected->title,
             selected->artists, *selected->album ? "  /  " : "",
             selected->album);
    printf("  ");
    term_field(detail, t->cols - 3);
  }
  term_line(t, t->rows - 4);
  term_style(t, TERM_DIM);
  const Track *current = playback_current();
  if (current) {
    char now[1100];
    snprintf(now, sizeof now, "%s   %s  /  %s",
             player.paused ? "Paused" : "Playing", current->title,
             current->artists);
    term_style(t, TERM_BOLD);
    printf("  ");
    term_field(now, t->cols - 3);
  } else if (selected) {
    printf("  ");
    printf("%s", t->cols >= 48 ? WATCH : "Video ID  ");
    printf("%s", selected->id);
  }
  draw_progress(t, current != NULL);
  term_line(t, t->rows - 2);
  term_style(t, TERM_RED);
  if (*app->notice) {
    printf("  ");
    term_field(app->notice, t->cols - 3);
  } else if (selected)
    printf("  %zu / %zu", cur + 1, v.count);
  term_line(t, t->rows - 1);
  term_style(t, TERM_RESET);
  printf("  ");
  term_field(key_hints(app), t->cols - 3);
  term_line(t, t->rows);
  term_style(t, TERM_DIM);
  printf("  ");
  if (app->search.editing)
    term_field("Backspace delete   ^C quit", t->cols - 3);
  else {
    term_field(t->cols >= 66
                   ? "Space pause  b/n prev/next  z shuffle  R repeat  <> "
                     "seek  +/- vol  x stop  / q"
                   : "Space pause  <> seek  +/- vol  / find  q",
               t->cols - 3);
  }
}

void ui_draw(App *app) {
  Term *t = &app->term;
  term_resize(t);
  fputs("\033[?25l\033[H", stdout);
  if (t->cols < 42 || t->rows < 10) {
    t->page = 1;
    fputs("\033[2J", stdout);
    term_field("Resize to 42x10   ^C quit", t->cols - 1);
    fflush(stdout);
    return;
  }
  List list = app_view(app);
  size_t selected = app->pos[app->views.current];
  draw_tabs(app);
  int used = draw_search_bar(app);
  draw_content(app, list, selected);
  draw_footer(app, list, selected);
  if (app->dialog.open)
    dialog_draw(&app->dialog, t);
  term_style(t, TERM_RESET);
  if (app->search.editing) {
    printf("\033[2;%dH", 5 + used);
    fputs("\033[?25h", stdout);
  }
  fflush(stdout);
}
