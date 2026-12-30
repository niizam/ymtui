#define _POSIX_C_SOURCE 200809L
#include "playback.h"
#include "http_buffer.h"
#include "json.h"
#include "state.h"
#include <curl/curl.h>
#include <curl/mprintf.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/xattr.h>
#define ID_ATTR "user.ymtui.video_id"
#endif
#include <unistd.h>

Player player = {.volume = 80};
static Track selected;
static bool playing;
const Track *playback_current(void) { return playing ? &selected : NULL; }

static const char *library_dir(void) {
  static char dir[PATH_MAX];
  const char *base = getenv("YMTUI_LIBRARY");
  if (!base || !*base) {
    const char *home = getenv("HOME");
    if (!home || snprintf(dir, sizeof dir, "%s/Music", home) >= (int)sizeof dir)
      return NULL;
    base = dir;
  }
  return base;
}
// The engine keeps the YouTube ID in brackets, even for translated titles.
static bool scan(Results *list, const char *id, char *path) {
  const char *base = library_dir();
  if (!base || (!list && !id))
    return false;
  DIR *d = opendir(base);
  if (!d)
    return false;
  int directory = dirfd(d);
  if (directory < 0) {
    closedir(d);
    return false;
  }
  bool found = false;
  struct dirent *entry;
  while ((entry = readdir(d))) {
    const char *name = entry->d_name, *ext = strrchr(name, '.');
    if (!ext || strcmp(ext, ".webm") || name == ext)
      continue;
    struct stat st;
    if (fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(st.st_mode) || !st.st_size)
      continue;
    Track t = {0};
    bool tagged = ext - name >= 14 && ext[-13] == '[' && ext[-1] == ']';
    bool attached = false;
#ifdef __linux__
    char full[PATH_MAX];
    if (snprintf(full, sizeof full, "%s/%s", base, name) < (int)sizeof full &&
        lgetxattr(full, ID_ATTR, t.id, 11) == 11) {
      attached = true;
      tagged = tagged && !memcmp(t.id, ext - 12, 11);
    }
#endif
    if (!attached) {
      if (!tagged)
        continue;
      memcpy(t.id, ext - 12, 11);
    }
    if (!valid_id(t.id) || (id && strcmp(id, t.id)))
      continue;
    if (id) {
      found = snprintf(path, PATH_MAX, "%s/%s", base, name) < PATH_MAX;
      break;
    }
    size_t len = (size_t)(ext - name) - (tagged ? 13 : 0);
    while (len && name[len - 1] == ' ')
      len--;
    snprintf(t.title, sizeof t.title, "%.*s", (int)len, name);
    char *split = strstr(t.title, " - ");
    if (split) {
      *split = 0;
      strcpy(t.artists, t.title);
      memmove(t.title, split + 3, strlen(split + 3) + 1);
    }
    strcpy(t.duration, "--:--");
    list->tracks[list->count++] = t;
    if (list->count == LIMIT)
      break;
  }
  closedir(d);
  return found;
}
void playback_library(Results *list) {
  *list = (Results){0};
  scan(list, NULL, NULL);
}

typedef struct {
  char *url;
  long long length;
  Track details;
} AudioStream;

