#include "engine.h"
#include "views.h"
#include "watch.h"
#include "roman.h"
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

static void watch_tests(void);
static void queue_tests(void);
static void view_tests(void);
static void roman_tests(void);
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
  watch_tests();
  queue_tests();
  view_tests();
  roman_tests();
  puts("engine tests passed");
}

static char *slurp(const char *path) {
  FILE *f = fopen(path, "rb");
  assert(f);
  static char data[256 * 1024];
  size_t n = fread(data, 1, sizeof data - 1, f);
  assert(feof(f));
  fclose(f);
  data[n] = 0;
  return data;
}
static void watch_tests(void) {
  Watch w = {0};
  char playlist[128], params[1024], context[2048], lyrics_id[128],
      related_id[128];
  parse_watch_shell(&w, slurp("tests/next_shell.json"), playlist,
                    sizeof playlist, params, sizeof params, context,
                    sizeof context, lyrics_id, sizeof lyrics_id, related_id,
                    sizeof related_id);
  assert(!w.error[0]);
  assert(!strcmp(playlist, "RDAMVMiqmwMQW0alQ"));
  assert(!strcmp(params, "wAEB8gECeAHqBAtpcW13TVFXMGFsUQ%3D%3D"));
  assert(!strncmp(context, "CAEaEVJEQU1WTW", 14));
  assert(!strcmp(lyrics_id, "MPLYt_JrECyN7IwMh-3"));
  assert(!strcmp(related_id, "MPTRt_JrECyN7IwMh-3"));
  parse_watch_shell(&w, "invalid", playlist, sizeof playlist, params,
                    sizeof params, context, sizeof context, lyrics_id,
                    sizeof lyrics_id, related_id, sizeof related_id);
  assert(w.error[0] && !playlist[0] && !lyrics_id[0]);
  *w.error = 0;

  WatchList list = {0};
  parse_watch_queue(&list, slurp("tests/next_radio.json"), false);
  assert(list.count == 6);
  assert(!strcmp(list.tracks[0].id, "QO9CuvM-Pjk"));
  assert(!strcmp(list.tracks[0].title, "烙印の名は赫く"));
  assert(!strcmp(list.tracks[0].artists, "ELFENSJóN"));
  assert(!strcmp(list.tracks[0].album, "EPHEMERA"));
  assert(!strcmp(list.tracks[0].duration, "3:53"));
  assert(!strncmp(list.tracks[0].thumbnail, "https://", 8));
  assert(!strcmp(list.tracks[2].artists, "Nakuru Aitsuki & Itsuki Natsume"));
  parse_watch_queue(&list, slurp("tests/next_continuation.json"), true);
  assert(list.count == 10);
  assert(!strcmp(list.tracks[6].id, "pWCqw0Fa9yg"));
  assert(!strcmp(list.tracks[6].title, "Sanctum (feat. tug)"));
  parse_watch_queue(&list, "{}", true);
  assert(list.count == 10);

  parse_lyrics(&w, slurp("tests/lyrics.json"));
  assert(w.lyrics &&
         !strncmp(w.lyrics, "手の平で崩れる", strlen("手の平で崩れる")));
  assert(strchr(w.lyrics, '\n'));
  assert(!strcmp(w.source, "Source: LyricFind"));
  parse_lyrics(&w, "{\"contents\":{}}");
  assert(!w.lyrics && !w.source[0]);

  WatchList related = {0};
  parse_related(&related, slurp("tests/related.json"));
  assert(related.count == 4);
  assert(!strcmp(related.tracks[0].id, "qmapXgpHO1k"));
  assert(!strcmp(related.tracks[0].title, "Hexenjagd / REINCARNATE Ver"));
  assert(!strcmp(related.tracks[0].artists, "ELFENSJóN"));
  assert(!strcmp(related.tracks[0].album, "REINCARNATE"));
  parse_related(&related, "invalid");
  assert(related.count == 4);
  watch_free(&w);
}
static Track track(const char *id) {
  Track t = {0};
  strcpy(t.id, id);
  strcpy(t.title, id);
  return t;
}
static void add_list(WatchList *list, const char *id) {
  list->tracks[list->count++] = track(id);
}
static void take(Queue *q) {
  q->count--;
  if (q->picks)
    q->picks--;
  if (q->queued)
    q->queued--;
  memmove(q->tracks, q->tracks + 1, q->count * sizeof(Track));
}
static void queue_tests(void) {
  WatchList radio = {0}, related = {0};
  add_list(&radio, "aaaaaaaaaaa");
  add_list(&radio, "bbbbbbbbbbb");
  add_list(&radio, "ccccccccccc");
  add_list(&radio, "seed0000000");
  add_list(&related, "bbbbbbbbbbb");
  add_list(&related, "ddddddddddd");
  add_list(&related, "seed0000000");
  add_list(&related, "eeeeeeeeeee");
  char played[PLAYED_LIMIT][12];
  size_t n = 0;
  strcpy(played[n++], "seed0000000");
  Queue q = {0};
  bool phase = false;
  Track next;

  // Still loading and nothing queued: wait.
  assert(queue_next(&q, true, false, true, &phase, &related, played, n,
                    &next) == QUEUE_WAIT);
  queue_append(&q, &radio, false, "seed0000000", played, n);
  assert(q.count == 3 && q.queued == 3); // seed excluded
  const char *order[] = {"aaaaaaaaaaa", "bbbbbbbbbbb", "ccccccccccc"};
  for (int i = 0; i < 3; i++) {
    assert(queue_next(&q, false, false, true, &phase, &related, played, n,
                      &next) == QUEUE_PLAY);
    assert(!strcmp(next.id, order[i]));
    strcpy(played[n++], next.id);
    take(&q);
  }
  assert(!phase);
  // Queue exhausted: recommendations, skipping played b and the seed.
  assert(queue_next(&q, false, false, true, &phase, &related, played, n,
                    &next) == QUEUE_PLAY);
  assert(phase && q.count == 2);
  assert(!strcmp(next.id, "ddddddddddd") &&
         !strcmp(q.tracks[1].id, "eeeeeeeeeee"));
  strcpy(played[n++], next.id);
  take(&q);
  assert(queue_next(&q, false, false, true, &phase, &related, played, n,
                    &next) == QUEUE_PLAY);
  assert(!strcmp(next.id, "eeeeeeeeeee"));
  take(&q);
  // Recommendations exhausted: stop, and stay stopped.
  assert(queue_next(&q, false, false, true, &phase, &related, played, n,
                    &next) == QUEUE_STOP);
  assert(queue_next(&q, false, false, true, &phase, &related, played, n,
                    &next) == QUEUE_STOP);

  // An explicit pick plays before the radio queue, and recommendations wait
  // until both are used up.
  q = (Queue){0};
  phase = false;
  q.tracks[q.count++] = track("ppppppppppp");
  q.picks = q.queued = 1;
  queue_append(&q, &radio, false, "seed0000000", played, 0);
  assert(q.count == 4 && q.queued == 4);
  const char *order2[] = {"ppppppppppp", "aaaaaaaaaaa", "bbbbbbbbbbb",
                          "ccccccccccc"};
  for (int i = 0; i < 4; i++) {
    assert(queue_next(&q, false, false, true, &phase, &related, played, 0,
                      &next) == QUEUE_PLAY);
    assert(!strcmp(next.id, order2[i]));
    assert(!phase);
    take(&q);
  }
  assert(queue_next(&q, false, false, true, &phase, &related, played, 0,
                    &next) == QUEUE_PLAY);
  assert(phase && !strcmp(next.id, "bbbbbbbbbbb"));

  // A failed watch request stops instead of waiting or recommending.
  q = (Queue){0};
  phase = false;
  assert(queue_next(&q, false, true, true, &phase, &related, played, 0,
                    &next) == QUEUE_STOP);
  // Without a started track nothing is recommended.
  assert(queue_next(&q, false, false, false, &phase, &related, played, 0,
                    &next) == QUEUE_STOP);
}

