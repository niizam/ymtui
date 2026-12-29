#define _POSIX_C_SOURCE 200809L
#include "watch.h"
#include "json.h"
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <signal.h>
#include <stdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define MUSIC "https://music.youtube.com"
#define CLIENT_VERSION "1.20261213.16.00"
typedef struct {
  char *data;
  size_t size;
} Buffer;

static bool valid_id(const char *id) {
  return strlen(id) == 11 && strspn(id, "0123456789abcdefghijklmnopqrstuvwxyzAB"
                                        "CDEFGHIJKLMNOPQRSTUVWXYZ_-") == 11;
}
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
static bool contains(const WatchList *list, const char *id) {
  for (size_t i = 0; i < list->count; i++)
    if (!strcmp(list->tracks[i].id, id))
      return true;
  return false;
}
static Track *add(WatchList *list, const char *id) {
  if (!valid_id(id) || list->count >= WATCH_QUEUE_LIMIT || contains(list, id))
    return NULL;
  Track *t = &list->tracks[list->count++];
  *t = (Track){0};
  strcpy(t->id, id);
  return t;
}
static void finish(Track *t) {
  if (!*t->artists)
    strcpy(t->artists, "Unknown artist");
  if (!*t->duration)
    strcpy(t->duration, "--:--");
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
  Json *panel = continuation
                    ? get(get(root, "continuationContents"),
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
    finish(t);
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
    size_t size = 1;
    Json *runs = get(get(shelf, "description"), "runs");
    for (size_t j = 0; j < length(runs); j++)
      size += strlen(str(at(runs, j), "text"));
    if (size > LYRICS_LIMIT)
      size = LYRICS_LIMIT;
    w->lyrics = calloc(size, 1);
    if (!w->lyrics)
      break;
    if (runs)
      for (size_t j = 0; j < length(runs); j++)
        append(w->lyrics, size, str(at(runs, j), "text"));
    else
      append(w->lyrics, size, str(get(shelf, "description"), "simpleText"));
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
    if (!length(items) ||
        !get(at(items, 0), "musicResponsiveListItemRenderer"))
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
      finish(t);
    }
    break;
  }
  json_free(&doc);
}

static size_t receive(char *data, size_t size, size_t count, void *opaque) {
  Buffer *b = opaque;
  size_t n = size * count;
  if (n > 16 * 1024 * 1024 - b->size)
    return 0;
  char *p = realloc(b->data, b->size + n + 1);
  if (!p)
    return 0;
  b->data = p;
  memcpy(p + b->size, data, n);
  b->size += n;
  p[b->size] = 0;
  return n;
}

