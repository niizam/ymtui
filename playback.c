#define _POSIX_C_SOURCE 200809L
#include "playback.h"
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
  char *data;
  size_t size;
} Buffer;
static long long expected;
static Track details;
Player player = {.volume = 80};
static Track selected;
static bool playing;
const Track *playback_current(void) { return playing ? &selected : NULL; }

static const char *library_dir(void) {
  static char dir[PATH_MAX];
  const char *base = getenv("YMTUI_LIBRARY");
  if (!base || !*base) {
    const char *home = getenv("HOME");
    if (!home || snprintf(dir, sizeof dir, "%s/Downloads/ytengine/downloads",
                          home) >= (int)sizeof dir)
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
    if (!ext || strcmp(ext, ".webm") || ext - name < 14 || ext[-13] != '[' ||
        ext[-1] != ']')
      continue;
    Track t = {0};
    memcpy(t.id, ext - 12, 11);
    if (strspn(t.id, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTU"
                     "VWXYZ_-") != 11 ||
        (id && strcmp(id, t.id)))
      continue;
    struct stat st;
    if (fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(st.st_mode) || !st.st_size)
      continue;
    if (id) {
      found = snprintf(path, PATH_MAX, "%s/%s", base, name) < PATH_MAX;
      break;
    }
    size_t len = (size_t)(ext - name) - 13;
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

static size_t receive(void *ptr, size_t size, size_t count, void *opaque) {
  Buffer *b = opaque;
  size_t n = size * count;
  if (n > 8 * 1024 * 1024 - b->size)
    return 0;
  char *p = realloc(b->data, b->size + n + 1);
  if (!p)
    return 0;
  b->data = p;
  memcpy(p + b->size, ptr, n);
  b->size += n;
  p[b->size] = 0;
  return n;
}
static const char *json_string(struct json_object *object, const char *key) {
  struct json_object *value = NULL;
  if (!object || !json_object_object_get_ex(object, key, &value) ||
      !json_object_is_type(value, json_type_string))
    return "";
  return json_object_get_string(value);
}
static char *find_url(const char *data, char error[192]) {
  struct json_object *root = json_tokener_parse(data), *streaming = NULL,
                     *formats = NULL;
  char *result = NULL;
  struct json_object *status =
      json_object_object_get(root, "playabilityStatus");
  const char *state = json_string(status, "status");
  if (strcmp(state, "OK")) {
    const char *why = json_string(status, "reason");
    snprintf(error, 192, "%.40s - %.140s",
             *state ? state : "Invalid player response",
             *why ? why : "No reason supplied");
    for (char *p = error; *p; p++)
      if ((unsigned char)*p < 32)
        *p = ' ';
    goto done;
  }
  strcpy(error, "No direct Opus/WebM audio available");
  struct json_object *video = json_object_object_get(root, "videoDetails");
  struct json_object *thumbs = json_object_object_get(
      json_object_object_get(video, "thumbnail"), "thumbnails");
  snprintf(details.title, sizeof details.title, "%s",
           json_string(video, "title"));
  snprintf(details.artists, sizeof details.artists, "%s",
           json_string(video, "author"));
  if (json_object_is_type(thumbs, json_type_array) &&
      json_object_array_length(thumbs)) {
    const char *art = json_string(
        json_object_array_get_idx(thumbs, json_object_array_length(thumbs) - 1),
        "url");
    if (!strncmp(art, "https://", 8) && strlen(art) < sizeof details.thumbnail)
      strcpy(details.thumbnail, art);
  }
  if (!json_object_object_get_ex(root, "streamingData", &streaming) ||
      !json_object_object_get_ex(streaming, "adaptiveFormats", &formats) ||
      !json_object_is_type(formats, json_type_array))
    goto done;
  int best = -1;
  for (size_t i = 0; i < json_object_array_length(formats); i++) {
    struct json_object *format = json_object_array_get_idx(formats, i);
    const char *mime = json_string(format, "mimeType");
    const char *url = json_string(format, "url");
    int rate = json_object_get_int(json_object_object_get(format, "bitrate"));
    if (strstr(mime, "audio/webm") && strstr(mime, "opus") &&
        !strncmp(url, "https://", 8) && rate > best) {
      free(result);
      result = strdup(url);
      expected = json_object_get_int64(
          json_object_object_get(format, "contentLength"));
      if (expected < 0)
        expected = 0;
      best = rate;
    }
  }
done:
  if (root)
    json_object_put(root);
  return result;
}
// Keep the watch page and player request in one fresh, in-memory session.
static char *watch_visitor(CURL *curl, const char *id) {
  char page[96];
  Buffer html = {0};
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

static int player_url(const char *id, char **url, char error[192]) {
  CURL *curl = curl_easy_init();
  if (!curl)
    return -1;
  struct curl_slist *headers =
      curl_slist_append(NULL, "Accept-Language: en-US,en;q=0.9");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST,
                   ".youtube.com\tTRUE\t/\tFALSE\t0\tSOCS\tCAI");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST,
                   ".youtube.com\tTRUE\t/\tFALSE\t0\tPREF\thl=en&tz=UTC");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  char *visitor = watch_visitor(curl, id);
  struct json_object *body = json_tokener_parse(
      "{\"context\":{\"client\":{\"clientName\":\"VISIONOS\",\"clientVersion\":"
      "\"1.02\","
      "\"hl\":\"en\",\"gl\":\"US\",\"timeZone\":\"UTC\",\"utcOffsetMinutes\":0,"
      "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\","
      "\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"}},"
      "\"contentCheckOk\":true,\"racyCheckOk\":true}");
  json_object_object_add(body, "videoId", json_object_new_string(id));
  if (visitor) {
    struct json_object *client = json_object_object_get(
        json_object_object_get(body, "context"), "client");
    json_object_object_add(client, "visitorData",
                           json_object_new_string(visitor));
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
  curl_easy_setopt(
      curl, CURLOPT_POSTFIELDS,
      json_object_to_json_string_ext(body, JSON_C_TO_STRING_PLAIN));
  for (int attempt = 0; attempt < 3; attempt++) {
    Buffer response = {0};
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (code == CURLE_OK && status == 200)
      *url = find_url(response.data ? response.data : "", error);
    else if (code != CURLE_OK)
      snprintf(error, 192, "Player request failed - %s",
               curl_easy_strerror(code));
    else
      snprintf(error, 192, "Player returned HTTP %ld", status);
    free(response.data);
    if (code == CURLE_OK && status != 429 && status < 500)
      break;
    if (attempt < 2)
      sleep(1u << attempt);
  }
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  json_object_put(body);
  return *url ? 0 : -1;
}

