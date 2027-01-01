#include "ui.h"
#include "playback.h"
#include <stdio.h>
#include <string.h>

static void at(int row, int col) { printf("\033[%d;%dH", row, col); }

static void rule(const Term *t, int width) {
  term_style(t, TERM_RULE);
  for (int i = 0; i < width; i++)
    fputs(t->unicode ? "─" : "-", stdout);
  term_style(t, TERM_RESET);
}

static void label(const Term *t, const char *text, int width) {
  term_style(t, TERM_DIM);
  term_fit(t, text, width);
}

static void badge(const Term *t, const char *text, bool active) {
  term_style(t, active ? TERM_BADGE : TERM_DIM);
  printf(" %s ", text);
  term_style(t, TERM_RESET);
}

static const char *view_name(enum View v) {
  static const char *names[] = {"Songs", "Saved",  "Local",
                                "Queue", "Lyrics", "Playlists"};
  return names[v];
}

static void draw_tabs(const App *app) {
  const Term *t = &app->term;
  term_line(t, 1);
  term_style(t, TERM_ACCENT);
  fputs(t->unicode ? " ◆ ymtui " : " * ymtui ", stdout);
  term_style(t, TERM_RESET);
  if (app->views.current == CATALOG) {
    const CatalogPage *p = catalog_current(app);
    badge(t, p ? catalog_kind_name(p->kind) : "Catalog", true);
    if (p) {
      label(t, catalog_mode_name(p->mode), 9);
      if (t->cols >= 64)
        label(t, "v switch / Esc back", 20);
    }
    if (t->cols >= 50) {
      at(1, t->cols - 7);
      label(t, "? help", 7);
    }
    return;
  }
  int used = 9;
  static const enum View tabs[] = {SONGS,     SAVED, LOCAL,
                                   PLAYLISTS, QUEUE, LYRICS};
  for (size_t i = 0; i < sizeof tabs / sizeof *tabs; i++) {
    enum View v = tabs[i];
    char title[32];
    size_t n = v == SONGS       ? app->search.results.count
               : v == SAVED     ? app->saved.count
               : v == PLAYLISTS ? app->playlists.count
                                : app->queue.count;
    if (t->cols >= 80 &&
        (v == SONGS || v == SAVED || v == QUEUE || v == PLAYLISTS))
      snprintf(title, sizeof title, "%s %zu", view_name(v), n);
    else
      snprintf(title, sizeof title, "%s", view_name(v));
    /* At the minimum size, all six tabs still fit. */
    if (t->cols < 58) {
      const char *short_names[] = {"Find", "Save", "File", "Q", "Lyr", "List"};
      snprintf(title, sizeof title, "%s", short_names[v]);
    }
    badge(t, title, app->views.current == v);
    used += (int)strlen(title) + 2;
  }
  if (t->cols - used >= 10) {
    at(1, t->cols - 7);
    label(t, "? help", 7);
  }
}

static const char *view_title(const App *app) {
  switch (app->views.current) {
  case QUEUE:
    return app->term.unicode
               ? " ● current    + pick    * up next    ~ recommended"
               : " > current    + pick    * up next    ~ recommended";
  case LYRICS:
    return lyrics_title(&app->lyrics);
  case LOCAL:
    return "Local downloads";
  case SAVED:
    return "Your saved tracks";
  case PLAYLISTS: {
    const Playlist *p = app_playlist(app);
    return p ? p->name : "Your playlists";
  }
  case CATALOG: {
    const CatalogPage *p = catalog_current(app);
    return p ? p->result.title : "Catalog";
  }
  case VIEW_COUNT:
    break;
  case SONGS:
    return *app->search.query ? app->search.query : "Search songs and artists";
  }
  return "";
}

