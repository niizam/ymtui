#include "playlist_ui.h"
#include "app.h"
#include "library_bus.h"
#include <stdio.h>
#include <string.h>

const Playlist *app_playlist(const App *app) {
  return playlist_get_const(&app->playlists, app->playlist_id);
}

bool playlist_directory(const App *app) {
  return app->views.current == PLAYLISTS && !app_playlist(app);
}

static void notice(App *app, const char *error, const char *success) {
  snprintf(app->notice, sizeof app->notice, "%s", error ? error : success);
}

static size_t directory_index(App *app) {
  size_t count = app->playlists.count;
  if (app->playlist_index >= count)
    app->playlist_index = count ? count - 1 : 0;
  return app->playlist_index;
}

void playlist_prompt(App *app, enum PlaylistDialogMode mode,
                     const Playlist *playlist) {
  app->playlist_dialog = (PlaylistDialog){.mode = mode};
  PlaylistDialog *d = &app->playlist_dialog;
  if (playlist) {
    d->id = playlist->id;
    if (mode == PL_DIALOG_RENAME) {
      strcpy(d->input, playlist->name);
      d->cursor = strlen(d->input);
    }
  }
}

static void add_dialog(App *app, const Track *track) {
  if (!track)
    return;
  playlist_prompt(
      app, app->playlists.count ? PL_DIALOG_ADD : PL_DIALOG_CREATE_ADD, NULL);
  app->playlist_dialog.track = *track;
  if (app->playlist_id)
    app->playlist_dialog.choice =
        playlist_find(&app->playlists, app->playlist_id);
}

void playlist_open(App *app, PlaylistId id) {
  if (playlist_find(&app->playlists, id) == app->playlists.count)
    return;
  views_remember(&app->views);
  app->views.current = PLAYLISTS;
  app->playlist_id = id;
  app->playlist_show_hidden = false;
  app->playlist_index = playlist_find(&app->playlists, id);
  app->pos[PLAYLISTS] = 0;
}

static void close_playlist(App *app) {
  size_t i = playlist_find(&app->playlists, app->playlist_id);
  if (i < app->playlists.count)
    app->playlist_index = i;
  app->playlist_id = 0;
  app->playlist_show_hidden = false;
  directory_index(app);
}

static bool edit_input(PlaylistDialog *d, int key) {
  size_t n = strlen(d->input);
  switch (key) {
  case KEY_HOME:
  case 1:
    d->cursor = 0;
    break;
  case KEY_END:
  case 5:
    d->cursor = n;
    break;
  case KEY_LEFT:
    d->cursor = utf8_prev(d->input, d->cursor);
    break;
  case KEY_RIGHT:
    d->cursor = utf8_next(d->input, d->cursor);
    break;
  case 21:
    d->cursor = 0;
    *d->input = 0;
    break;
  case 127:
  case 8: {
    size_t prev = utf8_prev(d->input, d->cursor);
    memmove(d->input + prev, d->input + d->cursor, n - d->cursor + 1);
    d->cursor = prev;
    break;
  }
  case KEY_DELETE: {
    size_t end = utf8_next(d->input, d->cursor);
    memmove(d->input + d->cursor, d->input + end, n - end + 1);
    break;
  }
  default:
    if (key >= 32 && key < 256) {
      size_t capacity =
          (d->mode == PL_DIALOG_IMPORT || d->mode == PL_DIALOG_ARTIST ||
           d->mode == PL_DIALOG_ALBUM)
              ? sizeof d->input
              : PLAYLIST_NAME_SIZE;
      if (n + 1 >= capacity) {
        strcpy(d->error, "Input is too long");
        return false;
      }
      memmove(d->input + d->cursor + 1, d->input + d->cursor,
              n - d->cursor + 1);
      d->input[d->cursor++] = (char)key;
    }
    break;
  }
  return true;
}

