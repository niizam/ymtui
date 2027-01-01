#include "browse.h"
#include "http_buffer.h"
#include "json.h"
#include "tracks.h"
#include <curl/curl.h>
#include <curl/mprintf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MUSIC "https://music.youtube.com"
#define CLIENT_VERSION "1.20261213.16.00"

static bool fail(BrowseResult *out, const char *message) {
  snprintf(out->error, sizeof out->error, "%s", message);
  return false;
}

static void append(char *dest, size_t cap, const char *text) {
  size_t used = strlen(dest);
  snprintf(dest + used, cap - used, "%s", text);
}

static void text_of(Json *text, char *dest, size_t cap) {
  Json *runs = get(text, "runs");
  if (!is_array(runs))
    append(dest, cap, str(text, "simpleText"));
  else
    for (size_t i = 0; i < length(runs); i++)
      append(dest, cap, str(at(runs, i), "text"));
}

static bool id_chars(const char *s, size_t n) {
  static const char allowed[] =
      "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
  for (size_t i = 0; i < n; i++)
    if (!strchr(allowed, s[i]) || s[i] == '\0')
      return false;
  return true;
}

static const char *url_path(const char *s) {
  static const char *const hosts[] = {
      "https://music.youtube.com/", "https://www.youtube.com/",
      "https://youtube.com/", "https://m.youtube.com/"};
  for (size_t i = 0; i < sizeof hosts / sizeof *hosts; i++)
    if (!strncmp(s, hosts[i], strlen(hosts[i])))
      return s + strlen(hosts[i]) - 1;
  return NULL;
}

static bool copy_id(const char *s, size_t n, char out[BROWSE_ID_SIZE]) {
  if (!n || n >= BROWSE_ID_SIZE || !id_chars(s, n))
    return false;
  memcpy(out, s, n);
  out[n] = 0;
  return true;
}

bool browse_playlist_id(const char *input, char out[BROWSE_ID_SIZE]) {
  if (!input)
    return false;
  const char *start = input + strspn(input, " \t\r\n");
  size_t n = strlen(start);
  while (n && strchr(" \t\r\n", start[n - 1]))
    n--;
  const char *path = url_path(start);
  if (path) {
    const char *q = strchr(path, '?');
    if (!q || (((size_t)(q - path) != 9 || strncmp(path, "/playlist", 9)) &&
               ((size_t)(q - path) != 6 || strncmp(path, "/watch", 6))))
      return false;
    start = NULL;
    while (*++q && *q != '#') {
      size_t len = strcspn(q, "&# \t\r\n");
      if (len >= 5 && !strncmp(q, "list=", 5)) {
        if (start)
          return false;
        start = q + 5;
        n = len - 5;
      }
      q += len;
      if (*q != '&')
        break;
    }
    if (!start)
      return false;
  }
  if (n > 2 && !strncmp(start, "VL", 2)) {
    start += 2;
    n -= 2;
  }
  /* Internal browseId prepends VL; leave room for both characters. */
  return n >= 2 && n < BROWSE_ID_SIZE - 2 && copy_id(start, n, out);
}

static bool artist_target(const char *input, char id[BROWSE_ID_SIZE],
                          char resolve[256]) {
  const char *start = input;
  const char *path = url_path(input);
  if (path) {
    if (!strncmp(path, "/channel/", 9))
      start = path + 9;
    else if (path[1] == '@')
      start = path + 1;
    else
      return false;
  }
  size_t n = strcspn(start, "?#");
  if (n > 2 && !strncmp(start, "UC", 2))
    return copy_id(start, n, id);
  if (n < 2 || n > 100 || *start != '@')
    return false;
  for (size_t i = 1; i < n; i++) {
    unsigned char c = (unsigned char)start[i];
    if (!id_chars(start + i, 1) && c != '.')
      return false;
  }
  snprintf(resolve, 256, MUSIC "/%.*s", (int)n, start);
  return true;
}

void browse_free(BrowseResult *out) {
  free(out->tracks);
  free(out->links);
  *out = (BrowseResult){0};
}

