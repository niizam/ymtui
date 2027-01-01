#ifndef YMTUI_APP_H
#define YMTUI_APP_H

#include "browse.h"
#include "catalog.h"
#include "dialog.h"
#include "lyrics.h"
#include "playlist_ui.h"
#include "search.h"
#include "sequence.h"
#include "state.h"
#include "term.h"
#include "views.h"
#include "watch.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
  Track *tracks;
  size_t count;
} List;

enum MetadataAction { META_NONE, META_IMPORT, META_REFRESH, META_VISIT };

typedef struct App {
  Search search;
  Results saved, local;
  Queue queue;
  Order order;
  Sequence sequence;
  Views views;
  size_t pos[VIEW_COUNT];
  PlaylistSet playlists;
  PlaylistId playlist_id;
  size_t playlist_index;
  PlaylistDialog playlist_dialog;
  bool playlist_show_hidden, playlist_filter_valid;
  Track *playlist_filtered;
  size_t playlist_filtered_count;
  uint64_t playlist_filter_revision;
  PlaylistId playlist_filter_id;
  enum MetadataAction metadata_action;
  bool metadata_bus;
  BrowseResult bus_catalog;
  uint32_t bus_catalog_id;
  enum BrowseKind bus_catalog_kind;
  PlaylistId metadata_playlist;
  enum BrowseKind metadata_kind;
  char metadata_title[512];
  Catalog catalog;
  char watch_seed[12];
  bool waiting, help;
  size_t help_top;
  Session session;
  bool checkpoint_paused;
  Lyrics lyrics;
  Dialog dialog;
  char notice[256];
  Term term;
} App;

List app_view(App *app);
const char *app_play_playlist(App *app, PlaylistId id, size_t physical_index);
const char *app_play_tracks(App *app, const Track *tracks, size_t count,
                            size_t index);
const char *app_import_playlist(App *app, const char *input);
const char *app_refresh_playlist(App *app, PlaylistId id);
const char *app_browse_page(App *app, enum BrowseKind kind, const char *id,
                            const char *params, const char *title);
size_t app_playlist_physical(const App *app, const Playlist *p, size_t index);
size_t app_saved_index(const App *app, const Track *t);
void app_start(App *app, bool start_local);
bool app_navigate(int key, size_t *index, size_t last, int page);
void app_input(App *app, int key);
bool app_poll(App *app);
void app_checkpoint(App *app, bool force);
void app_close(App *app);

#endif
