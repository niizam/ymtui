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
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
  char *data;
  size_t size;
} Buffer;
static pid_t worker = -1;
static int updates = -1;
static Track selected;
static bool playing, failed;
const Track *playback_current(void) { return playing ? &selected : NULL; }

// The engine keeps the YouTube ID in brackets, even for translated titles.
static bool scan(Results *list, const char *id, char *path) {
  if (!list && !id)
    return false;
  char dir[PATH_MAX];
  const char *base = getenv("YMTUI_LIBRARY");
  if (!base || !*base) {
    const char *home = getenv("HOME");
    if (!home || snprintf(dir, sizeof dir, "%s/Downloads/ytengine/downloads",
                          home) >= (int)sizeof dir)
      return false;
    base = dir;
  }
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
    if (!ext ||
        (strcmp(ext, ".webm") && strcmp(ext, ".m4a") && strcmp(ext, ".mp3")) ||
        ext - name < 14 || ext[-13] != '[' || ext[-1] != ']')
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
      best = rate;
    }
  }
done:
  if (root)
    json_object_put(root);
  return result;
}
static int player_url(const char *id, char **url, char error[192]) {
  CURL *curl = curl_easy_init();
  struct curl_slist *headers = NULL;
  Buffer response = {0};
  char post[512];
  snprintf(
      post, sizeof post,
      "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
      "\"clientVersion\":\"1.20260701.01.00\",\"hl\":\"en\",\"gl\":\"US\"}},"
      "\"videoId\":\"%s\"}",
      id);
  if (!curl)
    return -1;
  headers = curl_slist_append(headers, "Content-Type: application/json");
  headers = curl_slist_append(headers, "Origin: https://music.youtube.com");
  headers = curl_slist_append(headers, "X-YouTube-Client-Name: 67");
  headers =
      curl_slist_append(headers, "X-YouTube-Client-Version: 1.20260701.01.00");
  curl_easy_setopt(
      curl, CURLOPT_URL,
      "https://music.youtube.com/youtubei/v1/player?prettyPrint=false");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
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
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return *url ? 0 : -1;
}
static int progress(void *opaque, curl_off_t total, curl_off_t now,
                    curl_off_t a, curl_off_t b) {
  (void)a;
  (void)b;
  static int last = -1;
  if (total > 0 && now <= total) {
    int value = (int)(100.0 * now / total);
    if (value != last)
      dprintf(*(int *)opaque, "Downloading %d%%\n", value);
    last = value;
  }
  return 0;
}

static void child(const Track *track, int fd) {
  signal(SIGTERM, SIG_DFL);
  signal(SIGPIPE, SIG_DFL);
  char path[PATH_MAX];
  bool local = scan(NULL, track->id, path);
  if (!local) {
    char *url = NULL, error[192] = "Cannot initialize player";
    if (player_url(track->id, &url, error) < 0) {
      dprintf(fd, "ERROR %s\n", error);
      _exit(1);
    }
    // The anonymous file disappears even after forced termination.
    FILE *out = tmpfile();
    CURL *curl = curl_easy_init();
    if (!out || !curl) {
      dprintf(fd, "ERROR Cannot initialize download\n");
      _exit(1);
    }
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &fd);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 180L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    free(url);
    unsigned char magic[4];
    if (code != CURLE_OK || (status != 200 && status != 206) || fflush(out) ||
        fseek(out, 0, SEEK_SET) || fread(magic, 1, 4, out) != 4 ||
        memcmp(magic, "\x1a\x45\xdf\xa3", 4) ||
        lseek(fileno(out), 0, SEEK_SET) < 0 || dup2(fileno(out), 0) < 0) {
      dprintf(fd, "ERROR Invalid download (HTTP %ld, %s)\n", status,
              curl_easy_strerror(code));
      _exit(1);
    }
    strcpy(path, "pipe:0");
  } else if (!freopen("/dev/null", "r", stdin))
    _exit(1);
  if (!freopen("/dev/null", "w", stdout) || !freopen("/dev/null", "w", stderr))
    _exit(1);
  dprintf(fd, "%s\n", local ? "Playing local" : "Playing");
  execlp("ffplay", "ffplay", "-nodisp", "-autoexit", "-loglevel", "error",
         "-protocol_whitelist", "file,pipe", "-i", path, (char *)NULL);
  dprintf(fd, "ERROR Cannot execute ffplay\n");
  _exit(127);
}

static char pending[512];
static size_t used;
bool playback_start(const Track *track) {
  playback_stop();
  int fds[2];
  if (pipe(fds) < 0)
    return false;
  if (fcntl(fds[0], F_SETFL, O_NONBLOCK) < 0 ||
      fcntl(fds[1], F_SETFD, FD_CLOEXEC) < 0 || (worker = fork()) < 0) {
    close(fds[0]);
    close(fds[1]);
    return false;
  }
  if (!worker) {
    close(fds[0]);
    child(track, fds[1]);
    _exit(1);
  }
  close(fds[1]);
  updates = fds[0];
  selected = *track;
  failed = false;
  used = 0;
  return true;
}
void playback_stop(void) {
  if (worker > 0) {
    kill(worker, SIGKILL);
    while (waitpid(worker, NULL, 0) < 0 && errno == EINTR) {
    }
    worker = -1;
  }
  if (updates >= 0)
    close(updates);
  updates = -1;
  playing = false;
}
bool playback_active(void) { return worker > 0; }
bool playback_poll(char *message, size_t size) {
  if (worker <= 0)
    return false;
  bool changed = false;
  while (updates >= 0) {
    ssize_t n = read(updates, pending + used, sizeof pending - 1 - used);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0)
      break;
    if (!n) {
      close(updates);
      updates = -1;
      break;
    }
    used += (size_t)n;
    pending[used] = 0;
    char *end;
    while ((end = strchr(pending, '\n'))) {
      *end = 0;
      if (!strncmp(pending, "ERROR ", 6))
        failed = true;
      if (!strncmp(pending, "Playing", 7))
        playing = true;
      snprintf(message, size, "%s", failed ? pending + 6 : pending);
      changed = true;
      size_t consumed = (size_t)(end - pending) + 1;
      used -= consumed;
      memmove(pending, pending + consumed, used + 1);
    }
  }
  int status;
  if (updates < 0 && waitpid(worker, &status, WNOHANG) == worker) {
    worker = -1;
    playing = false;
    if (!failed)
      snprintf(message, size, "%s",
               WIFEXITED(status) && !WEXITSTATUS(status) ? "Playback finished"
                                                         : "Playback failed");
    changed = true;
  }
  return changed;
}