static Track *new_track(BrowseResult *out) {
  if (out->count >= BROWSE_MAX_TRACKS) {
    fail(out, "Playlist exceeds track limit");
    return NULL;
  }
  if (out->count == out->track_capacity) {
    size_t n = out->track_capacity ? out->track_capacity * 2 : 64;
    if (n > BROWSE_MAX_TRACKS)
      n = BROWSE_MAX_TRACKS;
    Track *p = realloc(out->tracks, n * sizeof *p);
    if (!p) {
      fail(out, "Out of memory");
      return NULL;
    }
    out->tracks = p;
    out->track_capacity = n;
  }
  Track *t = &out->tracks[out->count++];
  *t = (Track){0};
  return t;
}

static bool endpoint_kind(const char *id, enum BrowseKind *kind) {
  if (browse_id_valid(id, "MPRE"))
    *kind = BROWSE_ALBUM;
  else if (browse_id_valid(id, "UC"))
    *kind = BROWSE_ARTIST;
  else if (browse_id_valid(id, "VL"))
    *kind = BROWSE_PLAYLIST;
  else if (browse_id_valid(id, "MPAD"))
    *kind = BROWSE_SECTION;
  else
    return false;
  return true;
}

static bool add_link(BrowseResult *out, Json *endpoint, const char *title,
                     const char *subtitle, const char *section, bool more) {
  Json *be = get(endpoint, "browseEndpoint");
  const char *id = str(be, "browseId"), *params = str(be, "params");
  enum BrowseKind kind;
  if (!endpoint_kind(id, &kind) || !*title)
    return true;
  if (strlen(params) >= BROWSE_PARAMS_SIZE)
    return fail(out, "Browse endpoint parameters too long");
  if (out->link_count >= BROWSE_MAX_LINKS)
    return fail(out, "Artist exceeds related item limit");
  if (out->link_count == out->link_capacity) {
    size_t n = out->link_capacity ? out->link_capacity * 2 : 32;
    if (n > BROWSE_MAX_LINKS)
      n = BROWSE_MAX_LINKS;
    BrowseLink *p = realloc(out->links, n * sizeof *p);
    if (!p)
      return fail(out, "Out of memory");
    out->links = p;
    out->link_capacity = n;
  }
  BrowseLink *link = &out->links[out->link_count++];
  *link = (BrowseLink){.kind = more ? BROWSE_SECTION : kind};
  strcpy(link->id, id);
  strcpy(link->params, params);
  snprintf(link->title, sizeof link->title, "%s", title);
  snprintf(link->subtitle, sizeof link->subtitle, "%s", subtitle);
  snprintf(link->section, sizeof link->section, "%s", section);
  return true;
}

static Json *column(Json *row, size_t index) {
  return get(get(at(get(row, "flexColumns"), index),
                 "musicResponsiveListItemFlexColumnRenderer"),
             "text");
}

static Json *first_endpoint(Json *text) {
  return get(at(get(text, "runs"), 0), "navigationEndpoint");
}

static void thumbnail(Track *t, Json *thumb) {
  Json *items =
      get(get(get(thumb, "musicThumbnailRenderer"), "thumbnail"), "thumbnails");
  if (!length(items))
    return;
  const char *url = str(at(items, length(items) - 1), "url");
  if (!strncmp(url, "https://", 8) && strlen(url) < sizeof t->thumbnail)
    strcpy(t->thumbnail, url);
}

static bool duration_text(const char *s) {
  return *s && strchr(s, ':') && strspn(s, "0123456789:") == strlen(s);
}

static void byline(Json *text, char *dest, size_t cap) {
  Json *runs = get(text, "runs");
  if (!is_array(runs)) {
    append(dest, cap, str(text, "simpleText"));
    return;
  }
  for (size_t i = 0; i < length(runs); i++) {
    const char *s = str(at(runs, i), "text");
    if (!strcmp(s, " • ") || !strcmp(s, "•"))
      break;
    append(dest, cap, s);
  }
}

