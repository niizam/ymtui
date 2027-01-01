#ifndef YMTUI_LIBRARY_BUS_H
#define YMTUI_LIBRARY_BUS_H

#include "bus.h"

#define LIBRARY_PAGE_MAX 100

enum LibraryOp {
  LB_LIST_PLAYLISTS,
  LB_CREATE_PLAYLIST,
  LB_RENAME_PLAYLIST,
  LB_DELETE_PLAYLIST,
  LB_ADD_TRACK,
  LB_REMOVE_TRACK,
  LB_MOVE_TRACK,
  LB_PLAY_PLAYLIST,
  LB_LIST_TRACKS,
  LB_IMPORT_PLAYLIST,
  LB_REFRESH_PLAYLIST,
  LB_HIDE_TRACK,
  LB_SHOW_TRACK,
  LB_BROWSE_ARTIST,
  LB_BROWSE_ALBUM,
  LB_SAVE_ALBUM,
  LB_BROWSE_SECTION,
  LB_BROWSE_INFO,
  LB_BROWSE_TRACKS,
  LB_BROWSE_LINKS
};

/* id is a stable playlist ID or a browse generation, as appropriate.
 * For LB_LIST_TRACKS, offset counts rows after applying include_hidden;
 * index/to always refer to physical entries, not filtered positions.
 * limit is normalized to 1..LIBRARY_PAGE_MAX (0 means the maximum).
 * text/params are borrowed from the call, valid only during the callback. */
typedef struct {
  enum LibraryOp op;
  uint32_t id, offset, limit, index, to;
  bool include_hidden;
  const char *text, *params;
} LibraryRequest;

typedef struct {
  uint32_t id;
  const char *name, *source;
  uint32_t total, hidden;
} LibraryPlaylistRow;

typedef struct {
  uint32_t index;
  const char *video_id, *title, *artists, *album, *duration;
  const char *artist_id, *album_id;
  bool hidden;
} LibraryTrackRow;

typedef struct {
  uint32_t kind;
  const char *id, *params, *title, *subtitle, *section;
} LibraryLinkRow;

typedef struct {
  const char *id, *title, *subtitle, *description;
  uint32_t tracks, links;
} LibraryBrowseInfo;

/* Fill only the fields corresponding to the request. All returned strings
 * are borrowed: they must remain valid until library_bus_call returns.
 * For a deferred operation set deferred=true on success; the callback
 * must eventually call library_bus_complete with an error or result ID.
 * Only one deferred operation is admitted at once.
 *
 * For a synchronous playlist mutation set changed=true and changed_id
 * to emit PlaylistsChanged and schedule a redraw; changed_id=0 redraws
 * without a playlist signal (e.g. for playback). For asynchronous
 * mutations, emit library_bus_changed when the model update completes. */
typedef struct {
  bool deferred, changed;
  uint32_t id, changed_id;
  size_t count;
  LibraryPlaylistRow playlists[LIBRARY_PAGE_MAX];
  LibraryTrackRow tracks[LIBRARY_PAGE_MAX];
  LibraryLinkRow links[LIBRARY_PAGE_MAX];
  LibraryBrowseInfo info;
} LibraryReply;

/* NULL on success; otherwise a fully qualified D-Bus error name. */
typedef const char *(*LibraryCommand)(void *, const LibraryRequest *,
                                      LibraryReply *);

/* Method and signal fragments for the org.ymtui.Queue introspection XML. */
extern const char library_xml[];

void library_bus_init(void *ctx, LibraryCommand command);
void library_bus_close(void);
bool library_bus_pending(void);
/* True iff the member belongs to this extension. changed is an output. */
bool library_bus_call(Call *call, bool *changed);
void library_bus_complete(const char *error, uint32_t id);
void library_bus_changed(uint32_t playlist_id);

#endif