static void parse_stream(const char *data, AudioStream *stream,
                         char error[192]) {
  JsonDoc doc = json_parse(data);
  Json *root = doc.root;
  Track *details = &stream->details;
  Json *status = get(root, "playabilityStatus");
  const char *state = str(status, "status");
  if (strcmp(state, "OK")) {
    const char *why = str(status, "reason");
    snprintf(error, 192, "%.40s - %.140s",
             *state ? state : "Invalid player response",
             *why ? why : "No reason supplied");
    for (char *p = error; *p; p++)
      if ((unsigned char)*p < 32)
        *p = ' ';
    goto done;
  }
  strcpy(error, "No direct Opus/WebM audio available");
  Json *video = get(root, "videoDetails");
  Json *thumbs = get(get(video, "thumbnail"), "thumbnails");
  snprintf(details->title, sizeof details->title, "%s", str(video, "title"));
  snprintf(details->artists, sizeof details->artists, "%s",
           str(video, "author"));
  if (length(thumbs)) {
    const char *art = str(at(thumbs, length(thumbs) - 1), "url");
    if (!strncmp(art, "https://", 8) && strlen(art) < sizeof details->thumbnail)
      strcpy(details->thumbnail, art);
  }
  Json *formats = get(get(root, "streamingData"), "adaptiveFormats");
  long long best = -1;
  for (size_t i = 0; i < length(formats); i++) {
    Json *format = at(formats, i);
    const char *mime = str(format, "mimeType");
    const char *url = str(format, "url");
    long long rate = json_integer(format, "bitrate");
    if (strstr(mime, "audio/webm") && strstr(mime, "opus") &&
        !strncmp(url, "https://", 8) && rate > best) {
      free(stream->url);
      stream->url = strdup(url);
      stream->length = json_integer(format, "contentLength");
      if (stream->length < 0)
        stream->length = 0;
      best = rate;
    }
  }
done:
  json_free(&doc);
}
// Keep the watch page and player request in one fresh, in-memory session.
static char *watch_visitor(CURL *curl, const char *id) {
  char page[96];
  HttpBuffer html = {.limit = 8 * 1024 * 1024};
  snprintf(page, sizeof page, "https://www.youtube.com/watch?v=%s", id);
  curl_easy_setopt(curl, CURLOPT_URL, page);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &html);
  CURLcode code = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  const char marker[] = "\"VISITOR_DATA\":\"";
  char *visitor = NULL;
  if (code == CURLE_OK && status < 400 && html.data) {
    char *p = strstr(html.data, marker);
    if (p) {
      p += sizeof marker - 1;
      size_t n = strcspn(p, "\"\r\n");
      if (n && n < 2048 && p[n] == '"')
        visitor = strndup(p, n);
    }
  }
  free(html.data);
  return visitor;
}

#define WEB_AGENT                                                              \
  "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "              \
  "(KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36"

typedef enum { FETCH_OK, FETCH_FAILED, FETCH_FORBIDDEN } FetchResult;

static FetchResult request_stream(const char *id, AudioStream *stream,
                                  char error[192]) {
  CURL *curl = curl_easy_init();
  if (!curl)
    return FETCH_FAILED;
  struct curl_slist *headers =
      curl_slist_append(NULL, "Accept-Language: en-US,en;q=0.9");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST,
                   ".youtube.com\tTRUE\t/\tFALSE\t0\tSOCS\tCAI");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST,
                   ".youtube.com\tTRUE\t/\tFALSE\t0\tPREF\thl=en&tz=UTC");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_text);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  char *visitor = watch_visitor(curl, id);
  static const char format[] =
      "{\"context\":{\"client\":{\"clientName\":\"VISIONOS\",\"clientVersion\":"
      "\"1.02\","
      "\"hl\":\"en\",\"gl\":\"US\",\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0,"
      "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\","
      "\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"%s%s}},"
      "\"contentCheckOk\":true,\"racyCheckOk\":true,\"videoId\":%s}";
  const char *key = visitor ? ",\"visitorData\":" : "";
  char *token = json_quote(visitor ? visitor : "");
  char *video_id = json_quote(id);
  char *body = NULL;
  if (token && video_id)
    body = curl_maprintf(format, key, visitor ? token : "", video_id);
  free(token);
  free(video_id);
  if (!body) {
    free(visitor);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    return FETCH_FAILED;
  }
  if (visitor) {
    char header[2100];
    snprintf(header, sizeof header, "X-Goog-Visitor-Id: %s", visitor);
    headers = curl_slist_append(headers, header);
    free(visitor);
  }
  headers = curl_slist_append(headers, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Origin: https://www.youtube.com");
  headers = curl_slist_append(headers, "X-YouTube-Client-Name: 101");
  headers = curl_slist_append(headers, "X-YouTube-Client-Version: 1.02");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_REFERER, "https://www.youtube.com/");
  curl_easy_setopt(
      curl, CURLOPT_USERAGENT,
      "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 "
      "(KHTML, like Gecko) Version/26.0 Safari/605.1.15");
  curl_easy_setopt(
      curl, CURLOPT_URL,
      "https://www.youtube.com/youtubei/v1/player?"
      "key=AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8&prettyPrint=false");
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
  long status = 0;
  for (int attempt = 0; attempt < 3; attempt++) {
    HttpBuffer response = {.limit = 8 * 1024 * 1024};
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    CURLcode code = curl_easy_perform(curl);
    status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (code == CURLE_OK && status == 200)
      parse_stream(response.data ? response.data : "", stream, error);
    else if (code != CURLE_OK)
      snprintf(error, 192, "Player request failed - %s",
               curl_easy_strerror(code));
    else
      snprintf(error, 192, "Player returned HTTP %ld", status);
    free(response.data);
    if (status == 403 || (code == CURLE_OK && status != 429 && status < 500))
      break;
    if (attempt < 2)
      sleep(1u << attempt);
  }
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  curl_free(body);
  if (status == 403)
    return FETCH_FORBIDDEN;
  return stream->url ? FETCH_OK : FETCH_FAILED;
}

