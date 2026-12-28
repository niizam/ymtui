#include "engine.h"
#include "json.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BEGIN                                                                  \
  "{\"contents\":{\"tabbedSearchResultsRenderer\":{\"tabs\":[{"                \
  "\"tabRenderer\":{\"content\":{\"sectionListRenderer\":{\"contents\":[{"     \
  "\"musicShelfRenderer\":{\"contents\":["
#define END "]}}]}}}}]}}}"
#define ITEM(id)                                                               \
  "{\"musicResponsiveListItemRenderer\":{\"playlistItemData\":{\"videoId\":"   \
  "\"" id "\"},\"thumbnail\":{\"musicThumbnailRenderer\":{\"thumbnail\":{"     \
  "\"thumbnails\":[{\"url\":\"https://example.com/small\"},{\"url\":\"https:/" \
  "/example.com/large\"}]}}},\"flexColumns\":["                                \
  "{\"musicResponsiveListItemFlexColumnRenderer\":{\"text\":{\"runs\":[{"      \
  "\"text\":\"Étude\"}]}}},"                                                   \
  "{\"musicResponsiveListItemFlexColumnRenderer\":{\"text\":{\"runs\":[{"      \
  "\"text\":\"A\"},{\"text\":\" & \"},{\"text\":\"B\"},{\"text\":\" • "        \
  "\"},{\"text\":\"Album\"},{\"text\":\" • \"},{\"text\":\"1:02:03\"}]}}}]}}"

int main(void) {
  JsonDoc doc =
      json_parse("{\"title\":\"\\u00c9tude \\ud83c\\udfb5\","
                 "\"url\":\"https:\\/\\/example.com?a=1\\u0026b=2\","
                 "\"bitrate\":160000,\"contentLength\":\"5000000000\"}");
  assert(!strcmp(str(doc.root, "title"), "Étude 🎵"));
  assert(!strcmp(str(doc.root, "url"), "https://example.com?a=1&b=2"));
  assert(json_integer(doc.root, "bitrate") == 160000);
  assert(json_integer(doc.root, "contentLength") == 5000000000LL);
  json_free(&doc);
  const char *query = "\"a\" \\u2022\n\t日本語";
  char *escaped = json_quote(query);
  assert(escaped);
  char body[256];
  snprintf(body, sizeof body, "{\"query\":%s}", escaped);
  free(escaped);
  doc = json_parse(body);
  assert(!strcmp(str(doc.root, "query"), query));
  json_free(&doc);
  assert(!json_parse("{\"bad\":\"\\ud800\"}").root);
  assert(!json_parse("{\"unfinished\":[").root);
  assert(!json_parse("{} extra").root);
  Results r;
  parse_results(&r, "invalid");
  assert(r.error[0] && !r.count);
  parse_results(&r, BEGIN END);
  assert(!r.error[0] && !r.count);
  parse_results(&r, BEGIN "null,{}, " ITEM("012345678-X") "," ITEM(
                        "012345678-X") "," ITEM("012345678&X") END);
  assert(!r.error[0] && r.count == 1);
  Track *t = &r.tracks[0];
  assert(!strcmp(t->thumbnail, "https://example.com/large"));
  assert(!strcmp(t->title, "Étude") && !strcmp(t->artists, "A & B"));
  assert(!strcmp(t->album, "Album") && !strcmp(t->duration, "1:02:03"));
  puts("engine tests passed");
}
