#include "watch.h"
#include "http_buffer.h"
#include "json.h"
#include "roman.h"
#include "tracks.h"
#include <curl/curl.h>
#include <curl/mprintf.h>
#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MUSIC "https://music.youtube.com"
#define CLIENT_VERSION "1.20261213.16.00"

static void append(char *dest, size_t cap, const char *text) {
  size_t used = strlen(dest);
  snprintf(dest + used, cap - used, "%s", text);
}
static void runs_text(Json *text, char *dest, size_t cap) {
  Json *runs = get(text, "runs");
  if (!runs) {
    append(dest, cap, str(text, "simpleText"));
    return;
  }
  for (size_t i = 0; i < length(runs); i++)
    append(dest, cap, str(at(runs, i), "text"));
}
static void thumbnail(Track *t, Json *thumb) {
  Json *thumbs = get(get(thumb, "musicThumbnailRenderer"), "thumbnail");
  thumbs = get(thumbs ? thumbs : thumb, "thumbnails");
  if (length(thumbs)) {
    const char *url = str(at(thumbs, length(thumbs) - 1), "url");
    if (!strncmp(url, "https://", 8) && strlen(url) < sizeof t->thumbnail)
      strcpy(t->thumbnail, url);
  }
}
static Track *add(WatchList *list, const char *id) {
  if (!valid_id(id) || list->count >= WATCH_QUEUE_LIMIT ||
      track_index(list->tracks, list->count, id) < list->count)
    return NULL;
  Track *t = &list->tracks[list->count++];
  *t = (Track){0};
  strcpy(t->id, id);
  return t;
}
static Json *tabs_of(Json *root) {
  return get(get(get(get(get(root, "contents"),
                         "singleColumnMusicWatchNextResultsRenderer"),
                     "tabbedRenderer"),
                 "watchNextTabbedResultsRenderer"),
             "tabs");
}
static Json *panel_of(Json *root) {
  Json *tab = get(at(tabs_of(root), 0), "tabRenderer");
  return get(get(get(tab, "content"), "musicQueueRenderer"), "content");
}

// Stage 1: the seed track, the automix pointer and the tab browse IDs.
void parse_watch_shell(Watch *w, const char *data, char *playlist, size_t psize,
                       char *params, size_t qsize, char *context, size_t csize,
                       char *lyrics_id, size_t lsize, char *related_id,
                       size_t rsize) {
  *playlist = *params = *context = *lyrics_id = *related_id = 0;
  JsonDoc doc = json_parse(data);
  Json *root = doc.root;
  Json *tabs = tabs_of(root);
  if (!is_array(tabs)) {
    strcpy(w->error, "Unexpected watch response");
    json_free(&doc);
    return;
  }
  snprintf(context, csize, "%s", str(root, "queueContextParams"));
  for (size_t i = 0; i < length(tabs); i++) {
    Json *tab = get(at(tabs, i), "tabRenderer");
    const char *id =
        str(get(get(tab, "endpoint"), "browseEndpoint"), "browseId");
    if (!strncmp(id, "MPLY", 4))
      snprintf(lyrics_id, lsize, "%s", id);
    else if (!strncmp(id, "MPTR", 4))
      snprintf(related_id, rsize, "%s", id);
  }
  Json *items = get(get(panel_of(root), "playlistPanelRenderer"), "contents");
  for (size_t i = 0; i < length(items); i++) {
    Json *preview =
        get(get(get(at(items, i), "automixPreviewVideoRenderer"), "content"),
            "automixPlaylistVideoRenderer");
    Json *endpoint =
        get(get(preview, "navigationEndpoint"), "watchPlaylistEndpoint");
    if (endpoint) {
      snprintf(playlist, psize, "%s", str(endpoint, "playlistId"));
      snprintf(params, qsize, "%s", str(endpoint, "params"));
    }
  }
  json_free(&doc);
}

