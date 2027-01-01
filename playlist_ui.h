#ifndef YMTUI_PLAYLIST_UI_H
#define YMTUI_PLAYLIST_UI_H

#include "playlist.h"
#include "term.h"

struct App;

enum PlaylistDialogMode {
  PL_DIALOG_NONE,
  PL_DIALOG_CREATE,
  PL_DIALOG_RENAME,
  PL_DIALOG_DELETE,
  PL_DIALOG_ADD,
  PL_DIALOG_CREATE_ADD,
  PL_DIALOG_IMPORT,
  PL_DIALOG_ARTIST,
  PL_DIALOG_ALBUM
};

typedef struct {
  enum PlaylistDialogMode mode;
  PlaylistId id;
  Track track; // Copy selected metadata: the source list may change.
  char input[512], error[160];
  size_t cursor, choice;
} PlaylistDialog;

const Playlist *app_playlist(const struct App *app);
bool playlist_directory(const struct App *app);
void playlist_open(struct App *app, PlaylistId id);
void playlist_prompt(struct App *app, enum PlaylistDialogMode mode,
                     const Playlist *playlist);
bool playlist_dialog_key(struct App *app, int key);
bool playlist_ui_key(struct App *app, int key, const Track *selected);
void playlist_directory_draw(struct App *app);
void playlist_dialog_draw(const struct App *app);

#endif