static int draw_search_bar(const App *app) {
  const Term *t = &app->term;
  term_line(t, 2);
  term_style(t, TERM_ACCENT);
  fputs(" / ", stdout);
  const char *text = app->search.editing ? app->search.draft : view_title(app);
  char context[1100];
  const CatalogPage *cp = catalog_current(app);
  if (!app->search.editing && app->views.current == CATALOG && cp) {
    snprintf(context, sizeof context, "%.511s / %.511s%s%.200s",
             cp->result.title, cp->result.subtitle,
             *cp->result.owner ? " / " : "", cp->result.owner);
    text = context;
  }
  const Playlist *pl = app_playlist(app);
  if (!app->search.editing && app->views.current == PLAYLISTS && pl &&
      *pl->source) {
    snprintf(context, sizeof context, "%s / imported / %zu hidden%s", pl->name,
             playlist_hidden_rows(pl),
             app->playlist_show_hidden ? " (shown)" : "");
    text = context;
  }
  bool busy = searching(UI_SEARCH) || browse_pending();
  int width = t->cols - 5 - (busy && t->cols >= 55 ? 12 : 0);
  term_style(t, app->search.editing ? TERM_SELECT : TERM_BOLD);
  fputs(" ", stdout);
  int caret = 0;
  if (app->search.editing) {
    size_t start = term_window(text, app->search.cursor, width - 1);
    caret = term_width(text + start, app->search.cursor - start);
    if (!*text) {
      term_style(t, TERM_PANEL);
      term_field("Type a song or artist...", width);
    } else
      term_field(text + start, width);
  } else
    term_fit(t, text, width);
  term_style(t, TERM_RESET);
  if (busy && t->cols >= 55) {
    at(2, t->cols - 10);
    term_style(t, TERM_ALERT);
    fputs(browse_pending() ? "  loading" : " searching", stdout);
  }
  return 5 + caret;
}

static const char *empty_message(const App *app) {
  if (app->views.current == QUEUE)
    return watch_pending() ? "Loading the Up next queue..."
                           : "Your queue is empty. Press a on a song.";
  if (app->views.current == SAVED)
    return "No saved tracks yet. Press s on a song.";
  if (app->views.current == CATALOG)
    return "No tracks in this section. v switches tabs.";
  if (app->views.current == PLAYLISTS) {
    const Playlist *p = app_playlist(app);
    return p && p->count && *p->source
               ? "All tracks hidden. Press H to view them."
               : "This playlist is empty.";
  }
  if (app->views.current == LOCAL)
    return "No downloads found in YMTUI_LIBRARY.";
  if (searching(UI_SEARCH))
    return "Searching YouTube Music...";
  if (*app->search.results.error)
    return app->search.results.error;
  return *app->search.query ? "No songs found. Try a different search."
                            : "Find something to listen to.";
}

static const char *empty_hint(const App *app) {
  switch (app->views.current) {
  case SONGS:
    return "/ search   Enter submit";
  case SAVED:
    return "Tab to browse other views";
  case LOCAL:
    return "d on a track to choose a download";
  case PLAYLISTS:
    return "A on a song adds it to a playlist";
  case QUEUE:
    return "p play next   a add to queue";
  default:
    return "";
  }
}

static void draw_list(App *app, List v, size_t cur, int width) {
  const Term *t = &app->term;
  // Keep title readable: artist joins at medium sizes, album on wide tables.
  int digits = v.count >= 1000 ? 4 : 3;
  int left = width - 16 - (digits - 3), artist = width >= 60 ? left / 3 : 0,
      album = width >= 86 ? left / 4 : 0, title = left - artist - album;
  size_t first = cur / (size_t)t->page * (size_t)t->page;
  term_line(t, 3);
  term_style(t, TERM_DIM);
  printf("   %*s ", digits, "#");
  term_field("TRACK", title);
  term_field("ARTIST", artist);
  term_field("ALBUM", album);
  term_field("TIME", 8);
  for (int i = 0; i < t->page; i++) {
    term_line(t, i + 4);
    size_t k = first + (size_t)i;
    if (k >= v.count) {
      if (!v.count) {
        int middle = t->page >= 4 ? (t->page - 3) / 2 : 0;
        if (i == middle || i == middle + 1 || i == middle + 2) {
          const char *txt = i == middle       ? empty_message(app)
                            : i == middle + 1 ? empty_hint(app)
                                              : "";
          int w = term_width(txt, strlen(txt));
          int pad = w < width - 2 ? (width - w) / 2 : 2;
          at(i + 4, pad + 1);
          term_style(t, i == middle ? TERM_BOLD : TERM_DIM);
          term_fit(t, txt, width - pad - 1);
        }
      }
      continue;
    }
    const Track *track = &v.tracks[k];
    bool focused = k == cur;
    char marker = ' ';
    if (app->views.current == QUEUE)
      marker =
          !strcmp(track->id, app->order.current) ? '>' : app->queue.kind[k];
    else if (app->views.current == PLAYLISTS && app_playlist(app) &&
             playlist_hidden(app_playlist(app), track->id))
      marker = '!';
    else if (app_saved_index(app, track) < app->saved.count)
      marker = '*';
    term_style(t, focused ? TERM_SELECT : TERM_DIM);
    printf(" %s", focused ? (t->unicode ? "›" : ">") : " ");
    if (marker == '>' && t->unicode)
      fputs("●", stdout);
    else
      putchar(marker);
    printf("%*zu ", digits, k + 1);
    if (!focused)
      term_style(t, TERM_BOLD);
    term_fit(t, track->title, title - 1);
    putchar(' ');
    if (!focused)
      term_style(t, TERM_DIM);
    if (artist) {
      term_fit(t, track->artists, artist - 1);
      putchar(' ');
    }
    if (album) {
      term_fit(t, track->album, album - 1);
      putchar(' ');
    }
    term_fit(t, track->duration, 8);
    term_style(t, TERM_RESET);
  }
}

