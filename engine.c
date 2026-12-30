#include "engine.h"
#include "json.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Json *runs(Json *cols, size_t n) {
  return get(get(get(at(cols, n), "musicResponsiveListItemFlexColumnRenderer"),
                 "text"),
             "runs");
}
static void append(char *dest, size_t cap, const char *text) {
  size_t used = strlen(dest);
  snprintf(dest + used, cap - used, "%s", text);
}
bool valid_id(const char *id) {
  return strlen(id) == 11 && strspn(id, "0123456789abcdefghijklmnopqrstuvwxyzAB"
                                        "CDEFGHIJKLMNOPQRSTUVWXYZ_-") == 11;
}
static void parse_track(Results *out, Json *row) {
  Json *cols = get(row, "flexColumns"), *first = at(runs(cols, 0), 0);
  const char *id = str(get(row, "playlistItemData"), "videoId");
  if (!*id)
    id = str(get(get(first, "navigationEndpoint"), "watchEndpoint"), "videoId");
  if (!valid_id(id) || !*str(first, "text"))
    return;
  for (size_t i = 0; i < out->count; i++)
    if (!strcmp(out->tracks[i].id, id))
      return;
  Track *t = &out->tracks[out->count++];
  strcpy(t->id, id);
  Json *thumbs = get(
      get(get(get(row, "thumbnail"), "musicThumbnailRenderer"), "thumbnail"),
      "thumbnails");
  if (length(thumbs)) {
    const char *url = str(at(thumbs, length(thumbs) - 1), "url");
    if (!strncmp(url, "https://", 8) && strlen(url) < sizeof t->thumbnail)
      strcpy(t->thumbnail, url);
  }
  append(t->title, sizeof t->title, str(first, "text"));
  Json *parts = runs(cols, 1);
  unsigned group = 0;
  for (size_t i = 0; i < length(parts); i++) {
    Json *part = at(parts, i);
    const char *s = str(part, "text");
    const char *browse =
        str(get(get(part, "navigationEndpoint"), "browseEndpoint"), "browseId");
    if (strstr(s, " • ") || !strcmp(s, "•"))
      group++;
    else if (strchr(s, ':') && strspn(s, "0123456789:") == strlen(s))
      append(t->duration, sizeof t->duration, s);
    else if (!strncmp(browse, "MPRE", 4) || group == 1)
      append(t->album, sizeof t->album, s);
    else if (group == 0)
      append(t->artists, sizeof t->artists, s);
  }
  if (!*t->artists)
    strcpy(t->artists, "Unknown artist");
  if (!*t->duration)
    strcpy(t->duration, "--:--");
}
void parse_results(Results *out, const char *data) {
  *out = (Results){0};
  JsonDoc doc = json_parse(data);
  Json *root = doc.root;
  Json *tabs =
      get(get(get(root, "contents"), "tabbedSearchResultsRenderer"), "tabs");
  Json *page = get(get(at(tabs, 0), "tabRenderer"), "content");
  Json *sections = get(get(page, "sectionListRenderer"), "contents");
  if (!is_array(sections))
    strcpy(out->error, "Unexpected YouTube Music response");
  for (size_t i = 0; i < length(sections); i++) {
    Json *items = get(get(at(sections, i), "musicShelfRenderer"), "contents");
    for (size_t j = 0; j < length(items) && out->count < LIMIT; j++)
      parse_track(out, get(at(items, j), "musicResponsiveListItemRenderer"));
  }
  json_free(&doc);
}

typedef struct {
  CURLM *multi;
  CURL *easy;
  struct curl_slist *headers;
  Results *out;
  char *body;
  size_t used;
} Request;
static Request requests[2];

static size_t receive(char *data, size_t size, size_t count, void *ctx) {
  Request *req = ctx;
  size_t n = size * count;
  if (n > 8 * 1024 * 1024 - req->used)
    return 0;
  char *buf = realloc(req->body, req->used + n + 1);
  if (!buf)
    return 0;
  req->body = buf;
  memcpy(buf + req->used, data, n);
  req->used += n;
  buf[req->used] = 0;
  return n;
}
bool searching(SearchSlot slot) { return requests[slot].multi != NULL; }
void cancel_search(SearchSlot slot) {
  Request *req = &requests[slot];
  if (req->multi && req->easy)
    curl_multi_remove_handle(req->multi, req->easy);
  if (req->easy)
    curl_easy_cleanup(req->easy);
  if (req->multi)
    curl_multi_cleanup(req->multi);
  curl_slist_free_all(req->headers);
  free(req->body);
  memset(req, 0, sizeof *req);
}
bool start_search(SearchSlot slot, const char *query, Results *out) {
  Request *req = &requests[slot];
  cancel_search(slot);
  *out = (Results){0};
  req->out = out;
  req->multi = curl_multi_init();
  req->easy = curl_easy_init();
  req->headers = curl_slist_append(NULL, "Content-Type: application/json");
  static const char prefix[] =
      "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\","
      "\"clientVersion\":\"1.20260101.01.00\",\"hl\":\"en\"}},\"params\":"
      "\"EgWKAQIIAWoKEAkQBRAKEAMQBA%3D%3D\",\"query\":";
  char *quoted = json_quote(query);
  char *post = quoted ? malloc(sizeof prefix + strlen(quoted) + 1) : NULL;
  if (post)
    sprintf(post, "%s%s}", prefix, quoted);
  free(quoted);
  if (!req->multi || !req->easy || !req->headers || !post)
    goto fail;
  CURL *c = req->easy;
  if (curl_easy_setopt(
          c, CURLOPT_URL,
          "https://music.youtube.com/youtubei/v1/search?prettyPrint=false") ||
      curl_easy_setopt(c, CURLOPT_HTTPHEADER, req->headers) ||
      curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, post) ||
      curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive) ||
      curl_easy_setopt(c, CURLOPT_WRITEDATA, req) ||
      curl_easy_setopt(c, CURLOPT_TIMEOUT, 18L) ||
      curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L) ||
      curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "") ||
      curl_multi_add_handle(req->multi, c) != CURLM_OK)
    goto fail;
  free(post);
  return true;
fail:
  free(post);
  strcpy(out->error, "Cannot initialize search");
  cancel_search(slot);
  return false;
}
int pump(SearchSlot slot, int fd, int timeout_ms) {
  Request *req = &requests[slot];
  int running, left;
  struct curl_waitfd input = {fd, CURL_WAIT_POLLIN, 0};
  if (curl_multi_perform(req->multi, &running) != CURLM_OK)
    goto fail;
  CURLMsg *msg = curl_multi_info_read(req->multi, &left);
  if (msg && msg->msg == CURLMSG_DONE) {
    long status = 0;
    curl_easy_getinfo(req->easy, CURLINFO_RESPONSE_CODE, &status);
    Results *r = req->out;
    if (msg->data.result != CURLE_OK)
      snprintf(r->error, sizeof r->error, "Search failed: %s",
               curl_easy_strerror(msg->data.result));
    else if (status != 200)
      snprintf(r->error, sizeof r->error, "YouTube Music returned HTTP %ld",
               status);
    else
      parse_results(r, req->body ? req->body : "");
    cancel_search(slot);
    return 0;
  }
  if (curl_multi_poll(req->multi, &input, fd >= 0 ? 1 : 0, timeout_ms, NULL) !=
      CURLM_OK)
    goto fail;
  return input.revents != 0;
fail:
  strcpy(req->out->error, "Network event loop failed");
  cancel_search(slot);
  return 0;
}