// POST an InnerTube request as the YouTube Music web client (WEB_REMIX).
static char *innertube(CURL *curl, const char *endpoint, const char *payload,
                       char error[160]) {
  static const char context[] =
      "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
      "\"clientVersion\":\"" CLIENT_VERSION "\",\"hl\":\"en\"}},";
  char *body = malloc(sizeof context + strlen(payload) + 1);
  if (!body) {
    strcpy(error, "Out of memory");
    return NULL;
  }
  sprintf(body, "%s%s", context, payload);
  char url[128];
  snprintf(url, sizeof url, MUSIC "/youtubei/v1/%s?prettyPrint=false", endpoint);
  Buffer response = {0};
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
  CURLcode code = curl_easy_perform(curl);
  free(body);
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

static char *quoted_pair(const char *key, const char *value) {
  char *quoted = json_quote(value);
  char *pair = quoted ? malloc(strlen(quoted) + strlen(key) + 5) : NULL;
  if (pair)
    sprintf(pair, ",\"%s\":%s", key, quoted);
  free(quoted);
  return pair;
}

void watch_free(Watch *w) {
  free(w->lyrics);
  *w = (Watch){0};
}

void watch_load(const char *id, Watch *out, bool full) {
  watch_free(out);
  snprintf(out->id, sizeof out->id, "%s", id);
  CURL *curl = curl_easy_init();
  struct curl_slist *headers =
      curl_slist_append(NULL, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Origin: " MUSIC);
  headers = curl_slist_append(headers, "X-YouTube-Client-Name: 67");
  headers =
      curl_slist_append(headers, "X-YouTube-Client-Version: " CLIENT_VERSION);
  if (!curl || !headers) {
    strcpy(out->error, "Cannot initialize request");
    goto done;
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_REFERER, MUSIC "/");

  char playlist[128], params[1024], context[2048], lyrics_id[128];
  char related_id[128];
  char *video = quoted_pair("videoId", id);
  char *payload =
      video ? malloc(strlen(video) + 256) : NULL;
  if (!payload) {
    free(video);
    strcpy(out->error, "Out of memory");
    goto done;
  }
  sprintf(payload,
          "\"enablePersistentPlaylistPanel\":true,"
          "\"tunerSettingValue\":\"AUTOMIX_SETTING_NORMAL\"%s,"
          "\"isAudioOnly\":true,\"responsiveSignals\":{"
          "\"videoInteraction\":[]},\"queueContextParams\":\"\"}",
          video);
  free(video);
  char *data = innertube(curl, "next", payload, out->error);
  free(payload);
  if (!data)
    goto done;
  parse_watch_shell(out, data, playlist, sizeof playlist, params,
                    sizeof params, context, sizeof context, lyrics_id,
                    sizeof lyrics_id, related_id, sizeof related_id);
  free(data);

  if (full && *playlist && !*out->error) {
    char *list = quoted_pair("playlistId", playlist);
    char *extra = *params ? quoted_pair("params", params) : strdup("");
    char *qc = quoted_pair("queueContextParams", context);
    video = quoted_pair("videoId", id);
    payload = list && extra && qc && video
                  ? malloc(strlen(list) + strlen(extra) + strlen(qc) +
                           strlen(video) + 256)
                  : NULL;
    if (payload)
      sprintf(payload,
              "\"enablePersistentPlaylistPanel\":true,"
              "\"tunerSettingValue\":\"AUTOMIX_SETTING_NORMAL\"%s%s,"
              "\"isAudioOnly\":true,\"responsiveSignals\":{"
              "\"videoInteraction\":[{\"queueImpress\":{},%s,"
              "\"queueIndex\":0}]}%s}",
              list, extra, video + 1, qc);
    free(list);
    free(extra);
    free(qc);
    free(video);
    if (!payload)
      strcpy(out->error, "Out of memory");
    else {
      data = innertube(curl, "next", payload, out->error);
      free(payload);
      if (data) {
        parse_watch_queue(&out->queue, data, false);
        free(data);
      }
    }
  }
  // Lyrics and recommendations are optional; keep the queue on failure.
  char ignored[160];
  if (*lyrics_id) {
    payload = quoted_pair("browseId", lyrics_id);
    if (payload) {
      memmove(payload, payload + 1, strlen(payload));
      size_t n = strlen(payload);
      payload[n] = '}';
      payload[n + 1] = 0;
      data = innertube(curl, "browse", payload, ignored);
      free(payload);
      if (data) {
        parse_lyrics(out, data);
        free(data);
      }
    }
  }
  if (full && *related_id) {
    payload = quoted_pair("browseId", related_id);
    if (payload) {
      memmove(payload, payload + 1, strlen(payload));
      size_t n = strlen(payload);
      payload[n] = '}';
      payload[n + 1] = 0;
      data = innertube(curl, "browse", payload, ignored);
      free(payload);
      if (data) {
        parse_related(&out->recommended, data);
        free(data);
      }
    }
  }
done:
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
}

enum { QUEUE_JOB, LYRICS_JOB };
static struct {
  pid_t pid;
  int fd;
  FILE *file;
} jobs[2] = {{.fd = -1}, {.fd = -1}};

static void cancel_job(int which) {
  if (jobs[which].pid > 0) {
    kill(jobs[which].pid, SIGKILL);
    while (waitpid(jobs[which].pid, NULL, 0) < 0 && errno == EINTR) {
    }
    fclose(jobs[which].file);
  }
  jobs[which].pid = 0;
  jobs[which].fd = -1;
}
void watch_cancel(void) {
  cancel_job(QUEUE_JOB);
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
    watch_load(id, &w, which == QUEUE_JOB);
    size_t n = w.lyrics ? strlen(w.lyrics) : 0;
    int fd = fileno(file);
    bool ok = write_all(fd, &w, offsetof(Watch, lyrics)) &&
              write_all(fd, &n, sizeof n) && write_all(fd, w.lyrics, n) &&
              write_all(fd, w.source, sizeof w.source);
    _exit(ok ? 0 : 1);
  }
  jobs[which].pid = pid;
  jobs[which].file = file;
  jobs[which].fd = fileno(file);
  return true;
}
bool watch_start(const char *id) { return start_job(QUEUE_JOB, id); }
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
  int fd = jobs[which].fd;
  bool ok = done == jobs[which].pid && WIFEXITED(status) &&
            !WEXITSTATUS(status) && lseek(fd, 0, SEEK_SET) == 0 &&
            read_all(fd, out, offsetof(Watch, lyrics)) &&
            read_all(fd, &n, sizeof n) && n < LYRICS_LIMIT;
  out->lyrics = NULL;
  if (ok && n) {
    out->lyrics = calloc(n + 1, 1);
    ok = out->lyrics && read_all(fd, out->lyrics, n);
  }
  if (ok)
    ok = read_all(fd, out->source, sizeof out->source);
  fclose(jobs[which].file);
  jobs[which].pid = 0;
  jobs[which].fd = -1;
  jobs[which].file = NULL;
  if (!ok) {
    watch_free(out);
    strcpy(out->error, "Cannot load the watch queue");
  }
  out->source[sizeof out->source - 1] = 0;
  return true;
}
bool watch_poll(Watch *out) { return poll_job(QUEUE_JOB, out); }
bool lyrics_poll(Watch *out) { return poll_job(LYRICS_JOB, out); }

static bool listed(const Queue *q, const char *id) {
  for (size_t i = 0; i < q->count; i++)
    if (!strcmp(q->tracks[i].id, id))
      return true;
  return false;
}
void queue_append(Queue *q, const WatchList *list, bool recommended,
                  const char *seed, const char played[][12], size_t played_count) {
  size_t at = recommended ? q->count : q->queued;
  for (size_t i = 0; i < list->count && q->count < QUEUE_LIMIT; i++) {
    const Track *t = &list->tracks[i];
    bool seen = false;
    for (size_t j = 0; recommended && j < played_count; j++)
      seen = seen || !strcmp(played[j], t->id);
    if (seen || !strcmp(t->id, seed) || listed(q, t->id))
      continue;
    memmove(q->tracks + at + 1, q->tracks + at,
            (q->count - at) * sizeof *t);
    q->tracks[at++] = *t;
    q->count++;
    if (!recommended)
      q->queued++;
  }
}
QueueStep queue_next(Queue *q, bool pending, bool failed, bool seeded,
                     bool *recommended_phase, const WatchList *recommended,
                     const char played[][12], size_t played_count,
                     Track *next) {
  if (!q->count && pending)
    return QUEUE_WAIT;
  // Once the Up next queue is used up, continue with recommendations.
  if (!q->count && !*recommended_phase && seeded && !failed) {
    *recommended_phase = true;
    queue_append(q, recommended, true, "", played, played_count);
  }
  if (q->count) {
    *next = q->tracks[0];
    return QUEUE_PLAY;
  }
  return QUEUE_STOP;
}