static void side_row(const Term *t, int row, int col, const char *style,
                     const char *text) {
  at(row, col);
  term_style(t, TERM_RULE);
  fputs(t->unicode ? "│ " : "| ", stdout);
  term_style(t, style);
  term_fit(t, text, t->cols - col - 2);
  term_style(t, TERM_RESET);
}

static void draw_inspector(const App *app, const Track *selected, int col) {
  const Term *t = &app->term;
  const Track *now = playback_current();
  const char *repeat = app->order.repeat == REPEAT_ONE   ? "Repeat one"
                       : app->order.repeat == REPEAT_ALL ? "Repeat all"
                                                         : "Repeat off";
  char num[80];
  for (int row = 3; row <= t->rows - 6; row++)
    side_row(t, row, col, TERM_RESET, "");
  side_row(t, 3, col, TERM_ACCENT, "N O W   P L A Y I N G");
  side_row(t, 4, col, TERM_BOLD, now ? now->title : "Nothing playing");
  side_row(t, 5, col, TERM_DIM,
           now ? now->artists : "Select a track, then Enter");
  side_row(t, 6, col, TERM_DIM, now ? now->album : "");
  snprintf(num, sizeof num, "%s  /  %s",
           app->order.shuffle ? "Shuffle on" : "Shuffle off", repeat);
  side_row(t, 8, col, TERM_DIM, num);
  side_row(t, 10, col, TERM_ACCENT, "S E L E C T I O N");
  side_row(t, 11, col, TERM_BOLD,
           selected ? selected->title : "No track selected");
  side_row(t, 12, col, TERM_DIM, selected ? selected->artists : "");
  side_row(t, 13, col, TERM_DIM, selected ? selected->album : "");
  if (t->rows >= 22) {
    snprintf(num, sizeof num, "%zu queued  /  %zu saved", app->queue.count,
             app->saved.count);
    side_row(t, 15, col, TERM_DIM, num);
    side_row(t, 16, col, TERM_DIM, "?  Full key map");
  }
}

static void draw_progress(const Term *t, bool current) {
  term_line(t, t->rows - 3);
  int sec = current && player.ms > 0 ? player.ms / 1000 : 0;
  int total = current && player.total > 0 ? player.total / 1000 : 0;
  char elapsed[32], duration[32], volume[32];
  snprintf(elapsed, sizeof elapsed, "%d:%02d", sec / 60, sec % 60);
  if (total)
    snprintf(duration, sizeof duration, "%d:%02d", total / 60, total % 60);
  else
    strcpy(duration, "--:--");
  snprintf(volume, sizeof volume, "VOL %d%%", player.volume);
  term_style(t, TERM_DIM);
  printf(" %s  ", elapsed);
  int width =
      t->cols - (int)(strlen(elapsed) + strlen(duration) + strlen(volume)) - 9;
  if (width > 0) {
    int filled = current && player.total > 0
                     ? (int)((long long)width * player.ms / player.total)
                     : 0;
    if (filled < 0)
      filled = 0;
    if (filled > width)
      filled = width;
    term_style(t, TERM_ACCENT);
    for (int k = 0; k < filled; k++)
      fputs(t->unicode ? "█" : "=", stdout);
    term_style(t, TERM_RULE);
    for (int k = filled; k < width; k++)
      fputs(t->unicode ? "░" : "-", stdout);
  }
  term_style(t, TERM_DIM);
  printf("  %s  %s", duration, volume);
}

typedef struct {
  const char *key, *action;
} Hint;

