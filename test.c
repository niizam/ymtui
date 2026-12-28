#include "engine.h"
#include <assert.h>
#include <stdio.h>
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
