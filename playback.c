#define _POSIX_C_SOURCE 200809L
#include "playback.h"
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
  char *data;
  size_t size;
} Buffer;
static pid_t worker = -1;
static int updates = -1;
static char audio_file[256];

static size_t receive(void *ptr, size_t size, size_t count, void *opaque) {
  Buffer *b = opaque;
  size_t n = size * count;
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
static const char *find_url(const char *data) {
  struct json_object *root = json_tokener_parse(data), *streaming = NULL,
                     *formats = NULL;
  const char *result = NULL;
  if (!root || !json_object_object_get_ex(root, "streamingData", &streaming) ||
      !json_object_object_get_ex(streaming, "adaptiveFormats", &formats))
    goto done;
  for (size_t i = 0; i < json_object_array_length(formats); i++) {
    struct json_object *format = json_object_array_get_idx(formats, i);
    const char *mime = json_string(format, "mimeType");
    const char *url = json_string(format, "url");
    if (strstr(mime, "audio/webm") && strstr(mime, "opus") && *url) {
      result = strdup(url);
      break;
    }
  }
done:
  if (root)
    json_object_put(root);
  return result;
}
static int player_url(const char *id, char **url) {
  CURL *curl = curl_easy_init();
  struct curl_slist *headers = NULL;
  Buffer response = {0};
  char post[512];
  snprintf(post, sizeof post,
           "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
           "\"clientVersion\":\"1.20260101.01.00\",\"hl\":\"en\"}},"
           "\"videoId\":\"%s\"}",
           id);
  if (!curl)
    return -1;
  headers = curl_slist_append(headers, "Content-Type: application/json");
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
    *url = (char *)find_url(response.data ? response.data : "");
  else
    *url = NULL;
  free(response.data);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return *url ? 0 : -1;
}
static size_t save(void *ptr, size_t size, size_t count, void *opaque) {
  return fwrite(ptr, size, count, opaque);
}
static int progress(void *opaque, curl_off_t total, curl_off_t now,
                    curl_off_t a, curl_off_t b) {
  (void)a;
  (void)b;
  int *fd = opaque;
  if (total > 0) {
    char line[32];
    int n = snprintf(line, sizeof line, "PROGRESS %d\n",
                     (int)((now * 100) / total));
    (void)write(*fd, line, (size_t)n);
  }
  return 0;
}
static void send_status(int fd, const char *status) {
  (void)dprintf(fd, "%s\n", status);
}
static void child(const Track *track, int fd) {
  setpgid(0, 0);
  char *url = NULL;
  send_status(fd, "STATUS Resolving audio stream...");
  if (player_url(track->id, &url) < 0) {
    send_status(fd, "ERROR YouTube Music did not provide an audio URL");
    _exit(1);
  }
  char template[] = "/tmp/ymtui-audio-XXXXXX";
  int file = mkstemp(template);
  if (file < 0) {
    send_status(fd, "ERROR Cannot create audio download");
    free(url);
    _exit(1);
  }
  strcpy(audio_file, template);
  FILE *out = fdopen(file, "wb");
  CURL *curl = curl_easy_init();
  if (!out || !curl) {
    if (out)
      fclose(out);
    else
      close(file);
    if (curl)
      curl_easy_cleanup(curl);
    unlink(template);
    send_status(fd, "ERROR Cannot initialize audio download");
    free(url);
    _exit(1);
  }
  send_status(fd, "STATUS Downloading audio...");
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, save);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &fd);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 0L);
  CURLcode code = curl_easy_perform(curl);
  fclose(out);
  curl_easy_cleanup(curl);
  free(url);
  if (code != CURLE_OK) {
    unlink(template);
    send_status(fd, "ERROR Audio download failed");
    _exit(1);
  }
  send_status(fd, "STATUS Playing");
  pid_t player = fork();
  if (player < 0) {
    unlink(template);
    send_status(fd, "ERROR Cannot start ffplay");
    _exit(1);
  }
  if (!player) {
    execlp("ffplay", "ffplay", "-nodisp", "-autoexit", "-loglevel", "error",
           template, (char *)NULL);
    _exit(127);
  }
  int status;
  waitpid(player, &status, 0);
  unlink(template);
  if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
    send_status(fd, "ERROR ffplay was not found");
    _exit(1);
  }
  _exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}
bool playback_start(const Track *track) {
  playback_stop();
  int pipefd[2];
  if (pipe(pipefd) < 0)
    return false;
  worker = fork();
  if (worker < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return false;
  }
  if (!worker) {
    close(pipefd[0]);
    child(track, pipefd[1]);
  }
  close(pipefd[1]);
  updates = pipefd[0];
  int flags = fcntl(updates, F_GETFL, 0);
  fcntl(updates, F_SETFL, flags | O_NONBLOCK);
  return true;
}
void playback_stop(void) {
  if (worker > 0) {
    kill(-worker, SIGTERM);
    kill(worker, SIGTERM);
    waitpid(worker, NULL, 0);
    worker = -1;
  }
  if (updates >= 0) {
    close(updates);
    updates = -1;
  }
  if (*audio_file) {
    unlink(audio_file);
    *audio_file = 0;
  }
}
bool playback_active(void) { return worker > 0; }
bool playback_poll(char *message, size_t size) {
  if (updates < 0)
    return false;
  char line[128];
  ssize_t n = read(updates, line, sizeof line - 1);
  if (n > 0) {
    line[n] = 0;
    char *eol = strchr(line, '\n');
    if (eol)
      *eol = 0;
    if (!strncmp(line, "PROGRESS ", 9))
      snprintf(message, size, "Downloading audio... %s%%", line + 9);
    else if (!strncmp(line, "STATUS ", 7))
      snprintf(message, size, "%s", line + 7);
    else if (!strncmp(line, "ERROR ", 6))
      snprintf(message, size, "%s", line + 6);
    return true;
  }
  int status;
  if (waitpid(worker, &status, WNOHANG) == worker) {
    worker = -1;
    close(updates);
    updates = -1;
    snprintf(message, size,
             WIFEXITED(status) && !WEXITSTATUS(status) ? "Playback finished"
                                                       : "Playback stopped");
    unlink(audio_file);
    *audio_file = 0;
    return true;
  }
  return false;
}