static void draw_hints(const Term *t, int row, const Hint *hints, size_t count,
                       const Hint *last) {
  term_line(t, row);
  int used = 1,
      reserved = last ? (int)(strlen(last->key) + strlen(last->action)) + 3 : 0;
  putchar(' ');
  for (size_t i = 0; i < count; i++) {
    int n = (int)(strlen(hints[i].key) + strlen(hints[i].action)) + 3;
    if (used + n + reserved > t->cols - 1)
      break;
    term_style(t, TERM_ACCENT);
    fputs(hints[i].key, stdout);
    term_style(t, TERM_DIM);
    printf(" %s  ", hints[i].action);
    used += n;
  }
  if (last) {
    at(row, t->cols - reserved + 1);
    term_style(t, TERM_ACCENT);
    fputs(last->key, stdout);
    term_style(t, TERM_DIM);
    printf(" %s", last->action);
  }
}

#define HINTS(t, row, list, last)                                              \
  draw_hints(t, row, list, sizeof list / sizeof *list, last)

static void draw_footer(const App *app, List v, size_t cur) {
  const Term *t = &app->term;
  const Track *selected = v.count ? &v.tracks[cur] : NULL;
  const Track *now = playback_current();
  char summary[1100], count[40];
  term_line(t, t->rows - 5);
  rule(t, t->cols - 1);
  const CatalogPage *cp = catalog_current(app);
  bool catalog_other =
      app->views.current == CATALOG && cp && cp->mode != CATALOG_TRACKS;
  if (catalog_other && catalog_count(app)) {
    snprintf(count, sizeof count, " %zu / %zu ", cur + 1, catalog_count(app));
    at(t->rows - 5, t->cols - (int)strlen(count));
    term_style(t, TERM_DIM);
    fputs(count, stdout);
  } else if (selected || (playlist_directory(app) && app->playlists.count)) {
    snprintf(count, sizeof count, " %zu / %zu ",
             selected ? cur + 1 : app->playlist_index + 1,
             selected ? v.count : app->playlists.count);
    at(t->rows - 5, t->cols - (int)strlen(count));
    term_style(t, TERM_DIM);
    fputs(count, stdout);
  }
  term_line(t, t->rows - 4);
  const char *state = !now ? "IDLE" : player.paused ? "PAUSED" : "PLAYING";
  badge(t, state, now && !player.paused);
  fputs(" ", stdout);
  if (now)
    snprintf(summary, sizeof summary, "%s  /  %s", now->title, now->artists);
  else
    snprintf(summary, sizeof summary, "Select a track to play");
  term_style(t, TERM_BOLD);
  int room = t->cols - (int)strlen(state) - 4;
  if (t->cols >= 78) {
    const char *repeat = app->order.repeat == REPEAT_ONE   ? "ONE"
                         : app->order.repeat == REPEAT_ALL ? "ALL"
                                                           : "OFF";
    char modes[48];
    snprintf(modes, sizeof modes, "SHUF %s  RPT %s",
             app->order.shuffle ? "ON" : "OFF", repeat);
    int mode_width = (int)strlen(modes);
    term_fit(t, summary, room - mode_width - 3);
    at(t->rows - 4, t->cols - mode_width);
    term_style(t, TERM_DIM);
    fputs(modes, stdout);
  } else
    term_fit(t, summary, room);
  draw_progress(t, now != NULL);
  term_line(t, t->rows - 2);
  if (*app->notice) {
    term_style(t, TERM_ALERT);
    fputs(" ! ", stdout);
    term_fit(t, app->notice, t->cols - 4);
  } else if (playlist_directory(app) && app->playlists.count) {
    const Playlist *p = &app->playlists.items[app->playlist_index];
    snprintf(summary, sizeof summary, "%s / %s / %zu tracks%s", p->name,
             *p->source ? "Imported" : "Local", p->count,
             *p->source ? " (u refresh)" : "");
    term_style(t, TERM_DIM);
    printf(" %s ", t->unicode ? "›" : ">");
    term_fit(t, summary, t->cols - 4);
  } else if (catalog_other && cp->mode == CATALOG_LINKS &&
             cur < cp->result.link_count) {
    const BrowseLink *link = &cp->result.links[cur];
    snprintf(summary, sizeof summary, "%s / %s", link->section, link->title);
    term_style(t, TERM_DIM);
    term_fit(t, summary, t->cols - 1);
  } else if (selected) {
    snprintf(summary, sizeof summary, "%s  /  %s%s%s", selected->title,
             selected->artists, *selected->album ? "  /  " : "",
             selected->album);
    term_style(t, TERM_DIM);
    printf(" %s ", t->unicode ? "›" : ">");
    term_fit(t, summary, t->cols - 4);
  } else {
    term_style(t, TERM_DIM);
    fputs(" ", stdout);
    term_fit(t, app->order.shuffle ? "Shuffle on" : "Shuffle off", t->cols - 2);
  }
  static const Hint help = {"?", "help"}, quit = {"q", "quit"};
  static const Hint search[] = {{"Enter", "search"},
                                {"Esc", "cancel"},
                                {"^U", "clear"},
                                {"arrows", "edit"}};
  static const Hint edit[] = {
      {"Left/Right", "move"}, {"Backspace", "delete"}, {"Home/End", "jump"}};
  static const Hint lyrics[] = {
      {"j/k", "scroll"}, {"r", "romanize"}, {"L", "back"}};
  static const Hint queue[] = {{"Enter", "play"}, {"J/K", "move"},
                               {"r", "remove"},   {"p", "next"},
                               {"C", "clear"},    {"Q", "back"}};
  static const Hint browse[] = {
      {"Enter", "play"}, {"a", "queue"},    {"A", "playlist"},
      {"i", "artist"},   {"o", "album"},    {"s", "save"},
      {"p", "next"},     {"d", "download"}, {"Tab", "views"}};
  static const Hint playlists[] = {{"Enter", "open"}, {"i", "import"},
                                   {"c", "create"},   {"u", "refresh"},
                                   {"e", "rename"},   {"r", "delete"}};
  static const Hint playlist_tracks[] = {{"Enter", "play"}, {"r", "remove"},
                                         {"B", "back"},     {"J/K", "move"},
                                         {"A", "playlist"}, {"e", "rename"}};
  static const Hint imported_tracks[] = {{"Enter", "play"}, {"r", "hide"},
                                         {"H", "hidden"},   {"h", "restore"},
                                         {"u", "refresh"},  {"B", "back"}};

  static const Hint catalog_tracks[] = {{"Enter", "play"},
                                        {"v", "browse"},
                                        {"i", "artist"},
                                        {"B", "back"},
                                        {"A", "playlist"}};
  static const Hint album_tracks[] = {{"Enter", "play"},
                                      {"C", "save album"},
                                      {"v", "browse"},
                                      {"B", "back"},
                                      {"i", "artist"}};
  static const Hint catalog_links[] = {
      {"Enter", "open"}, {"v", "tracks/about"}, {"B", "back"}};
  static const Hint controls[] = {{"/", "find"},    {"Space", "pause"},
                                  {"+/-", "vol"},   {"b/n", "skip"},
                                  {"z", "shuffle"}, {"R", "repeat"}};
  if (app->search.editing) {
    const Hint interrupt = {"^C", "quit"};
    HINTS(t, t->rows - 1, search, NULL);
    HINTS(t, t->rows, edit, &interrupt);
  } else {
    switch (app->views.current) {
    case LYRICS:
      HINTS(t, t->rows - 1, lyrics, &help);
      break;
    case QUEUE:
      HINTS(t, t->rows - 1, queue, &help);
      break;
    case CATALOG:
      if (catalog_other)
        HINTS(t, t->rows - 1, catalog_links, &help);
      else if (cp && cp->kind == BROWSE_ALBUM)
        HINTS(t, t->rows - 1, album_tracks, &help);
      else
        HINTS(t, t->rows - 1, catalog_tracks, &help);
      break;
    case PLAYLISTS:
      if (playlist_directory(app))
        HINTS(t, t->rows - 1, playlists, &help);
      else if (app_playlist(app) && *app_playlist(app)->source)
        HINTS(t, t->rows - 1, imported_tracks, &help);
      else
        HINTS(t, t->rows - 1, playlist_tracks, &help);
      break;
    default:
      HINTS(t, t->rows - 1, browse, &help);
      break;
    }
    HINTS(t, t->rows, controls, &quit);
  }
}