static void track_fallback(BrowseResult *out, Track *t, enum BrowseKind kind) {
  if ((kind == BROWSE_ARTIST || kind == BROWSE_ALBUM) && !*t->artists)
    snprintf(t->artists, sizeof t->artists, "%s",
             kind == BROWSE_ARTIST ? out->title : out->owner);
  if (!*t->artist_id) {
    const char *name = kind == BROWSE_ARTIST ? out->title : out->owner;
    const char *id = kind == BROWSE_ARTIST ? out->id : out->owner_id;
    if ((!*t->artists || !strcmp(name, t->artists)) &&
        browse_id_valid(id, "UC"))
      strcpy(t->artist_id, id);
  }
  if (kind == BROWSE_ALBUM) {
    if (!*t->album)
      snprintf(t->album, sizeof t->album, "%s", out->title);
    if (!*t->album_id && browse_id_valid(out->id, "MPRE"))
      strcpy(t->album_id, out->id);
  }
  track_defaults(t);
}

static bool responsive_track(BrowseResult *out, enum BrowseKind kind,
                             Json *row) {
  const char *id = str(get(row, "playlistItemData"), "videoId");
  if (!*id)
    id = str(get(first_endpoint(column(row, 0)), "watchEndpoint"), "videoId");
  if (!*id) {
    Json *button =
        get(get(get(get(row, "overlay"), "musicItemThumbnailOverlayRenderer"),
                "content"),
            "musicPlayButtonRenderer");
    id = str(get(get(button, "playNavigationEndpoint"), "watchEndpoint"),
             "videoId");
  }
  char title[512] = "";
  text_of(column(row, 0), title, sizeof title);
  /* Private/deleted entries can omit the video ID. There is no local
   * playable record to create for those, but preserve all available IDs. */
  if (!valid_id(id) || !*title)
    return true;
  Track *t = new_track(out);
  if (!t)
    return false;
  strcpy(t->id, id);
  strcpy(t->title, title);
  byline(column(row, 1), t->artists, sizeof t->artists);
  if (duration_text(t->artists))
    *t->artists = 0;
  size_t ncols = length(get(row, "flexColumns"));
  text_of(get(get(at(get(row, "fixedColumns"), 0),
                  "musicResponsiveListItemFixedColumnRenderer"),
              "text"),
          t->duration, sizeof t->duration);
  for (size_t i = 1; i < ncols; i++) {
    Json *text = column(row, i);
    Json *runs = get(text, "runs");
    char full[512] = "";
    text_of(text, full, sizeof full);
    if (!*t->duration && duration_text(full) &&
        strlen(full) < sizeof t->duration)
      strcpy(t->duration, full);
    for (size_t j = 0; j < length(runs); j++) {
      const char *bid =
          str(get(get(at(runs, j), "navigationEndpoint"), "browseEndpoint"),
              "browseId");
      if (browse_id_valid(bid, "MPRE") && !*t->album)
        snprintf(t->album, sizeof t->album, "%s", str(at(runs, j), "text"));
    }
    if (i == 2 && ncols == 3 && !*t->album && !duration_text(full) &&
        !strstr(full, "view") && !strstr(full, "play"))
      strcpy(t->album, full);
  }
  track_browse_columns(t, row);
  thumbnail(t, get(row, "thumbnail"));
  track_fallback(out, t, kind);
  return true;
}

static bool two_row(BrowseResult *out, enum BrowseKind kind, Json *row,
                    const char *section, bool allow_tracks) {
  Json *endpoint = get(row, "navigationEndpoint");
  char title[512] = "", subtitle[256] = "";
  text_of(get(row, "title"), title, sizeof title);
  text_of(get(row, "subtitle"), subtitle, sizeof subtitle);
  if (get(endpoint, "browseEndpoint"))
    return add_link(out, endpoint, title, subtitle, section, false);
  const char *id = str(get(endpoint, "watchEndpoint"), "videoId");
  if (!allow_tracks || !valid_id(id) || !*title)
    return true;
  Track *t = new_track(out);
  if (!t)
    return false;
  strcpy(t->id, id);
  strcpy(t->title, title);
  byline(get(row, "subtitle"), t->artists, sizeof t->artists);
  track_browse_text(t, get(row, "subtitle"));
  track_browse_menu(t, row);
  thumbnail(t, get(row, "thumbnailRenderer"));
  track_fallback(out, t, kind);
  return true;
}