typedef struct {
  int fd, last;
  long long base, expected;
} Progress;
static int progress(void *opaque, curl_off_t total, curl_off_t now,
                    curl_off_t a, curl_off_t b) {
  (void)a;
  (void)b;
  Progress *p = opaque;
  long long length = p->expected ? p->expected : total;
  if (length > 0 && now <= length - p->base) {
    int value = (int)(100.0 * (now + p->base) / length);
    if (value != p->last) {
      dprintf(p->fd, "Downloading %d%%\n", value);
      p->last = value;
    }
  }
  return 0;
}

static bool restart_file(FILE *out, int fd) {
  if (fflush(out) || ftruncate(fileno(out), 0) || fseeko(out, 0, SEEK_SET)) {
    dprintf(fd, "ERROR Cannot restart download - %s\n", strerror(errno));
    return false;
  }
  return true;
}

// Keep one connection across 4 MiB requests. Never append a direct response
// to a partially successful series of ranges.
static FetchResult transfer(const AudioStream *stream, int fd, FILE *out,
                            bool ranged) {
  const char *url = stream->url;
  long long expected = stream->length;
  CURL *curl = curl_easy_init();
  size_t capacity = strlen(url) + 80;
  char *range = malloc(capacity);
  struct curl_slist *headers =
      curl_slist_append(NULL, "Origin: https://www.youtube.com");
  FetchResult result = FETCH_FAILED;
  if (!curl || !range || !headers)
    goto done;
  Progress p = {.fd = fd, .last = -1, .expected = expected};
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_REFERER, "https://www.youtube.com/");
  curl_easy_setopt(curl, CURLOPT_USERAGENT, WEB_AGENT);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &p);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  for (;;) {
    long long length = expected - p.base;
    if (length > 4194304)
      length = 4194304;
    if (ranged)
      snprintf(range, capacity, "%s%crange=%lld-%lld", url,
               strchr(url, '?') ? '&' : '?', p.base, p.base + length - 1);
    curl_easy_setopt(curl, CURLOPT_URL, ranged ? range : url);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (status == 403) {
      result = FETCH_FORBIDDEN;
      break;
    }
    if (code != CURLE_OK || (status != 200 && status != 206)) {
      dprintf(fd, "ERROR Download HTTP %ld - %s\n", status,
              curl_easy_strerror(code));
      break;
    }
    long long written = ftello(out);
    if (written <= p.base || (expected && written > expected)) {
      dprintf(fd, "ERROR Invalid response size\n");
      break;
    }
    if (!ranged || written == expected) {
      if ((!expected || written == expected) && !fflush(out))
        result = FETCH_OK;
      else
        dprintf(fd, "ERROR Incomplete download\n");
      break;
    }
    if (written - p.base > length)
      break;
    p.base = written;
  }
done:
  if (curl)
    curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  free(range);
  return result;
}