// Stage 2 and continuations: playlistPanelVideoRenderer entries.
void parse_watch_queue(WatchList *out, const char *data, bool continuation) {
  JsonDoc doc = json_parse(data);
  Json *root = doc.root;
  Json *panel = continuation ? get(get(root, "continuationContents"),
                                   "playlistPanelContinuation")
                             : get(panel_of(root), "playlistPanelRenderer");
  Json *items = get(panel, "contents");
  for (size_t i = 0; i < length(items); i++) {
    Json *v = get(at(items, i), "playlistPanelVideoRenderer");
    if (!v)
      v = get(get(get(at(items, i), "playlistPanelVideoWrapperRenderer"),
                  "primaryRenderer"),
              "playlistPanelVideoRenderer");
    Track *t = v ? add(out, str(v, "videoId")) : NULL;
    if (!t)
      continue;
    runs_text(get(v, "title"), t->title, sizeof t->title);
    runs_text(get(v, "shortBylineText"), t->artists, sizeof t->artists);
    Json *runs = get(get(v, "longBylineText"), "runs");
    bool album = false;
    for (size_t j = 0; j < length(runs); j++) {
      const char *s = str(at(runs, j), "text");
      if (!strcmp(s, " • ")) {
        if (album)
          break;
        album = true;
      } else if (album)
        append(t->album, sizeof t->album, s);
    }
    runs_text(get(v, "lengthText"), t->duration, sizeof t->duration);
    thumbnail(t, get(v, "thumbnail"));
    track_browse_text(t, get(v, "shortBylineText"));
    track_browse_text(t, get(v, "longBylineText"));
    track_browse_menu(t, v);
    track_defaults(t);
  }
  json_free(&doc);
}

void parse_lyrics(Watch *w, const char *data) {
  free(w->lyrics);
  w->lyrics = NULL;
  *w->source = 0;
  JsonDoc doc = json_parse(data);
  Json *sections =
      get(get(get(doc.root, "contents"), "sectionListRenderer"), "contents");
  for (size_t i = 0; i < length(sections) && !w->lyrics; i++) {
    Json *shelf = get(at(sections, i), "musicDescriptionShelfRenderer");
    if (!shelf)
      continue;
    Json *description = get(shelf, "description");
    Json *runs = get(description, "runs");
    const char *simple = str(description, "simpleText");
    size_t size = length(runs) ? 1 : strlen(simple) + 1;
    for (size_t j = 0; j < length(runs); j++)
      size += strlen(str(at(runs, j), "text"));
    if (size > LYRICS_LIMIT) {
      strcpy(w->error, "Lyrics too long");
      break;
    }
    w->lyrics = calloc(size, 1);
    if (!w->lyrics) {
      strcpy(w->error, "Out of memory");
      break;
    }
    if (length(runs))
      for (size_t j = 0; j < length(runs); j++)
        append(w->lyrics, size, str(at(runs, j), "text"));
    else
      strcpy(w->lyrics, simple);
    runs_text(get(shelf, "footer"), w->source, sizeof w->source);
  }
  json_free(&doc);
}

// Related: songs from the "You might also like" shelf.
void parse_related(WatchList *out, const char *data) {
  JsonDoc doc = json_parse(data);
  Json *sections =
      get(get(get(doc.root, "contents"), "sectionListRenderer"), "contents");
  for (size_t i = 0; i < length(sections); i++) {
    Json *shelf = get(at(sections, i), "musicCarouselShelfRenderer");
    Json *items = get(shelf, "contents");
    if (!length(items) || !get(at(items, 0), "musicResponsiveListItemRenderer"))
      continue;
    for (size_t j = 0; j < length(items); j++) {
      Json *row = get(at(items, j), "musicResponsiveListItemRenderer");
      Json *cols = get(row, "flexColumns");
      Json *first =
          get(get(at(cols, 0), "musicResponsiveListItemFlexColumnRenderer"),
              "text");
      const char *id = str(get(row, "playlistItemData"), "videoId");
      if (!*id)
        id = str(get(get(at(get(first, "runs"), 0), "navigationEndpoint"),
                     "watchEndpoint"),
                 "videoId");
      Track *t = row ? add(out, id) : NULL;
      if (!t)
        continue;
      runs_text(first, t->title, sizeof t->title);
      runs_text(
          get(get(at(cols, 1), "musicResponsiveListItemFlexColumnRenderer"),
              "text"),
          t->artists, sizeof t->artists);
      runs_text(
          get(get(at(cols, 2), "musicResponsiveListItemFlexColumnRenderer"),
              "text"),
          t->album, sizeof t->album);
      thumbnail(t, get(row, "thumbnail"));
      track_browse_columns(t, row);
      track_defaults(t);
    }
    break;
  }
  json_free(&doc);
}