static bool next_token(BrowseResult *out, const char *s,
                       char token[BROWSE_TOKEN_SIZE]) {
  if (!*s || strlen(s) >= BROWSE_TOKEN_SIZE)
    return fail(out, "Invalid browse continuation");
  if (*token && strcmp(token, s))
    return fail(out, "Multiple browse continuations");
  strcpy(token, s);
  return true;
}

static bool parse_items(BrowseResult *out, enum BrowseKind kind, Json *items,
                        const char *section, bool allow_links,
                        bool allow_tracks, char *token) {
  if (!is_array(items))
    return fail(out, "Missing browse items");
  size_t tracks_before = out->count, links_before = out->link_count;
  for (size_t i = 0; i < length(items); i++) {
    Json *item = at(items, i),
         *row = get(item, "musicResponsiveListItemRenderer"),
         *two = get(item, "musicTwoRowItemRenderer"),
         *cont = get(item, "continuationItemRenderer");
    if (row && allow_tracks && !responsive_track(out, kind, row))
      return false;
    if (two && allow_links && !two_row(out, kind, two, section, allow_tracks))
      return false;
    if (cont && token) {
      Json *command =
          get(get(cont, "continuationEndpoint"), "continuationCommand");
      if (!next_token(out, str(command, "token"), token))
        return false;
    }
  }
  // An explicitly empty shelf is valid. A nonempty track page containing
  // only unknown/unavailable rows is not authoritative enough to replace
  // an imported playlist (and not silently mistaken for the end of it).
  if (token && allow_tracks && length(items) && !*token &&
      tracks_before == out->count && links_before == out->link_count)
    return fail(out, "Browse page contains no usable items");
  return true;
}

static bool parse_container(BrowseResult *out, enum BrowseKind kind,
                            Json *container, bool grid, const char *section,
                            bool allow_links, bool allow_tracks, char *token) {
  if (!parse_items(out, kind, get(container, grid ? "items" : "contents"),
                   section, allow_links, allow_tracks, token))
    return false;
  if (token && !*token) {
    Json *next =
        get(at(get(container, "continuations"), 0), "nextContinuationData");
    if (next && !next_token(out, str(next, "continuation"), token))
      return false;
  }
  return true;
}

static Json *tab_sections(Json *container) {
  return get(get(get(at(get(container, "tabs"), 0), "tabRenderer"), "content"),
             "sectionListRenderer");
}

static void header_text(BrowseResult *out, Json *header) {
  text_of(get(header, "title"), out->title, sizeof out->title);
  text_of(get(header, "subtitle"), out->subtitle, sizeof out->subtitle);
  char extra[512] = "";
  text_of(get(header, "secondSubtitle"), extra, sizeof extra);
  if (*extra) {
    if (*out->subtitle)
      append(out->subtitle, sizeof out->subtitle, " / ");
    append(out->subtitle, sizeof out->subtitle, extra);
  }
  text_of(get(header, "straplineTextOne"), out->owner, sizeof out->owner);
  Track owner = {0};
  track_browse_text(&owner, get(header, "straplineTextOne"));
  Json *face = get(get(header, "facepile"), "avatarStackViewModel");
  if (!*out->owner)
    append(out->owner, sizeof out->owner, str(get(face, "text"), "content"));
  Json *command =
      get(get(get(get(face, "rendererContext"), "commandContext"), "onTap"),
          "innertubeCommand");
  track_browse_endpoint(&owner, command);
  strcpy(out->owner_id, owner.artist_id);
  Json *description = get(header, "description");
  Json *shelf = get(description, "musicDescriptionShelfRenderer");
  text_of(shelf ? get(shelf, "description") : description, out->description,
          sizeof out->description);
  if (!*out->subtitle)
    text_of(get(header, "monthlyListenerCount"), out->subtitle,
            sizeof out->subtitle);
}