bool playlist_dialog_key(App *app, int key) {
  PlaylistDialog *d = &app->playlist_dialog;
  if (d->mode == PL_DIALOG_NONE)
    return false;
  *d->error = 0;
  if (key == 27 || (d->mode == PL_DIALOG_DELETE && key == 'n')) {
    d->mode = PL_DIALOG_NONE;
    return true;
  }
  const char *error = NULL;
  PlaylistId id = d->id;
  bool enter = key == 13 || key == 10;
  switch (d->mode) {
  case PL_DIALOG_DELETE:
    // A deliberate yes is required; Enter alone never deletes a playlist.
    if (key != 'y' && key != 'Y')
      return true;
    error = playlist_delete(&app->playlists, id);
    if (!error) {
      if (app->playlist_id == id)
        close_playlist(app);
      directory_index(app);
      notice(app, NULL, "Playlist deleted");
    }
    break;
  case PL_DIALOG_ADD:
    if (key == 'c') {
      d->mode = PL_DIALOG_CREATE_ADD;
      return true;
    }
    if (d->choice >= app->playlists.count)
      d->choice = app->playlists.count ? app->playlists.count - 1 : 0;
    if (app_navigate(key, &d->choice,
                     app->playlists.count ? app->playlists.count - 1 : 0, 4))
      return true;
    if (!enter)
      return true;
    if (!app->playlists.count) {
      d->mode = PL_DIALOG_CREATE_ADD;
      return true;
    }
    id = app->playlists.items[d->choice].id;
    error = playlist_add(&app->playlists, id, &d->track);
    if (!error)
      notice(app, NULL, "Added to playlist");
    break;
  case PL_DIALOG_ARTIST:
  case PL_DIALOG_ALBUM:
  case PL_DIALOG_IMPORT:
    if (!enter) {
      edit_input(d, key);
      return true;
    }
    if (d->mode == PL_DIALOG_IMPORT)
      error = app_import_playlist(app, d->input);
    else
      error = app_browse_page(
          app, d->mode == PL_DIALOG_ARTIST ? BROWSE_ARTIST : BROWSE_ALBUM,
          d->input, NULL, NULL);
    break;
  case PL_DIALOG_CREATE:
  case PL_DIALOG_CREATE_ADD:
  case PL_DIALOG_RENAME:
    if (!enter) {
      edit_input(d, key);
      return true;
    }
    if (d->mode == PL_DIALOG_RENAME) {
      error = playlist_rename(&app->playlists, id, d->input);
      if (!error)
        notice(app, NULL, "Playlist renamed");
    } else {
      bool add = d->mode == PL_DIALOG_CREATE_ADD;
      error = playlist_create(&app->playlists, d->input, add ? &d->track : NULL,
                              &id);
      if (!error) {
        if (app->views.current == PLAYLISTS && !add)
          playlist_open(app, id);
        notice(app, NULL,
               add ? "Created playlist and added track" : "Playlist created");
      }
    }
    break;
  default:
    return false;
  }
  if (error)
    snprintf(d->error, sizeof d->error, "%s", error);
  else {
    if (id && (d->mode == PL_DIALOG_DELETE || d->mode == PL_DIALOG_ADD ||
               d->mode == PL_DIALOG_CREATE || d->mode == PL_DIALOG_CREATE_ADD ||
               d->mode == PL_DIALOG_RENAME))
      library_bus_changed(id);
    d->mode = PL_DIALOG_NONE;
  }
  return true;
}

