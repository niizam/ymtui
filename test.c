#include "engine.h"
#include "json.h"
#include "lyrics.h"
#include "playlist.h"
#include "roman.h"
#include "search.h"
#include "state.h"
#include "term.h"
#include "views.h"
#include "watch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
static void ui_state_tests(void);
static void playlist_tests(void);
static void import_tests(void);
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
  ui_state_tests();
  playlist_tests();
  import_tests();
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
  parse_lyrics(&w, "{\"contents\":{\"sectionListRenderer\":{\"contents\":["
                   "{\"musicDescriptionShelfRenderer\":{\"description\":"
                   "{\"simpleText\":\"Test\\n雪\"}}}]}}}");
  assert(w.lyrics && !strcmp(w.lyrics, "Test\n雪"));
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
static void queue_tests(void) {
  static Queue q;
  static Results saved;
  WatchList radio = {0}, related = {0};
  Track seed = track("seed0000000");
  queue_insert(&q, 0, seed, '*');
  queue_insert(&q, 1, track("ppppppppppp"), '+');
  add_list(&radio, "aaaaaaaaaaa");
  add_list(&radio, "bbbbbbbbbbb");
  add_list(&radio, seed.id);
  add_list(&related, "bbbbbbbbbbb");
  add_list(&related, "ccccccccccc");
  add_list(&related, seed.id);
  queue_append(&q, &radio, '*');
  queue_append(&q, &related, '~');
  assert(q.count == 5 && q.kind[4] == '~');
  Order o = {0};
  for (size_t i = 0; i < q.count; i++) {
    assert(order_next(&q, &o, false, true) == i);
    order_play(&o, &q.tracks[i]);
  }
  assert(order_next(&q, &o, false, true) == q.count);
  assert(order_next(&q, &o, true, true) == 0);
  queue_move(&q, 4, 1);
  assert(q.kind[1] == '~' && q.kind[2] == '+' &&
         queue_find(&q, o.current) == 1);
  assert(order_next(&q, &o, false, true) == 2);
  assert(order_previous(&q, &o, true) == 4);
  order_play(&o, &q.tracks[4]);
  assert(order_next(&q, &o, false, true) == 1);
  queue_remove(&q, 4);
  assert(q.count == 4);
  o.gap = q.count;
  assert(order_next(&q, &o, false, true) == 1);
  o.priority[0] = 0;
  assert(order_next(&q, &o, false, true) == q.count);
  assert(order_next(&q, &o, true, true) == 0);
  o.gap = 2;
  assert(order_next(&q, &o, false, true) == 2);

  o = (Order){.repeat = REPEAT_ALL};
  order_play(&o, &q.tracks[0]);
  assert(order_previous(&q, &o, false) == q.count - 1);
  assert(order_previous(&q, &o, true) == q.count - 1);

  o = (Order){.shuffle = true};
  bool seen[QUEUE_LIMIT] = {0};
  size_t last = 0, previous = 0;
  for (size_t i = 0; i < q.count; i++) {
    size_t j = order_next(&q, &o, false, true);
    assert(j < q.count && !seen[j]);
    seen[j] = true;
    previous = last;
    last = j;
    order_play(&o, &q.tracks[j]);
  }
  assert(order_next(&q, &o, false, true) == q.count);
  assert(order_next(&q, &o, true, true) != last);
  assert(order_previous(&q, &o, true) == previous);

  char dir[] = "/tmp/ymtui-test-XXXXXX";
  assert(mkdtemp(dir));
  const char *home = getenv("HOME");
  char *old = home ? strdup(home) : NULL;
  assert(!setenv("HOME", dir, 1));
  strcpy(seed.title, "雪 \"Title\"");
  strcpy(seed.thumbnail, "https://example.com/art");
  saved.tracks[saved.count++] = seed;
  assert(state_store(&q, NULL) && state_store(NULL, &saved));
  q.count = saved.count = 0;
  assert(state_load(&q, &saved));
  assert(q.count == 4 && q.kind[1] == '~' &&
         !strcmp(q.tracks[1].id, "ccccccccccc"));
  assert(saved.count == 1 && !strcmp(saved.tracks[0].title, seed.title) &&
         !strcmp(saved.tracks[0].thumbnail, seed.thumbnail));
  q.count = 0;
  assert(state_store(&q, NULL) && state_load(&q, &saved) && !q.count &&
         saved.count == 1);
  char path[PATH_MAX];
  assert(!cache_path(path, "../invalid!"));
  assert(cache_path(path, seed.id) &&
         strstr(path, "/.cache/ytm/cache/seed0000000.webm"));
  Session session = {.volume = 37,
                     .shuffle = true,
                     .repeat = REPEAT_ALL,
                     .track = seed,
                     .ms = 12345,
                     .total = 23456};
  Session restored = {0};
  assert(session_store(&session) && session_load(&restored));
  assert(restored.volume == 37 && restored.shuffle &&
         restored.repeat == REPEAT_ALL);
  assert(restored.ms == 12345 && restored.total == 23456 &&
         !strcmp(restored.track.id, seed.id) &&
         !strcmp(restored.track.title, seed.title));
  session = (Session){.volume = 0, .repeat = REPEAT_ONE};
  assert(session_store(&session) && session_load(&restored));
  assert(!*restored.track.id && restored.volume == 0 && !restored.shuffle &&
         restored.repeat == REPEAT_ONE);
  session.volume = 101;
  assert(session_store(&session) && !session_load(&restored));
  assert(restored.volume == 0);
  snprintf(path, sizeof path, "%s/.cache/ytm/state", dir);
  FILE *bad = fopen(path, "w");
  assert(bad && fputs("{", bad) >= 0 && !fclose(bad));
  assert(!session_load(&restored));
  const char *files[] = {"/.cache/ytm/state",
                         "/.cache/ytm/queue",
                         "/.cache/ytm/saved",
                         "/.cache/ytm/cache",
                         "/.cache/ytm",
                         "/.cache",
                         ""};
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(path, sizeof path, "%s%s", dir, files[i]);
    assert(!remove(path));
  }
  if (old)
    setenv("HOME", old, 1);
  else
    unsetenv("HOME");
  free(old);
}