static bool top_songs_title(const char *title) {
  return !strcasecmp(title, "Top songs") || !strcasecmp(title, "Songs");
}

const BrowseLink *browse_artist_top_songs(const BrowseResult *artist) {
  for (size_t i = 0; i < artist->link_count; i++) {
    const BrowseLink *link = &artist->links[i];
    if (link->kind == BROWSE_SECTION && top_songs_title(link->section) &&
        browse_id_valid(link->id, "VL"))
      return link;
  }
  return NULL;
}

/* Replace the inline preview, not the artist header, section links or ID.
 * The expansion owns its own pagination target and header. */
void browse_artist_complete(BrowseResult *artist, BrowseResult *songs) {
  free(artist->tracks);
  artist->tracks = songs->tracks;
  artist->count = songs->count;
  artist->track_capacity = songs->track_capacity;
  songs->tracks = NULL;
  songs->count = songs->track_capacity = 0;
  for (size_t i = 0; i < artist->count; i++) {
    Track *t = &artist->tracks[i];
    if (!*t->artist_id && !strcmp(t->artists, artist->title) &&
        browse_id_valid(artist->id, "UC"))
      strcpy(t->artist_id, artist->id);
  }
  browse_free(songs);
}

static bool parse_initial(BrowseResult *out, enum BrowseKind kind, Json *root,
                          char token[BROWSE_TOKEN_SIZE]) {
  Json *contents = get(root, "contents");
  Json *two = get(contents, "twoColumnBrowseResultsRenderer");
  Json *one = get(contents, "singleColumnBrowseResultsRenderer");
  Json *header = get(root, "header"), *primary = NULL, *items = NULL;
  if (two) {
    primary = get(tab_sections(two), "contents");
    items = get(get(get(two, "secondaryContents"), "sectionListRenderer"),
                "contents");
  } else {
    Json *sections =
        one ? tab_sections(one) : get(contents, "sectionListRenderer");
    items = primary = get(sections, "contents");
  }
  Json *h = get(header, "musicImmersiveHeaderRenderer");
  if (!h)
    h = get(header, "musicVisualHeaderRenderer");
  if (!h)
    h = get(header, "musicHeaderRenderer");
  if (!h)
    h = get(header, "musicDetailHeaderRenderer");
  if (!h)
    for (size_t i = 0; i < length(primary) && !h; i++)
      h = get(at(primary, i), "musicResponsiveHeaderRenderer");
  header_text(out, h);
  if (!is_array(items))
    return fail(out, "Unexpected browse response");

  Json *artist_shelf = NULL;
  if (kind == BROWSE_ARTIST) {
    for (size_t i = 0; i < length(items); i++) {
      Json *sec = at(items, i), *shelf = get(sec, "musicShelfRenderer");
      if (!shelf)
        shelf = get(sec, "musicPlaylistShelfRenderer");
      char title[128] = "";
      text_of(get(shelf, "title"), title, sizeof title);
      if (shelf && top_songs_title(title)) {
        artist_shelf = shelf;
        break;
      }
    }
  }
  bool found = false;
  for (size_t i = 0; i < length(items); i++) {
    Json *sec = at(items, i);
    Json *shelf = get(sec, "musicPlaylistShelfRenderer");
    if (!shelf && kind != BROWSE_PLAYLIST)
      shelf = get(sec, "musicShelfRenderer");
    Json *carousel = get(sec, "musicCarouselShelfRenderer");
    Json *grid = get(sec, "gridRenderer");
    Json *about = get(sec, "musicDescriptionShelfRenderer");
    if (shelf && (!found || kind == BROWSE_ARTIST)) {
      char section[128] = "", label[128] = "";
      text_of(get(shelf, "title"), section, sizeof section);
      const char *target = str(shelf, "targetId");
      if (!*target)
        target = str(shelf, "playlistId");
      bool tracks = kind != BROWSE_ARTIST || shelf == artist_shelf;
      if (*target && tracks && (kind == BROWSE_ARTIST || !found)) {
        if (strlen(target) >= sizeof out->target)
          return fail(out, "Browse target too long");
        strcpy(out->target, target);
      }
      if (!parse_container(out, kind, shelf, false, section,
                           kind != BROWSE_PLAYLIST, tracks,
                           tracks ? token : NULL))
        return false;
      if (kind == BROWSE_ARTIST) {
        text_of(get(shelf, "bottomText"), label, sizeof label);
        if (!add_link(out, get(shelf, "bottomEndpoint"),
                      *label ? label : "Show all", "", section, true))
          return false;
      }
      found = true;
    } else if (grid && kind == BROWSE_SECTION && !found) {
      if (!parse_container(out, kind, grid, true, out->title, true, true,
                           token))
        return false;
      found = true;
    } else if (carousel && (kind == BROWSE_ARTIST || kind == BROWSE_ALBUM)) {
      Json *head =
          get(get(carousel, "header"), "musicCarouselShelfBasicHeaderRenderer");
      char section[128] = "", label[128] = "";
      text_of(get(head, "title"), section, sizeof section);
      /* Videos and live performances have separate More endpoints. Never
       * mix their inline preview tracks into the artist's Top Songs. */
      if (!parse_container(out, kind, carousel, false, section, true, false,
                           NULL))
        return false;
      Json *button = get(get(head, "moreContentButton"), "buttonRenderer");
      text_of(get(button, "text"), label, sizeof label);
      if (!add_link(out, get(button, "navigationEndpoint"),
                    *label ? label : "More", "", section, true))
        return false;
      if (kind == BROWSE_ARTIST)
        found = true;
    } else if (about && kind == BROWSE_ARTIST && !*out->description) {
      text_of(get(about, "description"), out->description,
              sizeof out->description);
    }
  }
  if (!found)
    return fail(out, "Browse track list not found");
  if (!*out->title && kind != BROWSE_SECTION)
    return fail(out, "Browse title missing");
  return true;
}