bool playlist_ui_key(App *app, int key, const Track *selected) {
  if (key == 'P') {
    if (app->views.current == PLAYLISTS)
      app->views.current = app->views.origin;
    else {
      views_remember(&app->views);
      app->views.current = PLAYLISTS;
    }
    return true;
  }
  if (key == 'A' && selected) {
    add_dialog(app, selected);
    return true;
  }
  if (app->views.current != PLAYLISTS)
    return false;

  const Playlist *p = app_playlist(app);
  if (!p) {
    app->playlist_id = 0;
    size_t i = directory_index(app);
    if (app_navigate(key, &app->playlist_index,
                     app->playlists.count ? app->playlists.count - 1 : 0,
                     app->term.page))
      return true;
    switch (key) {
    case 'i':
      playlist_prompt(app, PL_DIALOG_IMPORT, NULL);
      return true;
    case 'u':
      if (i < app->playlists.count) {
        const char *err = app_refresh_playlist(app, app->playlists.items[i].id);
        if (err)
          notice(app, err, "");
      }
      return true;
    case 'c':
      playlist_prompt(app, PL_DIALOG_CREATE, NULL);
      return true;
    case 'e':
    case 'r':
    case KEY_DELETE:
    case 10:
    case 13:
      if (i < app->playlists.count) {
        p = &app->playlists.items[i];
        if (key == 10 || key == 13)
          playlist_open(app, p->id);
        else
          playlist_prompt(app, key == 'e' ? PL_DIALOG_RENAME : PL_DIALOG_DELETE,
                          p);
      }
      return true;
    default:
      return false;
    }
  }

  size_t *i = &app->pos[PLAYLISTS];
  const char *error;
  switch (key) {
  case 'B':
  case 27:
    close_playlist(app);
    return true;
  case 'e':
    playlist_prompt(app, PL_DIALOG_RENAME, p);
    return true;
  case 'u':
    error = app_refresh_playlist(app, p->id);
    if (error)
      notice(app, error, "");
    return true;
  case 'H':
    if (*p->source) {
      app->playlist_show_hidden = !app->playlist_show_hidden;
      *i = 0;
      notice(app, NULL,
             app->playlist_show_hidden ? "Showing hidden tracks; h restores"
                                       : "Hidden tracks excluded");
    }
    return true;
  case 'h':
    if (*p->source && selected && playlist_hidden(p, selected->id)) {
      PlaylistId id = p->id;
      error = playlist_set_hidden(&app->playlists, id, selected->id, false);
      notice(app, error, "Restored track to playlist");
      if (!error)
        library_bus_changed(id);
    }
    return true;
  case 'r':
  case KEY_DELETE:
    if (selected) {
      bool imported = *p->source != 0;
      PlaylistId id = p->id;
      if (imported)
        error = playlist_set_hidden(&app->playlists, id, selected->id, true);
      else
        error = playlist_remove(&app->playlists, id,
                                app_playlist_physical(app, p, *i));
      notice(app, error,
             imported ? "Track hidden; H shows hidden tracks"
                      : "Removed from playlist");
      if (!error)
        library_bus_changed(id);
      List visible = app_view(app);
      if (*i >= visible.count)
        *i = visible.count ? visible.count - 1 : 0;
    }
    return true;
  case 'J':
  case 'K':
    if (*p->source) {
      notice(app, "Imported playlist membership is read-only", "");
      return true;
    }
    if (*i < p->count && (key == 'J' ? *i + 1 < p->count : *i > 0)) {
      size_t to = key == 'J' ? *i + 1 : *i - 1;
      PlaylistId id = p->id;
      error = playlist_move(&app->playlists, id, *i, to);
      notice(app, error, "Playlist reordered");
      if (!error) {
        *i = to;
        library_bus_changed(id);
      }
    }
    return true;
  default:
    return false;
  }
}

void playlist_directory_draw(App *app) {
  const Term *t = &app->term;
  size_t cur = directory_index(app);
  size_t first = cur / (size_t)t->page * (size_t)t->page;
  int width = t->cols - 15;
  term_line(t, 3);
  term_style(t, TERM_DIM);
  fputs("    # ", stdout);
  term_field("PLAYLIST", width);
  fputs(" TRACKS", stdout);
  for (int i = 0; i < t->page; i++) {
    term_line(t, i + 4);
    size_t k = first + (size_t)i;
    if (k >= app->playlists.count) {
      if (!app->playlists.count && i == 0) {
        term_style(t, TERM_DIM);
        fputs(" ", stdout);
        term_fit(t, "No playlists yet. c create / i import", t->cols - 2);
      }
      continue;
    }
    const Playlist *p = &app->playlists.items[k];
    term_style(t, k == cur ? TERM_SELECT : TERM_DIM);
    printf(" %s%c%2zu ", k == cur ? (t->unicode ? "›" : ">") : " ",
           *p->source ? '~' : ' ', k + 1);
    if (k != cur)
      term_style(t, TERM_BOLD);
    term_fit(t, p->name, width);
    if (k != cur)
      term_style(t, TERM_DIM);
    printf(" %6zu", p->count);
    term_style(t, TERM_RESET);
  }
}