static bool fetch(const Track *track, int fd, FILE *out) {
  enum { RETRIES = 3 };
  AudioStream stream = {0};
  bool ranges = true;
  for (int attempt = 0; attempt <= RETRIES; attempt++) {
    if (attempt) {
      if (!restart_file(out, fd)) {
        free(stream.url);
        return false;
      }
      dprintf(fd, "HTTP 403 - %s (retry %d/%d)\n",
              stream.url ? "full stream" : "refreshing stream", attempt,
              RETRIES);
      sleep(1u << (attempt - 1));
    }
    if (!stream.url) {
      stream = (AudioStream){0};
      char error[192] = "Cannot initialize player";
      FetchResult result = request_stream(track->id, &stream, error);
      if (result == FETCH_FAILED) {
        dprintf(fd, "ERROR %s\n", error);
        return false;
      }
      if (result == FETCH_FORBIDDEN)
        continue;
    }
    // A rejected range spends one retry on the unmodified URL. All
    // subsequent 403s request a fresh URL within the same retry budget.
    bool ranged = ranges && stream.length > 0;
    FetchResult result = transfer(&stream, fd, out, ranged);
    if (result == FETCH_FORBIDDEN && ranged) {
      ranges = false;
      continue;
    }
    free(stream.url);
    stream.url = NULL;
    if (result == FETCH_FORBIDDEN)
      continue;
    if (result == FETCH_OK &&
        (!*track->thumbnail || !strcmp(track->id, track->title)))
      send(fd, &stream.details, sizeof stream.details, MSG_NOSIGNAL);
    return result == FETCH_OK;
  }
  free(stream.url);
  dprintf(fd, "ERROR HTTP 403 - access denied after %d retries\n", RETRIES);
  return false;
}

typedef struct {
  pid_t pid;
  int fd;
  bool failed;
} Job;
static Job audio, download;
static char partial[PATH_MAX];
static char temporary[PATH_MAX], destination[PATH_MAX];

bool download_defaults(const Track *t, char *folder, size_t dirsize, char *name,
                       size_t namesize) {
  const char *dir = library_dir();
  if (!dir)
    return false;
  char stem[184];
  snprintf(stem, sizeof stem, "%s%s%s", t->artists, *t->artists ? " - " : "",
           t->title);
  for (char *p = stem; *p; p++)
    if (*p == '/' || (unsigned char)*p < 32)
      *p = '_';
  size_t n = strlen(stem);
  if (n >= 180) {
    n = 180;
    while (n && (stem[n] & 0xc0) == 0x80)
      n--;
    stem[n] = 0;
  }
  return snprintf(folder, dirsize, "%s", dir) < (int)dirsize &&
         snprintf(name, namesize, "%s [%s].webm", stem, t->id) < (int)namesize;
}

static int open_cache(const char *path) {
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0)
    return -1;
  struct stat st;
  if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size)
    return fd;
  close(fd);
  return -1;
}

static bool copy_audio(int source, FILE *out) {
  char buffer[65536];
  ssize_t n;
  while ((n = read(source, buffer, sizeof buffer)) > 0)
    if (fwrite(buffer, 1, (size_t)n, out) != (size_t)n)
      return false;
  return n == 0 && !fflush(out);
}

// Only runs in the child. The process owns the input files until it exits.
static bool run_worker(const Track *track, int fd, FILE *output, bool save,
                       bool local_only) {
  char cached[PATH_MAX], path[PATH_MAX];
  bool persistent = !local_only && cache_path(cached, track->id);
  int source = persistent ? open_cache(cached) : -1;
  if (source < 0 && scan(NULL, track->id, path))
    source = open(path, O_RDONLY | O_NOFOLLOW);
  if (local_only && source < 0) {
    dprintf(fd, "ERROR Local song unavailable\n");
    return false;
  }
  if (!save && source >= 0)
    return audio_run(source, fd, player.volume, false);

  if (!output)
    output = tmpfile();
  if (!output) {
    dprintf(fd, "ERROR Cannot create playback file\n");
    return false;
  }
  if (source >= 0) {
    if (!copy_audio(source, output))
      return false;
  } else if (!fetch(track, fd, output))
    return false;

  int input = fileno(output);
  if (!save && *partial && persistent) {
    if (!audio_run(input, fd, player.volume, true))
      return false;
    if (rename(partial, cached))
      dprintf(fd, "Could not retain audio cache\n");
  }
  return audio_run(input, fd, player.volume, save);
}