static bool parse_continuation(BrowseResult *out, enum BrowseKind kind,
                               Json *root, char token[BROWSE_TOKEN_SIZE]) {
  Json *actions = get(root, "onResponseReceivedActions");
  Json *selected = NULL;
  for (size_t i = 0; i < length(actions); i++) {
    Json *action = get(at(actions, i), "appendContinuationItemsAction");
    if (!action)
      continue;
    const char *target = str(action, "targetId");
    if (*out->target && *target && strcmp(out->target, target))
      continue;
    if (selected)
      return fail(out, "Ambiguous browse continuation");
    selected = action;
  }
  if (selected)
    return parse_items(out, kind, get(selected, "continuationItems"),
                       out->title, kind != BROWSE_PLAYLIST, true, token);
  Json *continuations = get(root, "continuationContents");
  Json *shelf = get(continuations, "musicPlaylistShelfContinuation");
  if (!shelf && kind != BROWSE_PLAYLIST)
    shelf = get(continuations, "musicShelfContinuation");
  if (shelf)
    return parse_container(out, kind, shelf, false, out->title,
                           kind != BROWSE_PLAYLIST, true, token);
  Json *grid = get(continuations, "gridContinuation");
  if (grid && kind == BROWSE_SECTION)
    return parse_container(out, kind, grid, true, out->title, true, true,
                           token);
  return fail(out, "Unexpected track continuation");
}

bool browse_parse_page(enum BrowseKind kind, BrowseResult *out,
                       const char *data, bool continuation,
                       char token[BROWSE_TOKEN_SIZE]) {
  *token = 0;
  JsonDoc doc = json_parse(data);
  if (!doc.root)
    return fail(out, "Invalid browse JSON");
  bool ok = continuation ? parse_continuation(out, kind, doc.root, token)
                         : parse_initial(out, kind, doc.root, token);
  json_free(&doc);
  return ok;
}

typedef struct {
  CURLM *multi;
  CURL *easy;
  struct curl_slist *headers;
  HttpBuffer response;
  BrowseResult result, top_songs;
  enum BrowseKind kind;
  size_t pages;
  bool resolving, expanding_top_songs;
  char seen[BROWSE_MAX_PAGES][BROWSE_TOKEN_SIZE];
} BrowseRequest;