static void box_rule(const Term *t, int width, bool bottom) {
  term_style(t, TERM_ACCENT);
  fputs(t->unicode ? (bottom ? "╰" : "╭") : "+", stdout);
  for (int i = 0; i < width - 2; i++)
    fputs(t->unicode ? "─" : "-", stdout);
  fputs(t->unicode ? (bottom ? "╯" : "╮") : "+", stdout);
  term_style(t, TERM_RESET);
}

void playlist_dialog_draw(const App *app) {
  const PlaylistDialog *d = &app->playlist_dialog;
  if (d->mode == PL_DIALOG_NONE)
    return;
  const Term *t = &app->term;
  int w = t->cols - 4 < 76 ? t->cols - 4 : 76;
  int left = (t->cols - w) / 2 + 1, top = (t->rows - 9) / 2 + 1;
  const Playlist *p = playlist_get_const(&app->playlists, d->id);
  bool choose = d->mode == PL_DIALOG_ADD;
  bool erase = d->mode == PL_DIALOG_DELETE;
  bool edit = !choose && !erase;
  bool importing = d->mode == PL_DIALOG_IMPORT;
  bool artist = d->mode == PL_DIALOG_ARTIST;
  bool album = d->mode == PL_DIALOG_ALBUM;
  const char *title = choose                            ? "ADD TO PLAYLIST"
                      : erase                           ? "DELETE PLAYLIST?"
                      : d->mode == PL_DIALOG_RENAME     ? "RENAME PLAYLIST"
                      : d->mode == PL_DIALOG_CREATE_ADD ? "CREATE & ADD TRACK"
                                                        : "NEW PLAYLIST";
  if (importing)
    title = "IMPORT YOUTUBE PLAYLIST";
  else if (artist)
    title = "OPEN ARTIST";
  else if (album)
    title = "OPEN ALBUM";
  size_t first = d->choice / 4 * 4;
  int caret = left + 2;
  for (int row = 0; row < 9; row++) {
    printf("\033[%d;%dH", top + row, left);
    if (row == 0 || row == 8) {
      box_rule(t, w, row == 8);
      continue;
    }
    term_style(t, TERM_ACCENT);
    fputs(t->unicode ? "│" : "|", stdout);
    term_style(t, TERM_PANEL);
    putchar(' ');
    if (choose && row >= 2 && row <= 5) {
      size_t index = first + (size_t)(row - 2);
      if (index < app->playlists.count) {
        const Playlist *choice = &app->playlists.items[index];
        if (index == d->choice)
          term_style(t, TERM_SELECT);
        term_fit(t, choice->name, w - 4);
      } else
        term_field("", w - 4);
    } else if (edit && row == 4) {
      size_t start = term_window(d->input, d->cursor, w - 5);
      caret += term_width(d->input + start, d->cursor - start);
      term_style(t, TERM_SELECT);
      term_field(d->input + start, w - 4);
    } else {
      const char *label = row == 1 ? title : "";
      if (row == 2 && erase)
        label = p ? p->name : "Playlist not found";
      if (row == 3 && erase)
        label = "All playlist entries will be removed.";
      if (row == 3 && edit)
        label = importing ? "YouTube playlist URL or list ID"
                : artist  ? "Channel ID, @handle or artist URL"
                          : "Name";
      if (row == 3 && album)
        label = "Album browse ID or album playlist URL";
      if (row == 2 && d->mode == PL_DIALOG_CREATE_ADD)
        label = d->track.title;
      if (row == 6)
        label = *d->error ? d->error
                : choose  ? "c Create a new playlist"
                : edit    ? "Ctrl-U clear   Left/Right edit"
                          : "";
      if (row == 7)
        label = erase       ? "y Delete   n/Esc Cancel"
                : choose    ? "j/k Select  Enter Add  Esc Cancel"
                : importing ? "Enter Import   Esc Cancel"
                : artist    ? "Enter Open   Esc Cancel"
                            : "Enter Save   Esc Cancel";
      if (row == 7 && album)
        label = "Enter Open   Esc Cancel";
      term_fit(t, label, w - 4);
    }
    term_style(t, TERM_PANEL);
    putchar(' ');
    term_style(t, TERM_ACCENT);
    fputs(t->unicode ? "│" : "|", stdout);
    term_style(t, TERM_RESET);
  }
  if (edit)
    printf("\033[%d;%dH\033[?25h", top + 4, caret);
}