typedef struct {
  int fd, last;
  long long base;
} Progress;
static int progress(void *opaque, curl_off_t total, curl_off_t now,
                    curl_off_t a, curl_off_t b) {
  (void)a;
  (void)b;
  Progress *p = opaque;
  long long length = expected ? expected : total;
  if (length > 0 && now <= length - p->base) {
    int value = (int)(100.0 * (now + p->base) / length);
    if (value != p->last) {
      dprintf(p->fd, "Downloading %d%%\n", value);
      p->last = value;
    }
  }
  return 0;
}

// Keep one connection across 4 MiB requests. Never append a direct response
// to a partially successful series of ranges.
static bool transfer(const char *url, int fd, FILE *out) {
  CURL *curl = curl_easy_init();
  size_t capacity = strlen(url) + 80;
  char *range = malloc(capacity);
  struct curl_slist *headers =
      curl_slist_append(NULL, "Origin: https://www.youtube.com");
  bool ok = false;
  if (!curl || !range || !headers)
    goto done;
  Progress p = {fd, -1, 0};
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
  bool ranged = expected > 0;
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
    if (ranged && status == 403) {
      if (fflush(out) || ftruncate(fileno(out), 0) || fseeko(out, 0, SEEK_SET))
        break;
      p.base = 0;
      ranged = false;
      continue;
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
      ok = (!expected || written == expected) && !fflush(out);
      if (!ok)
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
  return ok;
}

static bool fetch(const Track *track, int fd, FILE *out) {
  char *url = NULL, error[192] = "Cannot initialize player";
  if (player_url(track->id, &url, error) < 0) {
    dprintf(fd, "ERROR %s\n", error);
    return false;
  }
  if (!*track->thumbnail || !strcmp(track->id, track->title))
    send(fd, &details, sizeof details, MSG_NOSIGNAL);
  bool ok = transfer(url, fd, out);
  free(url);
  return ok;
}

typedef struct {
  pid_t pid;
  int fd;
  bool failed;
} Job;
static Job audio, download;
static FILE *cache;
static char temporary[PATH_MAX], destination[PATH_MAX];

bool download_path(const Track *t, char *path, size_t size) {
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
  return snprintf(path, size, "%s/%s [%s].webm", dir, stem, t->id) < (int)size;
}

static bool launch(Job *job, const Track *t, FILE *file, bool reuse) {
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
    int fd = pair[1];
    char path[PATH_MAX];
    bool save = job == &download;
    int input = fileno(file);
    if (!save && scan(NULL, t->id, path)) {
      input = open(path, O_RDONLY | O_NOFOLLOW);
      if (input < 0) {
        dprintf(fd, "ERROR Cannot open local file\n");
        _exit(1);
      }
    } else if (reuse) {
      char buffer[65536];
      off_t where = 0;
      ssize_t n;
      while ((n = pread(fileno(cache), buffer, sizeof buffer, where)) > 0) {
        if (fwrite(buffer, 1, (size_t)n, file) != (size_t)n)
          _exit(1);
        where += n;
      }
      if (n < 0 || fflush(file))
        _exit(1);
    } else if (!fetch(t, fd, file))
      _exit(1);
    _exit(audio_run(input, fd, player.volume, save) ? 0 : 1);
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
bool playback_start(const Track *t) {
  playback_stop();
  cache = tmpfile();
  if (!cache || !launch(&audio, t, cache, false)) {
    playback_stop();
    return false;
  }
  selected = *t;
  return true;
}
void playback_stop(void) {
  cancel(&audio);
  if (cache)
    fclose(cache);
  cache = NULL;
  playing = false;
  player = (Player){.volume = player.volume};
}
bool playback_active(void) { return audio.pid > 0; }
bool download_active(void) { return download.pid > 0; }
void download_cancel(void) {
  cancel(&download);
  if (*temporary)
    unlink(temporary);
  *temporary = 0;
}
bool download_start(const Track *t, char *message, size_t size) {
  if (!t || download_active())
    return false;
  char path[PATH_MAX];
  if (scan(NULL, t->id, path)) {
    snprintf(message, size, "Already in library");
    return false;
  }
  const char *dir = library_dir();
  if (!dir || !download_path(t, destination, sizeof destination))
    goto fail;
  char folder[PATH_MAX];
  if (snprintf(folder, sizeof folder, "%s", dir) >= (int)sizeof folder)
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
  if (snprintf(path, sizeof path, "%s/.ymtui-XXXXXX", dir) >= (int)sizeof path)
    goto fail;
  int file = mkstemp(path);
  if (file < 0)
    goto fail;
  strcpy(temporary, path);
  FILE *out = fdopen(file, "w+b");
  if (!out) {
    close(file);
    goto fail;
  }
  bool ok = launch(&download, t, out, playing && !strcmp(t->id, selected.id));
  fclose(out);
  if (!ok)
    goto fail;
  snprintf(message, size, "Saving WebM...");
  return true;
fail:
  download_cancel();
  snprintf(message, size, "Cannot create download in library");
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
  if (playing && control('S', ms))
    player.ms = ms;
}
void playback_volume(int volume) {
  volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
  if (!audio.pid || control('V', volume))
    player.volume = volume;
}
static bool poll_job(Job *job, char *message, size_t size, bool *finished) {
  if (!job->pid)
    return false;
  bool save = job == &download, changed = false;
  char buf[sizeof(Track) + 1];
  ssize_t n;
  while ((n = recv(job->fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
    if (n == (ssize_t)sizeof(Track)) {
      if (!save) {
        Track info;
        memcpy(&info, buf, sizeof info);
        if (!*selected.thumbnail)
          strcpy(selected.thumbnail, info.thumbnail);
        if (!strcmp(selected.id, selected.title) && *info.title) {
          strcpy(selected.title, info.title);
          strcpy(selected.artists, info.artists);
        }
      }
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
  int status;
  if (n <= 0 && (n == 0 || errno == ECONNRESET) &&
      waitpid(job->pid, &status, WNOHANG) == job->pid) {
    bool ok = WIFEXITED(status) && !WEXITSTATUS(status);
    bool reported = job->failed;
    close(job->fd);
    *job = (Job){0};
    if (save) {
      if (ok && link(temporary, destination)) {
        snprintf(message, size, "Cannot save file - %s", strerror(errno));
        reported = true;
      }
      download_cancel();
    } else {
      *finished = ok && !reported;
      playback_stop();
    }
    if (!reported)
      snprintf(message, size, "%s",
               save ? (ok ? "Saved to library" : "Download failed")
                    : (ok ? "Playback finished" : "Playback failed"));
    return true;
  }
  return changed;
}
bool playback_poll(char *message, size_t size, bool *finished) {
  *finished = false;
  bool changed = poll_job(&audio, message, size, finished);
  return poll_job(&download, message, size, finished) || changed;
}