static void view_tests(void) {
  const enum View origins[] = {SONGS, LOCAL};
  for (size_t i = 0; i < 2; i++) {
    enum View o = origins[i];
    Views v = {.current = o};
    views_cycle(&v);
    assert(v.current == SAVED);
    views_cycle(&v);
    assert(v.current == PLAYLISTS);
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

    views_cycle(&v);
    views_cycle(&v);
    assert(v.current == PLAYLISTS);
    views_queue(&v);
    assert(v.current == QUEUE);
    views_queue(&v);
    assert(v.current == PLAYLISTS);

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
  const char *prefix = "https://clients5.google.com/translate_a/"
                       "single?client=dict-chrome-ex&sl=auto&q=";
  const char *suffix = "&dj=1&ie=UTF-8&oe=UTF-8&dt=rm";
  assert(!strncmp(url, prefix, strlen(prefix)));
  assert(strlen(url) <= ROMAN_URL_LIMIT);
  assert(!strcmp(url + strlen(url) - strlen(suffix), suffix));
  if (roman_expect_sample) {
    assert(!strcmp(
        url, "https://clients5.google.com/translate_a/"
             "single?client=dict-chrome-ex&sl=auto&q="
             "%E3%81%8A%E3%81%AF%E3%82%88%E3%81%86%20%7C%20"
             "%E4%BD%A0%E5%A5%BD%EF%BC%8C%E4%B8%96%E7%95%8C%E3%80%82%20%7C%20"
             "%EC%95%88%EB%85%95%ED%95%98%EC%84%B8%EC%9A%94"
             "&dj=1&ie=UTF-8&oe=UTF-8&dt=rm"));
    return strcpy(malloc(strlen(slurp("tests/roman.json")) + 1),
                  slurp("tests/roman.json"));
  }
  // Echo one romanized word per segment, and support the numeric separator.
  const char *sep = strstr(url, "9876543210") ? "9876543210" : "|";
  const char *encoded =
      strcmp(sep, "|") == 0 ? "%20%7C%20" : "%209876543210%20";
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
  assert(parsed && !strcmp(parsed, "Ohayō | Nǐ hǎo, shìjiè. | annyeonghaseyo"));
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

static void ui_state_tests(void) {
  const char *s = "aÉ日b";
  size_t i = strlen(s);
  i = utf8_prev(s, i);
  assert(s[i] == 'b');
  i = utf8_prev(s, i);
  assert(!strncmp(s + i, "日", 3));
  i = utf8_prev(s, i);
  assert(!strncmp(s + i, "É", 2));
  i = utf8_prev(s, i);
  assert(i == 0 && s[i] == 'a');
  assert(utf8_prev(s, 0) == 0);
  i = utf8_next(s, 0);
  assert(!strncmp(s + i, "É", 2));
  i = utf8_next(s, i);
  assert(!strncmp(s + i, "日", 3));
  i = utf8_next(s, i);
  assert(s[i] == 'b');
  assert(utf8_next(s, i) == strlen(s));

  Search *search = calloc(1, sizeof *search);
  assert(search);
  strcpy(search->query, "old");
  search_begin_edit(search);
  assert(search->editing && !strcmp(search->draft, "old"));
  assert(!search_edit(search, 21)); // Ctrl-U clears
  assert(!*search->draft);
  assert(!search_edit(search, ' '));
  assert(!search_edit(search, 13)); // whitespace-only does not submit
  assert(!search_edit(search, 'h'));
  assert(!search_edit(search, 'i'));
  assert(!search_edit(search, '!'));
  assert(!search_edit(search, 127)); // backspace
  assert(!strcmp(search->draft, " hi"));
  assert(search_edit(search, 13));
  assert(!strcmp(search->query, "hi"));
  assert(!search_edit(search, 27));
  assert(!search->editing);
  strcpy(search->query, "aÉ日b");
  search_begin_edit(search);
  assert(search->cursor == strlen(search->draft));
  search_edit(search, KEY_LEFT);
  search_edit(search, KEY_LEFT);
  assert(search->cursor == strlen("aÉ"));
  search_edit(search, KEY_DELETE);
  assert(!strcmp(search->draft, "aÉb"));
  search_edit(search, 127);
  assert(!strcmp(search->draft, "ab"));
  assert(search->cursor == 1);
  search_edit(search, 'X');
  assert(!strcmp(search->draft, "aXb"));
  search_edit(search, KEY_HOME);
  search_edit(search, '>');
  search_edit(search, KEY_END);
  search_edit(search, '<');
  assert(search_edit(search, 13));
  assert(!strcmp(search->query, ">aXb<"));
  search_set_video(search, "iqmwMQW0alQ");
  assert(search->results.count == 1 &&
         !strcmp(search->results.tracks[0].id, "iqmwMQW0alQ") &&
         !strcmp(search->query, "iqmwMQW0alQ"));
  free(search);

  Lyrics *l = calloc(1, sizeof *l);
  assert(l);
  char notice[256] = {0};
  lyrics_toggle_roman(l, notice, sizeof notice);
  assert(!l->romanized && !strcmp(notice, "No lyrics to romanize"));
  l->data.lyrics = strdup("English only");
  assert(l->data.lyrics);
  lyrics_toggle_roman(l, notice, sizeof notice);
  assert(!l->romanized && !strcmp(notice, "No CJK lyrics to romanize"));
  assert(!strcmp(lyrics_title(l), "Lyrics of the current track"));
  lyrics_free(l);
  free(l);
}

static void playlist_tests(void) {
  char dir[] = "/tmp/ymtui-playlists-XXXXXX";
  assert(mkdtemp(dir));
  const char *home = getenv("HOME");
  char *old = home ? strdup(home) : NULL;
  assert(!setenv("HOME", dir, 1));
  PlaylistSet set = {0};
  assert(!playlist_load(&set) && set.ready && !set.count);
  PlaylistId a, b, c;
  Track one = track("aaaaaaaaaaa"), two = track("bbbbbbbbbbb");
  strcpy(one.title, "雪 - \"title\"");
  strcpy(one.album, "Album");
  strcpy(one.thumbnail, "https://example.com/art");
  assert(playlist_create(&set, " ", NULL, &a));
  assert(!playlist_create(&set, "First", &one, &a) && a == 1);
  assert(playlist_create(&set, "First", NULL, &b));
  assert(!playlist_create(&set, "Second", NULL, &b) && b == 2);
  assert(!playlist_add(&set, a, &two));
  assert(!playlist_add(&set, a, &one));
  assert(!playlist_move(&set, a, 2, 0));
  assert(!playlist_remove(&set, a, 1));
  const Playlist *p = playlist_get_const(&set, a);
  assert(p && p->count == 2 && !strcmp(p->tracks[0].id, one.id) &&
         !strcmp(p->tracks[1].id, two.id));
  assert(playlist_move(&set, a, 2, 0));
  assert(playlist_remove(&set, a, 2));
  assert(playlist_rename(&set, a, "Second"));
  assert(!playlist_rename(&set, a, "Renamed"));
  assert(!playlist_delete(&set, b));
  assert(!playlist_create(&set, "Third", NULL, &c) && c == 3);
  playlist_free(&set);
  assert(!playlist_load(&set) && set.count == 2);
  p = playlist_get_const(&set, a);
  assert(p && p->count == 2 && !strcmp(p->name, "Renamed") &&
         !strcmp(p->tracks[0].title, one.title) &&
         !strcmp(p->tracks[0].thumbnail, one.thumbnail));
  assert(!playlist_get_const(&set, b));
  assert(set.next_id == 4);
  assert(!setenv("HOME", "/dev/null", 1));
  assert(playlist_rename(&set, a, "Failed rename"));
  assert(!strcmp(playlist_get_const(&set, a)->name, "Renamed"));
  assert(!setenv("HOME", dir, 1));
  char path[PATH_MAX];
  snprintf(path, sizeof path, "%s/.cache/ytm/playlists", dir);
  FILE *f = fopen(path, "w");
  assert(f && fputs("{", f) >= 0 && !fclose(f));
  assert(playlist_load(&set) && !set.ready);
  assert(playlist_create(&set, "Cannot overwrite", NULL, &a));
  f = fopen(path, "r");
  assert(f && fgetc(f) == '{' && fgetc(f) == EOF && !fclose(f));
  playlist_free(&set);
  const char *files[] = {"/.cache/ytm/playlists", "/.cache/ytm", "/.cache", ""};
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(path, sizeof path, "%s%s", dir, files[i]);
    assert(!remove(path));
  }
  if (old)
    setenv("HOME", old, 1);
  else
    unsetenv("HOME");
  free(old);
}

static void import_tests(void) {
  char dir[] = "/tmp/ymtui-import-XXXXXX";
  assert(mkdtemp(dir));
  const char *home = getenv("HOME");
  char *old = home ? strdup(home) : NULL;
  assert(!setenv("HOME", dir, 1));
  PlaylistSet set = {0};
  assert(!playlist_load(&set));
  char path[PATH_MAX];
  snprintf(path, sizeof path, "%s/.cache/ytm/playlists", dir);
  FILE *f = fopen(path, "w");
  assert(
      f &&
      fputs(
          "{\"version\":1,\"next_id\":\"2\"}\n"
          "{\"type\":\"playlist\",\"id\":\"1\",\"count\":0,\"name\":\"Old\"}\n",
          f) >= 0 &&
      !fclose(f));
  assert(!playlist_load(&set) && set.count == 1 && !*set.items[0].source);
  const size_t count = 297;
  Track *tracks = calloc(count, sizeof *tracks);
  assert(tracks);
  for (size_t i = 0; i < count; i++) {
    snprintf(tracks[i].id, sizeof tracks[i].id, "test%07zu", i);
    snprintf(tracks[i].title, sizeof tracks[i].title, "Synthetic %zu", i);
    strcpy(tracks[i].artist_id, "UCsynthetic");
    strcpy(tracks[i].album_id, "MPREsynthetic");
  }
  tracks[count - 1] = tracks[0]; // source order and duplicates survive import
  PlaylistId id = 0;
  assert(!playlist_snapshot(&set, "Old", "PLsynthetic", tracks, count, &id));
  assert(id == 2 && set.count == 2);
  const Playlist *p = playlist_get_const(&set, id);
  assert(p && p->count == count && !strcmp(p->name, "Old (2)") &&
         !strcmp(p->source, "PLsynthetic"));
  assert(
      playlist_snapshot(&set, "Duplicate", "PLsynthetic", tracks, count, NULL));
  assert(playlist_add(&set, id, tracks) && playlist_remove(&set, id, 0) &&
         playlist_move(&set, id, 0, 1));
  assert(!playlist_set_hidden(&set, id, tracks[0].id, true));
  p = playlist_get_const(&set, id);
  assert(p->hidden_count == 1 && playlist_hidden_rows(p) == 2);
  assert(!playlist_rename(&set, id, "Local name"));
  assert(!playlist_refresh(&set, id, "PLsynthetic", tracks + 1, 1));
  p = playlist_get_const(&set, id);
  assert(p->hidden_count == 1 && playlist_hidden_rows(p) == 0);
  assert(playlist_refresh(&set, id, "PLwrong", tracks, count));
  playlist_free(&set);
  assert(!playlist_load(&set));
  p = playlist_get_const(&set, id);
  assert(p->count == 1 && p->hidden_count == 1 &&
         !strcmp(p->name, "Local name"));
  assert(!playlist_refresh(&set, id, "PLsynthetic", tracks, count));
  p = playlist_get_const(&set, id);
  assert(p->count == count && playlist_hidden_rows(p) == 2 &&
         !strcmp(p->tracks[0].artist_id, "UCsynthetic") &&
         !strcmp(p->tracks[0].album_id, "MPREsynthetic"));
  assert(!playlist_set_hidden(&set, id, tracks[0].id, false));
  assert(playlist_hidden_rows(playlist_get_const(&set, id)) == 0);
  assert(!setenv("HOME", "/dev/null", 1));
  assert(playlist_set_hidden(&set, id, tracks[0].id, true));
  assert(playlist_hidden_rows(playlist_get_const(&set, id)) == 0);
  assert(!setenv("HOME", dir, 1));
  playlist_free(&set);
  assert(!playlist_load(&set) && playlist_get_const(&set, id)->count == count);
  playlist_free(&set);
  f = fopen(path, "w");
  assert(f && fputs("{\"version\":2,\"next_id\":\"bad\"}\n", f) >= 0 &&
         !fclose(f));
  assert(playlist_load(&set) && !set.ready);
  playlist_free(&set);
  free(tracks);
  const char *files[] = {"/.cache/ytm/playlists", "/.cache/ytm", "/.cache", ""};
  for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
    snprintf(path, sizeof path, "%s%s", dir, files[i]);
    assert(!remove(path));
  }
  if (old)
    setenv("HOME", old, 1);
  else
    unsetenv("HOME");
  free(old);
}