static bool launch(Job *job, const Track *t, FILE *file, bool local_only) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair))
    return false;
  pid_t pid = fork();
  if (pid < 0) {
    close(pair[0]);
    close(pair[1]);
    return false;
  }
  if (!pid) {
    close(pair[0]);
    if (audio.pid)
      close(audio.fd);
    if (download.pid)
      close(download.fd);
    signal(SIGTERM, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    bool ok = run_worker(t, pair[1], file, job == &download, local_only);
    _exit(ok ? 0 : 1);
  }
  close(pair[1]);
  *job = (Job){pid, pair[0], false};
  return true;
}
static void cancel(Job *job) {
  if (job->pid > 0) {
    kill(job->pid, SIGKILL);
    while (waitpid(job->pid, NULL, 0) < 0 && errno == EINTR) {
    }
    close(job->fd);
    *job = (Job){0};
  }
}
void playback_restore(const Track *t, int ms, int total) {
  selected = *t;
  player.ms = ms;
  player.total = total;
  player.paused = true;
  playing = true;
}
bool playback_start(const Track *t, int ms, bool local_only) {
  playback_stop();
  player.ms = ms;
  char path[PATH_MAX];
  FILE *stage = NULL;
  if (!local_only && cache_path(path, t->id) && access(path, R_OK) &&
      snprintf(partial, sizeof partial, "%s.XXXXXX", path) < PATH_MAX) {
    int fd = mkstemp(partial);
    if (fd >= 0 && !(stage = fdopen(fd, "w+b"))) {
      close(fd);
      unlink(partial);
    }
  }
  if (!stage)
    *partial = 0;
  bool started = launch(&audio, t, stage, local_only);
  if (stage)
    fclose(stage);
  if (!started) {
    playback_stop();
    return false;
  }
  selected = *t;
  return true;
}
void playback_stop(void) {
  cancel(&audio);
  if (*partial)
    unlink(partial);
  *partial = 0;
  playing = false;
  player = (Player){.volume = player.volume};
}
bool playback_active(void) { return audio.pid > 0; }
const char *download_path(void) { return destination; }
bool download_active(void) { return download.pid > 0; }
void download_cancel(void) {
  cancel(&download);
  if (*temporary)
    unlink(temporary);
  *temporary = 0;
}
bool download_start(const Track *t, const char *dir, const char *name,
                    char *message, size_t size) {
  if (!t || download_active()) {
    snprintf(message, size, "Download already active");
    return false;
  }
  char path[PATH_MAX];
  if (!*dir || !*name || strchr(name, '/') || !strcmp(name, ".") ||
      !strcmp(name, "..") || !strcmp(name, ".webm")) {
    snprintf(message, size, "Enter a folder and a valid filename");
    return false;
  }
  char folder[PATH_MAX];
  const char *home = getenv("HOME");
  bool expand = dir[0] == '~' && (dir[1] == '/' || !dir[1]);
  if (expand && (!home || !*home)) {
    snprintf(message, size, "HOME is unavailable");
    return false;
  }
  const char *dot = strrchr(name, '.');
  const char *suffix = dot && !strcmp(dot, ".webm") ? "" : ".webm";
  if (strlen(name) + strlen(suffix) > NAME_MAX ||
      snprintf(folder, sizeof folder, "%s%s", expand ? home : "",
               dir + expand) >= (int)sizeof folder ||
      snprintf(destination, sizeof destination, "%s/%s%s", folder, name,
               suffix) >= (int)sizeof destination ||
      snprintf(path, sizeof path, "%s/.ymtui-XXXXXX", folder) >=
          (int)sizeof path) {
    snprintf(message, size, "Path or filename too long");
    return false;
  }
  struct stat st;
  if (!lstat(destination, &st)) {
    snprintf(message, size, "File exists - choose another name");
    return false;
  }
  if (errno != ENOENT)
    goto fail;
  for (char *p = folder + 1;; p++) {
    if (*p && *p != '/')
      continue;
    char c = *p;
    *p = 0;
    if (mkdir(folder, 0700) && errno != EEXIST)
      goto fail;
    *p = c;
    if (!c)
      break;
  }
  int file = mkstemp(path);
  if (file < 0)
    goto fail;
  strcpy(temporary, path);
#ifdef __linux__
  // Retain the library association when a custom name omits the ID.
  (void)fsetxattr(file, ID_ATTR, t->id, 11, 0);
#endif
  FILE *out = fdopen(file, "w+b");
  if (!out) {
    close(file);
    goto fail;
  }
  bool ok = launch(&download, t, out, false);
  fclose(out);
  if (!ok)
    goto fail;
  snprintf(message, size, "Saving WebM...");
  return true;
fail:
  download_cancel();
  snprintf(message, size, "Cannot create download - %s", strerror(errno));
  return false;
}