static BrowseRequest req;

static void clear_page(void) {
  if (req.multi && req.easy)
    curl_multi_remove_handle(req.multi, req.easy);
  if (req.easy)
    curl_easy_cleanup(req.easy);
  req.easy = NULL;
  free(req.response.data);
  req.response = (HttpBuffer){0};
}

bool browse_pending(void) { return req.multi != NULL; }

void browse_cancel(void) {
  clear_page();
  if (req.multi)
    curl_multi_cleanup(req.multi);
  curl_slist_free_all(req.headers);
  browse_free(&req.result);
  browse_free(&req.top_songs);
  req = (BrowseRequest){0};
}

static bool start_page(const char *field, const char *value, const char *params,
                       bool resolve) {
  char *quoted = json_quote(value);
  char *param = params && *params ? json_quote(params) : NULL;
  if (!quoted || (params && *params && !param)) {
    free(quoted);
    free(param);
    return false;
  }
  char *body = curl_maprintf(
      "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
      "\"clientVersion\":\"" CLIENT_VERSION "\",\"hl\":\"en\"}},"
      "\"%s\":%s%s%s}",
      field, quoted, param ? ",\"params\":" : "", param ? param : "");
  free(quoted);
  free(param);
  if (!body)
    return false;
  CURL *c = req.easy = curl_easy_init();
  req.response.limit = 8 * 1024 * 1024;
  bool ok = c &&
            !curl_easy_setopt(
                c, CURLOPT_URL,
                resolve ? MUSIC
                    "/youtubei/v1/navigation/resolve_url?prettyPrint=false"
                        : MUSIC "/youtubei/v1/browse?prettyPrint=false") &&
            !curl_easy_setopt(c, CURLOPT_HTTPHEADER, req.headers) &&
            !curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, body) &&
            !curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive_text) &&
            !curl_easy_setopt(c, CURLOPT_WRITEDATA, &req.response) &&
            !curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L) &&
            !curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L) &&
            !curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L) &&
            !curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "") &&
            !curl_easy_setopt(c, CURLOPT_REFERER, MUSIC "/") &&
            curl_multi_add_handle(req.multi, c) == CURLM_OK;
  curl_free(body);
  return ok;
}

static bool add_header(const char *value) {
  struct curl_slist *list = curl_slist_append(req.headers, value);
  if (!list)
    return false;
  req.headers = list;
  return true;
}

bool browse_start(enum BrowseKind kind, const char *input, const char *params) {
  char id[BROWSE_ID_SIZE] = "", target[BROWSE_ID_SIZE] = "", resolve[256] = "";
  if (!input || (params && strlen(params) >= BROWSE_PARAMS_SIZE))
    return false;
  switch (kind) {
  case BROWSE_PLAYLIST:
    if (!browse_playlist_id(input, id))
      return false;
    snprintf(target, sizeof target, "VL%s", id);
    break;
  case BROWSE_ARTIST:
    if (!artist_target(input, id, resolve))
      return false;
    strcpy(target, id);
    break;
  case BROWSE_ALBUM:
    if (!browse_id_valid(input, "MPRE"))
      return false;
    strcpy(id, input);
    strcpy(target, id);
    break;
  case BROWSE_SECTION: {
    enum BrowseKind ignored;
    if (!endpoint_kind(input, &ignored))
      return false;
    strcpy(id, input);
    strcpy(target, id);
    break;
  }
  default:
    return false;
  }

  browse_cancel();
  req.kind = kind;
  req.resolving = *resolve != 0;
  strcpy(req.result.id, id);
  req.multi = curl_multi_init();
  if (req.multi && add_header("Content-Type: application/json") &&
      add_header("Origin: " MUSIC) && add_header("X-YouTube-Client-Name: 67") &&
      add_header("X-YouTube-Client-Version: " CLIENT_VERSION) &&
      start_page(req.resolving ? "url" : "browseId",
                 req.resolving ? resolve : target, params, req.resolving))
    return true;
  browse_cancel();
  return false;
}