static void view_tests(void) {
  const enum View origins[] = {SONGS, LOCAL};
  for (size_t i = 0; i < 2; i++) {
    enum View o = origins[i];
    Views v = {.current = o};
    views_cycle(&v);
    assert(v.current == SAVED);
    views_cycle(&v);
    assert(v.current == QUEUE);
    views_cycle(&v);
    assert(v.current == LYRICS);
    views_cycle(&v);
    assert(v.current == o);

    // Direct shortcut, followed by Tab.
    views_lyrics(&v);
    assert(v.current == LYRICS);
    views_cycle(&v);
    assert(v.current == o);
    // Direct shortcut, toggled off.
    views_lyrics(&v);
    views_lyrics(&v);
    assert(v.current == o);

    views_queue(&v);
    assert(v.current == QUEUE);
    views_queue(&v);
    assert(v.current == o);
    views_queue(&v);
    views_cycle(&v);
    assert(v.current == LYRICS);
    views_cycle(&v);
    assert(v.current == o);

    // Shortcuts from Saved, Queue and Lyrics keep the original view.
    views_cycle(&v);
    views_lyrics(&v);
    assert(v.current == LYRICS);
    views_cycle(&v);
    assert(v.current == o);
    views_cycle(&v);
    views_queue(&v);
    assert(v.current == QUEUE);
    views_queue(&v);
    assert(v.current == SAVED);
    views_queue(&v);
    views_lyrics(&v);
    assert(v.current == LYRICS);
    views_queue(&v);
    assert(v.current == QUEUE);
    views_cycle(&v);
    assert(v.current == LYRICS);
    views_cycle(&v);
    assert(v.current == o);

    // Changing the underlying view changes where Tab returns.
    enum View other = o == SONGS ? LOCAL : SONGS;
    v.current = other;
    views_lyrics(&v);
    views_cycle(&v);
    assert(v.current == other);
  }
}