static bool control(char key, int value) {
  if (!audio.pid)
    return false;
  char buf[48];
  int len = snprintf(buf, sizeof buf, "%c%d", key, value);
  return send(audio.fd, buf, len, MSG_DONTWAIT | MSG_NOSIGNAL) == len;
}
void playback_pause(bool value) {
  if (playing && control('P', value))
    player.paused = value;
}
void playback_seek(int ms) {
  if (ms < 0)
    ms = 0;
  if (ms > player.total)
    ms = player.total;
  if (playing && (!audio.pid || control('S', ms)))
    player.ms = ms;
}
void playback_volume(int volume) {
  volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
  if (!audio.pid || control('V', volume))
    player.volume = volume;
}
// A worker sends either one Track or a short status line per packet.
static void update_metadata(const char *packet) {
  Track info;
  memcpy(&info, packet, sizeof info);
  if (!*selected.thumbnail)
    strcpy(selected.thumbnail, info.thumbnail);
  if (!strcmp(selected.id, selected.title) && *info.title) {
    strcpy(selected.title, info.title);
    strcpy(selected.artists, info.artists);
  }
}

static bool poll_job(Job *job, char *message, size_t size, bool *finished,
                     enum SaveStatus *saved) {
  if (!job->pid)
    return false;
  bool save = job == &download;
  bool changed = false;
  char buf[sizeof(Track) + 1];
  ssize_t n;
  while ((n = recv(job->fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
    if (n == (ssize_t)sizeof(Track)) {
      if (!save)
        update_metadata(buf);
      continue;
    }
    buf[n] = 0;
    buf[strcspn(buf, "\r\n")] = 0;
    changed = true;
    int pos, total, paused;
    if (!save && sscanf(buf, "TIME %d %d %d", &pos, &total, &paused) == 3) {
      if (!playing)
        *message = 0;
      playing = true;
      player.ms = pos;
      player.total = total;
      player.paused = paused != 0;
    } else if (!strncmp(buf, "ERROR ", 6)) {
      job->failed = true;
      snprintf(message, size, "%s", buf + 6);
    } else
      snprintf(message, size, "%s%s", save ? "Save  " : "", buf);
  }
  if (n < 0 && errno != ECONNRESET)
    return changed;
  int status;
  if (waitpid(job->pid, &status, WNOHANG) != job->pid)
    return changed;

  bool reported = job->failed;
  bool ok = !reported && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  close(job->fd);
  *job = (Job){0};
  if (save) {
    if (ok && link(temporary, destination)) {
      snprintf(message, size, "Cannot save file - %s", strerror(errno));
      reported = true;
      ok = false;
    }
    *saved = ok ? SAVE_OK : SAVE_FAILED;
    download_cancel();
    if (!reported)
      snprintf(message, size, "%s", ok ? "Download saved" : "Download failed");
  } else {
    *finished = ok;
    playback_stop();
    if (!reported)
      snprintf(message, size, "%s",
               ok ? "Playback finished" : "Playback failed");
  }
  return true;
}

bool playback_poll(char *message, size_t size, bool *finished,
                   enum SaveStatus *saved) {
  *finished = false;
  *saved = SAVE_NONE;
  bool audio_changed = poll_job(&audio, message, size, finished, saved);
  bool download_changed = poll_job(&download, message, size, finished, saved);
  return audio_changed || download_changed;
}
