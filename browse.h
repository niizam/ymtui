#ifndef YMTUI_BROWSE_H
#define YMTUI_BROWSE_H

#include "engine.h"

#define BROWSE_ID_SIZE 128
#define BROWSE_PARAMS_SIZE 1024
#define BROWSE_TOKEN_SIZE 4096
#define BROWSE_MAX_TRACKS 2000
#define BROWSE_MAX_LINKS 512
#define BROWSE_MAX_PAGES 32

enum BrowseKind {
  BROWSE_PLAYLIST,
  BROWSE_ARTIST,
  BROWSE_ALBUM,
  BROWSE_SECTION
};

typedef struct {
  char id[BROWSE_ID_SIZE], params[BROWSE_PARAMS_SIZE];
  char title[512], subtitle[256], section[128];
  enum BrowseKind kind;
} BrowseLink;

typedef struct {
  Track *tracks;
  size_t count;
  BrowseLink *links;
  size_t link_count;
  char title[512], subtitle[512], description[2048];
  char owner[512], owner_id[BROWSE_ID_SIZE];
  char id[BROWSE_ID_SIZE], error[256];
  /* Internal parser bookkeeping. */
  size_t track_capacity, link_capacity;
  char target[BROWSE_ID_SIZE];
} BrowseResult;

/* Accept a raw list ID, VL-prefixed browse ID, or known YouTube playlist
 * URL; return the canonical raw list ID. No URL is fetched directly. */
bool browse_playlist_id(const char *input, char out[BROWSE_ID_SIZE]);

/* Exactly one metadata operation, polled from the main event loop. A valid
 * start replaces the pending operation. The caller owns the successful or
 * failed result returned by poll and must free it, even on error. Poll only
 * writes out on completion; out must not already own allocations. */
bool browse_start(enum BrowseKind kind, const char *id_or_url,
                  const char *params);
bool browse_pending(void);
bool browse_poll(BrowseResult *out);
void browse_cancel(void);
void browse_free(BrowseResult *out);

/* Artist root pages contain only a preview. The dynamically advertised
 * Top Songs expansion is a separate, paginated section. */
const BrowseLink *browse_artist_top_songs(const BrowseResult *artist);
void browse_artist_complete(BrowseResult *artist, BrowseResult *songs);

/* Parse one synthetic or server metadata page; append continuation items
 * in source order, including duplicate video IDs. The token is the track
 * shelf continuation ONLY, not the related section continuation. Caller
 * must discard the entire result on false (never refresh from partial data). */
bool browse_parse_page(enum BrowseKind kind, BrowseResult *out,
                       const char *data, bool continuation,
                       char token[BROWSE_TOKEN_SIZE]);

#endif