// POST an InnerTube request as the YouTube Music web client (WEB_REMIX).
static const char client_context[] =
    "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
    "\"clientVersion\":\"" CLIENT_VERSION "\",\"hl\":\"en\"}},";

// Takes ownership of a request body allocated by curl_maprintf.
static char *innertube(CURL *curl, const char *endpoint, char *body,
                       char error[160]) {
  if (!body) {
    strcpy(error, "Out of memory");
    return NULL;
  }
  char url[128];
  snprintf(url, sizeof url, MUSIC "/youtubei/v1/%s?prettyPrint=false",
           endpoint);
  HttpBuffer response = {.limit = 16 * 1024 * 1024};
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
  CURLcode code = curl_easy_perform(curl);
  curl_free(body);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  if (code != CURLE_OK) {
    snprintf(error, 160, "/%.20s request failed: %.100s", endpoint,
             curl_easy_strerror(code));
  } else if (status != 200)
    snprintf(error, 160, "/%.20s returned HTTP %ld", endpoint, status);
  else if (response.data)
    return response.data;
  else
    strcpy(error, "Empty response");
  free(response.data);
  return NULL;
}

// The watch page supplies the parameters for the radio request and the
// browse IDs for the two text tabs.
typedef struct {
  char playlist[128], params[1024], context[2048];
  char lyrics[128], related[128];
} WatchPage;

static bool load_page(CURL *curl, const char *video, Watch *out,
                      WatchPage *page) {
  char *body = curl_maprintf(
      "%s\"enablePersistentPlaylistPanel\":true,"
      "\"tunerSettingValue\":\"AUTOMIX_SETTING_NORMAL\",\"videoId\":%s,"
      "\"isAudioOnly\":true,\"responsiveSignals\":{"
      "\"videoInteraction\":[]},\"queueContextParams\":\"\"}",
      client_context, video);
  char *data = innertube(curl, "next", body, out->error);
  if (!data)
    return false;
  parse_watch_shell(out, data, page->playlist, sizeof page->playlist,
                    page->params, sizeof page->params, page->context,
                    sizeof page->context, page->lyrics, sizeof page->lyrics,
                    page->related, sizeof page->related);
  free(data);
  return !*out->error;
}

static void load_radio(CURL *curl, const char *video, Watch *out,
                       const WatchPage *page) {
  char *playlist = json_quote(page->playlist);
  char *params = json_quote(page->params);
  char *context = json_quote(page->context);
  char *body = NULL;
  if (playlist && params && context) {
    body = curl_maprintf(
        "%s\"enablePersistentPlaylistPanel\":true,"
        "\"tunerSettingValue\":\"AUTOMIX_SETTING_NORMAL\",\"playlistId\":%s%s%"
        "s,"
        "\"isAudioOnly\":true,\"responsiveSignals\":{"
        "\"videoInteraction\":[{\"queueImpress\":{},\"videoId\":%s,"
        "\"queueIndex\":0}]},\"queueContextParams\":%s}",
        client_context, playlist, *page->params ? ",\"params\":" : "",
        *page->params ? params : "", video, context);
  }
  free(playlist);
  free(params);
  free(context);
  char *data = innertube(curl, "next", body, out->error);
  if (data) {
    parse_watch_queue(&out->queue, data, false);
    free(data);
  }
}