static int roman_requests;
static bool roman_expect_sample;
static char *roman_fixture(const char *url, char error[160]) {
  (void)error;
  roman_requests++;
  const char *prefix =
      "https://clients5.google.com/translate_a/single?client=dict-chrome-ex&sl=auto&q=";
  const char *suffix = "&dj=1&ie=UTF-8&oe=UTF-8&dt=rm";
  assert(!strncmp(url, prefix, strlen(prefix)));
  assert(strlen(url) <= ROMAN_URL_LIMIT);
  assert(!strcmp(url + strlen(url) - strlen(suffix), suffix));
  if (roman_expect_sample) {
    assert(!strcmp(
        url, "https://clients5.google.com/translate_a/single?client=dict-chrome-ex&sl=auto&q="
             "%E3%81%8A%E3%81%AF%E3%82%88%E3%81%86%20%7C%20"
             "%E4%BD%A0%E5%A5%BD%EF%BC%8C%E4%B8%96%E7%95%8C%E3%80%82%20%7C%20"
             "%EC%95%88%EB%85%95%ED%95%98%EC%84%B8%EC%9A%94"
             "&dj=1&ie=UTF-8&oe=UTF-8&dt=rm"));
    return strcpy(malloc(strlen(slurp("tests/roman.json")) + 1), slurp("tests/roman.json"));
  }
  // Echo one romanized word per segment, and support the numeric separator.
  const char *sep = strstr(url, "9876543210") ? "9876543210" : "|";
  const char *encoded = strcmp(sep, "|") == 0 ? "%20%7C%20" : "%209876543210%20";
  size_t parts = 1;
  for (const char *p = url; (p = strstr(p, encoded)); p += strlen(encoded))
    parts++;
  char *data = malloc(64 + parts * 16);
  assert(data);
  strcpy(data, "{\"sentences\":[{\"src_translit\":\"");
  for (size_t i = 0; i < parts; i++) {
    if (i) {
      strcat(data, " ");
      strcat(data, sep);
      strcat(data, " ");
    }
    strcat(data, "a");
  }
  strcat(data, "\"}]}");
  return data;
}
static void roman_tests(void) {
  char *parsed = parse_roman(slurp("tests/roman.json"));
  assert(parsed &&
         !strcmp(parsed, "Ohayō | Nǐ hǎo, shìjiè. | annyeonghaseyo"));
  free(parsed);
  assert(!parse_roman("invalid"));
  assert(!parse_roman("{\"sentences\":[{}]}"));
  assert(roman_has_cjk("おはよう", strlen("おはよう")));
  assert(roman_has_cjk("你好", strlen("你好")));
  assert(roman_has_cjk("안녕", strlen("안녕")));
  assert(!roman_has_cjk("Hello, Étude", strlen("Hello, Étude")));
  assert(!roman_has_cjk("", 0));

  char error[160] = {0};
  roman_expect_sample = true;
  roman_requests = 0;
  char *text = romanize_with("おはよう\n\n  \nEnglish line\n你好，世界。\r\n"
                             "안녕하세요\n",
                             error, roman_fixture);
  assert(text && roman_requests == 1);
  assert(!strcmp(text, "Ohayō\n\n  \nEnglish line\nNǐ hǎo, shìjiè.\r\n"
                       "annyeonghaseyo\n"));
  free(text);

  // A response containing a different number of lines is rejected.
  const size_t lines[] = {0, 2};
  char *out[3] = {0};
  assert(!roman_map(slurp("tests/roman.json"), "|", lines, 2, out));
  assert(!out[0] && !out[2]);
  const size_t three[] = {0, 2, 2};
  assert(roman_map(slurp("tests/roman.json"), "|", three, 3, out));
  assert(!strcmp(out[0], "Ohayō") && !out[1]);
  assert(!strcmp(out[2], "Nǐ hǎo, shìjiè. annyeonghaseyo"));
  free(out[0]);
  free(out[2]);

  // Lyrics containing a pipe use another separator.
  roman_expect_sample = false;
  roman_requests = 0;
  text = romanize_with("夜 | 朝\nこんにちは", error, roman_fixture);
  assert(text && !strcmp(text, "a\na") && roman_requests == 1);
  free(text);

  // Long lyrics and an overlong single line are split across requests.
  char *big = malloc(9000);
  assert(big);
  *big = 0;
  for (int i = 0; i < 1500; i++)
    strcat(big, "あ");
  strcat(big, "\n\nKeep this\n");
  for (int i = 0; i < 100; i++)
    strcat(big, "夜\n");
  roman_requests = 0;
  text = romanize_with(big, error, roman_fixture);
  assert(text && roman_requests >= 2);
  assert(strstr(text, "\n\nKeep this\na\n"));
  size_t newlines = 0;
  for (char *p = text; *p; p++)
    newlines += *p == '\n';
  assert(newlines == 103);
  free(text);
  free(big);
}