/* Failed requests never expose a half-refreshed playlist. */
static bool done(BrowseResult *out) {
  if (*req.result.error) {
    free(req.result.tracks);
    free(req.result.links);
    req.result.tracks = NULL;
    req.result.links = NULL;
    req.result.count = req.result.link_count = 0;
    req.result.track_capacity = req.result.link_capacity = 0;
  }
  *out = req.result;
  req.result = (BrowseResult){0};
  browse_cancel();
  return true;
}

static bool resolve_artist(const char *data) {
  JsonDoc doc = json_parse(data);
  const char *id =
      str(get(get(doc.root, "endpoint"), "browseEndpoint"), "browseId");
  bool valid = browse_id_valid(id, "UC");
  if (valid)
    strcpy(req.result.id, id);
  json_free(&doc);
  return valid;
}

bool browse_poll(BrowseResult *out) {
  if (!browse_pending())
    return false;
  int running, left;
  if (curl_multi_perform(req.multi, &running) != CURLM_OK) {
    fail(&req.result, "Browse event loop failed");
    return done(out);
  }
  CURLMsg *msg = curl_multi_info_read(req.multi, &left);
  if (!msg || msg->msg != CURLMSG_DONE)
    return false;
  long status = 0;
  curl_easy_getinfo(req.easy, CURLINFO_RESPONSE_CODE, &status);
  if (msg->data.result != CURLE_OK) {
    snprintf(req.result.error, sizeof req.result.error, "Browse failed: %s",
             curl_easy_strerror(msg->data.result));
    return done(out);
  }
  if (status != 200) {
    snprintf(req.result.error, sizeof req.result.error,
             "YouTube Music returned HTTP %ld", status);
    return done(out);
  }
  const char *data = req.response.data ? req.response.data : "";
  if (req.resolving) {
    bool valid = resolve_artist(data);
    clear_page();
    req.resolving = false;
    if (valid && start_page("browseId", req.result.id, NULL, false))
      return false;
    fail(&req.result, valid ? "Cannot start artist request"
                            : "Artist handle could not be resolved");
    return done(out);
  }
  char token[BROWSE_TOKEN_SIZE];
  BrowseResult *page = req.expanding_top_songs ? &req.top_songs : &req.result;
  enum BrowseKind kind = req.expanding_top_songs ? BROWSE_SECTION : req.kind;
  if (!browse_parse_page(kind, page, data, req.pages != 0, token)) {
    if (req.expanding_top_songs)
      snprintf(req.result.error, sizeof req.result.error, "Top Songs: %.240s",
               page->error);
    return done(out);
  }
  clear_page();
  req.pages++;
  if (req.kind == BROWSE_ARTIST && !req.expanding_top_songs) {
    const BrowseLink *top = browse_artist_top_songs(&req.result);
    if (top) {
      /* Follow the server-provided Show all endpoint, with its opaque params.
       * Use a fresh continuation stream; do not append to the root preview. */
      req.expanding_top_songs = true;
      req.pages = 0;
      strcpy(req.top_songs.id, top->id);
      if (!start_page("browseId", top->id, top->params, false)) {
        fail(&req.result, "Cannot start Top Songs lookup");
        return done(out);
      }
      return false;
    }
  }
  if (!*token) {
    if (req.expanding_top_songs)
      browse_artist_complete(&req.result, &req.top_songs);
    return done(out);
  }
  if (req.pages >= BROWSE_MAX_PAGES) {
    fail(&req.result, "Browse page limit exceeded");
    return done(out);
  }
  for (size_t i = 0; i + 1 < req.pages; i++)
    if (!strcmp(req.seen[i], token)) {
      fail(&req.result, "Repeated browse continuation");
      return done(out);
    }
  strcpy(req.seen[req.pages - 1], token);
  if (!start_page("continuation", token, NULL, false)) {
    fail(&req.result, "Cannot start browse continuation");
    return done(out);
  }
  return false;
}