/* Single-column, scrollable key reference so even small terminals can use it.
 */
static void draw_help(App *app) {
  const Term *t = &app->term;
  static const char *keys[][2] = {
      {"NAVIGATION", ""},
      {"/", "Edit search"},
      {"Enter / Esc", "Submit / cancel"},
      {"j/k or arrows", "Move / scroll"},
      {"PgUp / PgDn", "Move a page"},
      {"g/G, Home/End", "First / last"},
      {"Tab", "Cycle views"},
      {"l / Q / L", "Local/Queue/Lyrics"},
      {"P", "Playlists"},
      {"PLAYBACK", ""},
      {"Enter", "Play selected track"},
      {"Space / x", "Pause / stop"},
      {"b / n", "Previous / next track"},
      {"Left / Right", "Seek 10 seconds"},
      {"- / +", "Volume by 5%"},
      {"z / R", "Shuffle / repeat"},
      {"LIBRARY", ""},
      {"a / p", "Queue / play next"},
      {"J / K", "Reorder queue"},
      {"r / C", "Remove / clear (Queue)"},
      {"r", "Romanize (Lyrics)"},
      {"s", "Save / unsave track"},
      {"PLAYLISTS", ""},
      {"A", "Add track to playlist"},
      {"i / I", "Artist / enter artist ID"},
      {"o / O", "Album / enter album ID"},
      {"C", "Save album as playlist"},
      {"v", "Tracks / browse / about"},
      {"B / Esc", "Back from catalog"},
      {"c / e", "Create / rename"},
      {"r / Delete", "Delete or hide track"},
      {"i / u", "Import / refresh list"},
      {"H / h", "Show hidden / restore"},
      {"J / K", "Reorder playlist"},
      {"B / Esc", "Back to playlists"},
      {"d / D", "Download / cancel"},
      {"q / Ctrl-C", "Quit player"},
  };
  const size_t count = sizeof keys / sizeof *keys;
  int visible = t->rows - 3;
  size_t max = count > (size_t)visible ? count - (size_t)visible : 0;
  if (app->help_top > max)
    app->help_top = max;
  term_line(t, 1);
  term_style(t, TERM_ACCENT);
  fputs(" ymtui / keyboard shortcuts", stdout);
  term_line(t, 2);
  rule(t, t->cols - 1);
  for (int i = 0; i < visible; i++) {
    term_line(t, i + 3);
    size_t k = app->help_top + (size_t)i;
    if (k >= count)
      continue;
    if (!*keys[k][1]) {
      term_style(t, TERM_ACCENT);
      printf("  %s", keys[k][0]);
      continue;
    }
    printf("  ");
    term_style(t, TERM_BOLD);
    term_fit(t, keys[k][0], 20);
    term_style(t, TERM_DIM);
    term_fit(t, keys[k][1], t->cols - 23);
  }
  term_line(t, t->rows);
  term_style(t, TERM_DIM);
  term_fit(t, " j/k scroll   Esc or ? close", t->cols - 1);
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
  if (app->help) {
    draw_help(app);
    term_style(t, TERM_RESET);
    fflush(stdout);
    return;
  }
  List list = app_view(app);
  size_t *position = &app->pos[app->views.current];
  const CatalogPage *cp = catalog_current(app);
  bool catalog_other =
      app->views.current == CATALOG && cp && cp->mode != CATALOG_TRACKS;
  if (catalog_other) {
    size_t count = catalog_count(app);
    size_t last = cp->mode == CATALOG_ABOUT
                      ? (count > (size_t)t->page ? count - (size_t)t->page : 0)
                      : (count ? count - 1 : 0);
    if (*position > last)
      *position = last;
  } else if (app->views.current != LYRICS && *position >= list.count)
    *position = list.count ? list.count - 1 : 0;
  size_t selected = *position;
  draw_tabs(app);
  int caret = draw_search_bar(app);
  if (app->views.current == LYRICS) {
    term_line(t, 3);
    const Track *now = playback_current();
    term_style(t, TERM_ACCENT);
    fputs("  ", stdout);
    term_fit(t, now ? now->title : "Nothing playing", t->cols - 3);
    lyrics_draw(&app->lyrics, t, selected);
  } else if (catalog_other) {
    catalog_draw(app);
  } else if (playlist_directory(app)) {
    playlist_directory_draw(app);
  } else {
    bool side = t->cols >= 110 && t->rows >= 20;
    int width = side ? t->cols - 34 : t->cols;
    draw_list(app, list, selected, width);
    if (side)
      draw_inspector(app, list.count ? &list.tracks[selected] : NULL,
                     width + 1);
  }
  draw_footer(app, list, selected);
  if (app->dialog.open)
    dialog_draw(&app->dialog, t);
  playlist_dialog_draw(app);
  term_style(t, TERM_RESET);
  if (app->search.editing && !app->dialog.open &&
      app->playlist_dialog.mode == PL_DIALOG_NONE) {
    at(2, caret);
    fputs("\033[?25h", stdout);
  }
  fflush(stdout);
}