static char *browse(CURL *curl, const char *id, char error[160]) {
  char *quoted = json_quote(id);
  char *body = quoted
                   ? curl_maprintf("%s\"browseId\":%s}", client_context, quoted)
                   : NULL;
  free(quoted);
  return innertube(curl, "browse", body, error);
}

void watch_free(Watch *w) {
  free(w->lyrics);
  *w = (Watch){0};
}

enum { QUEUE_JOB, LYRICS_JOB, RECOMMEND_JOB, PREVIEW_JOB };
static void load_parts(const char *id, Watch *out, bool radio, bool lyrics,
                       bool related) {
  watch_free(out);
  snprintf(out->id, sizeof out->id, "%s", id);
  char *video = json_quote(id);
  CURL *curl = curl_easy_init();
  struct curl_slist *headers =
      curl_slist_append(NULL, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Origin: " MUSIC);
  headers = curl_slist_append(headers, "X-YouTube-Client-Name: 67");
  headers =
      curl_slist_append(headers, "X-YouTube-Client-Version: " CLIENT_VERSION);
  if (!video || !curl || !headers) {
    strcpy(out->error, "Cannot initialize request");
    goto done;
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_text);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_REFERER, MUSIC "/");

  WatchPage page;
  if (!load_page(curl, video, out, &page))
    goto done;
  if (radio && *page.playlist)
    load_radio(curl, video, out, &page);

  // A failed optional tab must not discard a usable radio queue.
  char ignored[160];
  char *error = radio ? ignored : out->error;
  if (lyrics && *page.lyrics) {
    char *data = browse(curl, page.lyrics, error);
    if (data) {
      parse_lyrics(out, data);
      free(data);
    }
  }
  if (related && *page.related) {
    char *data = browse(curl, page.related, error);
    if (data) {
      parse_related(&out->recommended, data);
      free(data);
    }
  }
done:
  free(video);
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
}

void watch_load(const char *id, Watch *out, bool full) {
  load_parts(id, out, full, true, full);
}

static struct {
  pid_t pid;
  FILE *file;
} jobs[PREVIEW_JOB + PREVIEW_COUNT];

static void cancel_job(int which) {
  if (jobs[which].pid > 0) {
    kill(jobs[which].pid, SIGKILL);
    while (waitpid(jobs[which].pid, NULL, 0) < 0 && errno == EINTR) {
    }
    fclose(jobs[which].file);
  }
  jobs[which].pid = 0;
  jobs[which].file = NULL;
}
void watch_queue_cancel(void) { cancel_job(QUEUE_JOB); }
void recommend_cancel(void) { cancel_job(RECOMMEND_JOB); }
void watch_cancel(void) {
  cancel_job(QUEUE_JOB);
  cancel_job(RECOMMEND_JOB);
  cancel_job(LYRICS_JOB);
}
bool watch_pending(void) { return jobs[QUEUE_JOB].pid > 0; }
static bool write_all(int fd, const void *data, size_t size) {
  const char *p = data;
  while (size) {
    ssize_t n = write(fd, p, size);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    p += n;
    size -= (size_t)n;
  }
  return true;
}
static bool read_all(int fd, void *data, size_t size) {
  char *p = data;
  while (size) {
    ssize_t n = read(fd, p, size);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    p += n;
    size -= (size_t)n;
  }
  return true;
}

// Results go through a temporary file: a Watch is larger than a pipe buffer.
static bool start_job(int which, const char *id) {
  cancel_job(which);
  FILE *file = tmpfile();
  if (!file)
    return false;
  pid_t pid = fork();
  if (pid < 0) {
    fclose(file);
    return false;
  }
  if (!pid) {
    signal(SIGTERM, SIG_DFL);
    Watch w = {0};
    load_parts(id, &w, which == QUEUE_JOB || which == PREVIEW_JOB + RADIO,
               which == LYRICS_JOB || which == PREVIEW_JOB + ORIGINAL_TEXT ||
                   which == PREVIEW_JOB + ROMAN_TEXT,
               which == QUEUE_JOB || which == RECOMMEND_JOB ||
                   which == PREVIEW_JOB + RELATED);
    // Run in this lookup's child, leaving the Lyrics tab's worker alone.
    if (which == PREVIEW_JOB + ROMAN_TEXT && !*w.error && w.lyrics &&
        roman_has_cjk(w.lyrics, strlen(w.lyrics))) {
      char *text = romanize_with(w.lyrics, w.error, NULL);
      if (text) {
        free(w.lyrics);
        w.lyrics = text;
      } else if (!*w.error)
        strcpy(w.error, "Romanization failed");
    }
    size_t n = w.lyrics ? strlen(w.lyrics) : 0;
    int fd = fileno(file);
    bool ok = write_all(fd, &w, offsetof(Watch, lyrics)) &&
              write_all(fd, &n, sizeof n) && write_all(fd, w.lyrics, n) &&
              write_all(fd, w.source, sizeof w.source) &&
              write_all(fd, w.error, sizeof w.error);
    _exit(ok ? 0 : 1);
  }
  jobs[which].pid = pid;
  jobs[which].file = file;
  return true;
}
bool watch_start(const char *id) { return start_job(QUEUE_JOB, id); }
bool recommend_start(const char *id) {
  return valid_id(id) && start_job(RECOMMEND_JOB, id);
}
bool lyrics_start(const char *id) { return start_job(LYRICS_JOB, id); }
bool lyrics_pending(void) { return jobs[LYRICS_JOB].pid > 0; }
void lyrics_cancel(void) { cancel_job(LYRICS_JOB); }

static bool poll_job(int which, Watch *out) {
  if (!jobs[which].pid)
    return false;
  int status;
  pid_t done = waitpid(jobs[which].pid, &status, WNOHANG);
  if (done == 0 || (done < 0 && errno == EINTR))
    return false;
  watch_free(out);
  size_t n = 0;
  int fd = fileno(jobs[which].file);
  size_t limit =
      which == PREVIEW_JOB + ROMAN_TEXT ? 4 * LYRICS_LIMIT : LYRICS_LIMIT;
  bool ok = done == jobs[which].pid && WIFEXITED(status) &&
            !WEXITSTATUS(status) && lseek(fd, 0, SEEK_SET) == 0 &&
            read_all(fd, out, offsetof(Watch, lyrics)) &&
            read_all(fd, &n, sizeof n) && n < limit;
  out->lyrics = NULL;
  if (ok && n) {
    out->lyrics = calloc(n + 1, 1);
    ok = out->lyrics && read_all(fd, out->lyrics, n);
  }
  if (ok)
    ok = read_all(fd, out->source, sizeof out->source) &&
         read_all(fd, out->error, sizeof out->error);
  fclose(jobs[which].file);
  jobs[which].pid = 0;
  jobs[which].file = NULL;
  if (!ok) {
    watch_free(out);
    strcpy(out->error, "Cannot load the watch queue");
  }
  out->source[sizeof out->source - 1] = 0;
  return true;
}
bool watch_poll(Watch *out) { return poll_job(QUEUE_JOB, out); }
bool recommend_poll(Watch *out) { return poll_job(RECOMMEND_JOB, out); }
bool lyrics_poll(Watch *out) { return poll_job(LYRICS_JOB, out); }

bool preview_start(enum Preview kind, const char *id) {
  return start_job(PREVIEW_JOB + kind, id);
}
bool preview_poll(enum Preview kind, Watch *out) {
  return poll_job(PREVIEW_JOB + kind, out);
}
void preview_cancel(void) {
  for (int i = 0; i < PREVIEW_COUNT; i++)
    cancel_job(PREVIEW_JOB + i);
}
