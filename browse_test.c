#include "browse.h"
#include <assert.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TXT(s) "{\"runs\":[{\"text\":\"" s "\"}]}"
#define BE(id) "{\"browseEndpoint\":{\"browseId\":\"" id "\"}}"
#define BROWSE_RUN(s, id)                                                      \
  "{\"runs\":[{\"text\":\"" s "\",\"navigationEndpoint\":" BE(id) "}]}"
#define COL(t)                                                                 \
  "{\"musicResponsiveListItemFlexColumnRenderer\":{\"text\":" t "}}"
#define TRACK(id, title)                                                       \
  "{\"musicResponsiveListItemRenderer\":{"                                     \
  "\"playlistItemData\":{\"videoId\":\"" id                                    \
  "\"},\"flexColumns\":[" COL(TXT(title)) "," COL(BROWSE_RUN(                  \
      "Fixture artist",                                                        \
      "UCsynthetic_artist")) "," COL(BROWSE_RUN("Fixture album",               \
                                                "MPREb_fixture")) "],"         \
                                                                  "\"fixedCol" \
                                                                  "umns\":["   \
                                                                  "{\"musicRe" \
                                                                  "sponsiveLi" \
                                                                  "stItemFixe" \
                                                                  "dColumnRen" \
                                                                  "derer\":{"  \
                                                                  "\"text\""   \
                                                                  ":" TXT(     \
                                                                      "2:34") "}}]}}"
#define CONT(tok)                                                              \
  "{\"continuationItemRenderer\":{\"continuationEndpoint\":{"                  \
  "\"continuationCommand\":{\"token\":\"" tok "\"}}}}"
#define TWO(id, title, subtitle)                                               \
  "{\"musicTwoRowItemRenderer\":{\"title\":" TXT(title) ",\"subtitle\":" TXT(  \
      subtitle) ",\"navigationEndpoint\":" BE(id) "}}"
#define TABS(contents)                                                         \
  "\"tabs\":[{\"tabRenderer\":{\"content\":{"                                  \
  "\"sectionListRenderer\":{\"contents\":[" contents "]}}}}]"
#define HEADER(title)                                                                                                      \
  "{\"musicResponsiveHeaderRenderer\":{\"title\":" TXT(                                                                    \
      title) ",\"straplineTextOne\":" BROWSE_RUN("Fixture artist",                                                         \
                                                 "UCsynthetic_artist") ",\"su"                                             \
                                                                       "btitl"                                             \
                                                                       "e\""                                               \
                                                                       ":" TXT("Fixture type") ",\"secondSubtitle\":" TXT( \
                                                                           "T"                                             \
                                                                           "w"                                             \
                                                                           "o"                                             \
                                                                           " "                                             \
                                                                           "t"                                             \
                                                                           "r"                                             \
                                                                           "a"                                             \
                                                                           "c"                                             \
                                                                           "k"                                             \
                                                                           "s") "}}"
#define MORE(id)                                                               \
  "\"moreContentButton\":{\"buttonRenderer\":{\"text\":" TXT(                  \
      "More") ",\"navigationEndpoint\":{\"browseEndpoint\":{\"browseId\":"     \
              "\"" id "\" ,\"params\":\"opaque%3D\"}}}}"
#define CAROUSEL(section, more, items)                                         \
  "{\"musicCarouselShelfRenderer\":{"                                          \
  "\"header\":{\"musicCarouselShelfBasicHeaderRenderer\":{\"title\":" TXT(     \
      section) "," more "}},\"contents\":[" items "]}}"

static void url_tests(void) {
  char id[BROWSE_ID_SIZE];
  assert(browse_playlist_id("PLabcdef", id) && !strcmp(id, "PLabcdef"));
  assert(browse_playlist_id("VLPLabcdef", id) && !strcmp(id, "PLabcdef"));
  assert(
      browse_playlist_id(
          " https://music.youtube.com/playlist?list=PLabcdef&si=foo\n", id) &&
      !strcmp(id, "PLabcdef"));
  assert(
      browse_playlist_id(
          "https://www.youtube.com/watch?v=synthetic&list=PLabcdef#t=4", id) &&
      !strcmp(id, "PLabcdef"));
  assert(!browse_playlist_id("https://bad.example/playlist?list=PLabcdef", id));
  assert(!browse_playlist_id(
      "https://music.youtube.com.bad.example/playlist?list=PLabcdef", id));
  assert(!browse_playlist_id(
      "https://music.youtube.com/playlist?list=one&list=two", id));
  assert(
      !browse_playlist_id("https://www.youtube.com/other?list=PLabcdef", id));
  assert(!browse_playlist_id("PLabc%3D", id));
  assert(!browse_playlist_id("", id));
}

static void playlist_tests(void) {
  static const char initial[] =
      "{\"contents\":{\"twoColumnBrowseResultsRenderer\":{" TABS(HEADER(
          "Fixture playlist")) ",\"secondaryContents\":{"
                               "\"sectionListRenderer\":{"
                               "\"contents\":[{"
                               "\"musicPlaylistShelfRenderer\":{"
                               "\"targetId\":\"PLfixture\",\"contents\":"
                               "[" TRACK("synthetic01", "Fixture A") "," TRACK(
                                   "synthetic01",
                                   "Fixture A duplicate") "," CONT("page%"
                                                                   "3D") "]"
                                                                         "}"
                                                                         "}"
                                                                         "]"
                                                                         ","
                                                                         "\"con"
                                                                         "tinua"
                                                                         "tions"
                                                                         "\":[{"
                                                                         "\"nex"
                                                                         "tCont"
                                                                         "inuat"
                                                                         "ionDa"
                                                                         "ta\":"
                                                                         "{\"co"
                                                                         "ntinu"
                                                                         "ation"
                                                                         "\":"
                                                                         "\"rel"
                                                                         "ated-"
                                                                         "only"
                                                                         "\"}}]"
                                                                         "}"
                                                                         "}"
                                                                         "}"
                                                                         "}"
                                                                         "}";
  static const char next[] =
      "{\"onResponseReceivedActions\":[{\"appendContinuationItemsAction\":{"
      "\"targetId\":\"unrelated\",\"continuationItems\":[" TRACK(
          "synthetic03",
          "Ignore") "]}},{\"appendContinuationItemsAction\":{"
                    "\"targetId\":\"PLfixture\",\"continuationItems\":[" TRACK(
                        "synthetic02", "Fixture B") "]}}]}";
  BrowseResult r = {0};
  strcpy(r.id, "PLfixture");
  char token[BROWSE_TOKEN_SIZE];
  assert(browse_parse_page(BROWSE_PLAYLIST, &r, initial, false, token));
  assert(!strcmp(token, "page%3D") && !strcmp(r.title, "Fixture playlist"));
  assert(r.count == 2 && !strcmp(r.tracks[0].id, r.tracks[1].id));
  assert(!strcmp(r.tracks[0].artist_id, "UCsynthetic_artist"));
  assert(!strcmp(r.tracks[0].album_id, "MPREb_fixture"));
  assert(!strcmp(r.tracks[0].duration, "2:34"));
  assert(browse_parse_page(BROWSE_PLAYLIST, &r, next, true, token));
  assert(!*token && r.count == 3 && !strcmp(r.tracks[2].id, "synthetic02"));
  assert(!browse_parse_page(BROWSE_PLAYLIST, &r,
                            "{\"continuationContents\":{"
                            "\"sectionListContinuation\":{\"contents\":[]}}}",
                            true, token));
  assert(*r.error);
  browse_free(&r);
  assert(!r.tracks && !r.count);
  assert(!browse_parse_page(BROWSE_PLAYLIST, &r, "{}", false, token));
  browse_free(&r);
  static const char empty[] =
      "{\"contents\":{\"twoColumnBrowseResultsRenderer\":{" TABS(HEADER(
          "Empty playlist")) ",\"secondaryContents\":{\"sectionListRenderer\":{"
                             "\"contents\":[{\"musicPlaylistShelfRenderer\":{"
                             "\"contents\":[]}}]}}}}}";
  assert(browse_parse_page(BROWSE_PLAYLIST, &r, empty, false, token));
  assert(!r.count && !*token && !strcmp(r.title, "Empty playlist"));
  browse_free(&r);
  static const char changed[] =
      "{\"contents\":{\"twoColumnBrowseResultsRenderer\":{" TABS(
          HEADER("Unrecognized playlist")) ",\"secondaryContents\":{"
                                           "\"sectionListRenderer\":{"
                                           "\"contents\":[{"
                                           "\"musicPlaylistShelfRenderer\":{"
                                           "\"contents\":[{\"futureRenderer\":{"
                                           "}}]}}]}}}}}";
  assert(!browse_parse_page(BROWSE_PLAYLIST, &r, changed, false, token));
  assert(*r.error);
  browse_free(&r);
}

static void artist_tests(void) {
  static const char
      artist[] =
          "{\"header\":{\"musicImmersiveHeaderRenderer\":{\"title\":" TXT(
              "Syntheti"
              "c "
              "artist") ",\"monthlyListenerCount\":" TXT("8 monthly listeners") "}},"
                                                                                "\"contents\":{"
                                                                                "\"singleColumnBrowseResultsRenderer\":{" TABS("{\"musicShelfRenderer\":{\"title\":" TXT("Top songs") ",\"bottomText\":" TXT("Show all") ",\"bottomEndpoint\":" BE("VLPLfixture") ",\"contents\":[" TRACK("synthetic01", "Top fixture") "]}} ," CAROUSEL(
                                                                                    "Album"
                                                                                    "s",
                                                                                    MORE(
                                                                                        "M"
                                                                                        "P"
                                                                                        "A"
                                                                                        "D"
                                                                                        "U"
                                                                                        "C"
                                                                                        "s"
                                                                                        "y"
                                                                                        "n"
                                                                                        "t"
                                                                                        "h"
                                                                                        "e"
                                                                                        "t"
                                                                                        "i"
                                                                                        "c"
                                                                                        "_"
                                                                                        "a"
                                                                                        "r"
                                                                                        "t"
                                                                                        "i"
                                                                                        "s"
                                                                                        "t"),
                                                                                    TWO("M"
                                                                                        "P"
                                                                                        "R"
                                                                                        "E"
                                                                                        "b"
                                                                                        "_"
                                                                                        "f"
                                                                                        "i"
                                                                                        "x"
                                                                                        "t"
                                                                                        "u"
                                                                                        "r"
                                                                                        "e",
                                                                                        "A"
                                                                                        "l"
                                                                                        "b"
                                                                                        "u"
                                                                                        "m"
                                                                                        " "
                                                                                        "f"
                                                                                        "i"
                                                                                        "x"
                                                                                        "t"
                                                                                        "u"
                                                                                        "r"
                                                                                        "e",
                                                                                        "2"
                                                                                        "0"
                                                                                        "2"
                                                                                        "6")) "," CAROUSEL("Fans like",
                                                                                                           MORE(
                                                                                                               "UCother_fixture"),
                                                                                                           TWO("UCother_fixture",
                                                                                                               "Peer fixture",
                                                                                                               "8 listeners"))) "}}}";
  BrowseResult r = {0};
  strcpy(r.id, "UCsynthetic_artist");
  char token[BROWSE_TOKEN_SIZE];
  assert(browse_parse_page(BROWSE_ARTIST, &r, artist, false, token));
  assert(!strcmp(r.title, "Synthetic artist") && r.count == 1);
  assert(r.link_count == 5);
  assert(r.links[0].kind == BROWSE_SECTION &&
         !strcmp(r.links[0].id, "VLPLfixture"));
  assert(r.links[1].kind == BROWSE_ALBUM &&
         !strcmp(r.links[1].section, "Albums"));
  assert(r.links[2].kind == BROWSE_SECTION &&
         !strcmp(r.links[2].params, "opaque%3D"));
  assert(r.links[3].kind == BROWSE_ARTIST);
  browse_free(&r);
  static const char grid[] =
      "{\"contents\":{\"singleColumnBrowseResultsRenderer\":{" TABS(
          "{\"gridRenderer\":{\"items\":[" TWO(
              "MPREb_fixture", "Album fixture",
              "2026") "," CONT("grid-next") "]}}") "}}}";
  static const char grid_next[] =
      "{\"continuationContents\":{\"gridContinuation\":{\"items\":[" TWO(
          "MPREb_fixture2", "Album fixture 2", "2027") "]}}}";
  assert(browse_parse_page(BROWSE_SECTION, &r, grid, false, token));
  assert(r.link_count == 1 && !strcmp(token, "grid-next"));
  assert(browse_parse_page(BROWSE_SECTION, &r, grid_next, true, token));
  assert(r.link_count == 2 && !*token);
  browse_free(&r);
}


/* The documented root has a small inline preview, separate video/live
 * sections and a Show all browse ID with opaque params. Top Songs then
 * contains a 100 + 50 item continuation sequence. Use synthetic metadata. */
static void artist_full_songs_tests(void) {
  static const char root[] =
      "{\"header\":{\"musicImmersiveHeaderRenderer\":{\"title\":" TXT("Fixture artist")
      ",\"description\":" TXT("Synthetic biography") "}},\"contents\":{"
      "\"singleColumnBrowseResultsRenderer\":{" TABS(
          "{\"musicShelfRenderer\":{\"title\":" TXT("Top songs")
          ",\"bottomText\":" TXT("Show all")
          ",\"bottomEndpoint\":{\"browseEndpoint\":{\"browseId\":\"VLOLAK5uy_fixture\","
          "\"params\":\"ggMCCAI%3D\"}},\"contents\":[" TRACK("preview0001","Inline preview") "]}},"
          CAROUSEL("Videos", MORE("VLPLvideos"),
                    "{\"musicTwoRowItemRenderer\":{\"title\":" TXT("Video preview")
                    ",\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"video000001\"}}}}")
          "," CAROUSEL("Albums", MORE("MPADUCsynthetic_artist"),
                       TWO("MPREb_fixture","Fixture album","2026"))) "}}}";
  BrowseResult artist = {0}, songs = {0};
  strcpy(artist.id, "UCsynthetic_artist");
  char token[BROWSE_TOKEN_SIZE];
  assert(browse_parse_page(BROWSE_ARTIST, &artist, root, false, token));
  assert(!*token && artist.count == 1 && !strcmp(artist.tracks[0].id,"preview0001"));
  assert(artist.link_count == 4);
  const BrowseLink *top = browse_artist_top_songs(&artist);
  assert(top && !strcmp(top->id,"VLOLAK5uy_fixture") &&
         !strcmp(top->params,"ggMCCAI%3D"));
  strcpy(songs.id, top->id);
  char *response = malloc(256 * 1024);
  assert(response);
  const size_t capacity = 256 * 1024;
  size_t n = (size_t)snprintf(response, capacity,
      "{\"header\":{\"musicHeaderRenderer\":{\"title\":" TXT("Top songs") "}},"
      "\"contents\":{\"singleColumnBrowseResultsRenderer\":{\"tabs\":[{"
      "\"tabRenderer\":{\"content\":{\"sectionListRenderer\":{\"contents\":[{"
      "\"musicPlaylistShelfRenderer\":{\"targetId\":\"OLAK5uy_fixture\",\"contents\":[");
  for (unsigned i = 0; i < 100; i++) {
    char id[12];
    snprintf(id, sizeof id, "top%08u", i);
    int written = snprintf(response+n, capacity-n, "%s" TRACK("%s","Top %u"),
                           i ? "," : "", id,i);
    assert(written > 0 && (size_t)written < capacity-n);
    n += (size_t)written;
  }
  int written = snprintf(response+n, capacity-n,
                         "," CONT("opaque-next%%3D") "]}}]}}}}]}}}");
  assert(written > 0 && (size_t)written < capacity-n);
  assert(browse_parse_page(BROWSE_SECTION,&songs,response,false,token));
  assert(songs.count == 100 && !strcmp(token,"opaque-next%3D"));
  n = (size_t)snprintf(response, capacity,
      "{\"onResponseReceivedActions\":[{\"appendContinuationItemsAction\":{"
      "\"targetId\":\"OLAK5uy_fixture\",\"continuationItems\":[");
  for (unsigned i = 100; i < 150; i++) {
    char id[12];
    snprintf(id, sizeof id, "top%08u",i);
    written = snprintf(response+n,capacity-n,"%s" TRACK("%s","Top %u"),
                       i == 100 ? "" : ",",id,i);
    assert(written > 0 && (size_t)written < capacity-n);
    n += (size_t)written;
  }
  snprintf(response+n,capacity-n,"]}}]}");
  assert(browse_parse_page(BROWSE_SECTION,&songs,response,true,token));
  assert(songs.count == 150 && !*token);
  browse_artist_complete(&artist,&songs);
  assert(artist.count == 150 && artist.link_count == 4 && !songs.tracks);
  assert(!strcmp(artist.id,"UCsynthetic_artist") &&
         !strcmp(artist.title,"Fixture artist") &&
         !strcmp(artist.description,"Synthetic biography"));
  for (unsigned i = 0; i < 150; i++) {
    char id[12];
    snprintf(id, sizeof id,"top%08u",i);
    assert(!strcmp(artist.tracks[i].id,id));
  }
  assert(browse_artist_top_songs(&artist));
  browse_free(&artist);
  free(response);

  static const char small[] =
      "{\"header\":{\"musicImmersiveHeaderRenderer\":{\"title\":" TXT("Small artist")
      "}},\"contents\":{\"singleColumnBrowseResultsRenderer\":{" TABS(
          "{\"musicShelfRenderer\":{\"title\":" TXT("Top songs")
          ",\"contents\":[" TRACK("preview0001","Single song") "]}}") "}}}";
  assert(browse_parse_page(BROWSE_ARTIST,&artist,small,false,token));
  assert(artist.count == 1 && !browse_artist_top_songs(&artist));
  browse_free(&artist);
}

static void album_tests(void) {
  static const char album[] =
      "{\"contents\":{\"twoColumnBrowseResultsRenderer\":{" TABS(HEADER(
          "Album fixture")) ",\"secondaryContents\":{\"sectionListRenderer\":{"
                            "\"contents\":[{\"musicShelfRenderer\":{"
                            "\"contents\":["
                            "{\"musicResponsiveListItemRenderer\":{"
                            "\"playlistItemData\":{\"videoId\":\"synthetic01\"}"
                            ","
                            "\"flexColumns\":[" COL(TXT("Album track")) "," COL(
                                TXT("2:34")) "]}}"
                                             "]}}," CAROUSEL(
                                                 "Other versions",
                                                 MORE("MPADUCsynthetic_artist"),
                                                 TWO("MPREb_other",
                                                     "Different version",
                                                     "2026")) "]}}}}}";
  BrowseResult r = {0};
  strcpy(r.id, "MPREb_album");
  char token[BROWSE_TOKEN_SIZE];
  assert(browse_parse_page(BROWSE_ALBUM, &r, album, false, token));
  assert(r.count == 1 && r.link_count == 2);
  assert(!strcmp(r.tracks[0].album, "Album fixture"));
  assert(!strcmp(r.tracks[0].album_id, "MPREb_album"));
  assert(!strcmp(r.tracks[0].artist_id, "UCsynthetic_artist"));
  assert(!strcmp(r.tracks[0].artists, "Fixture artist"));
  assert(!strcmp(r.tracks[0].duration, "2:34"));
  browse_free(&r);
}

int main(void) {
  url_tests();
  playlist_tests();
  artist_tests();
  artist_full_songs_tests();
  album_tests();
  /* Start/cancel without pumping a handle: no network request is made. */
  assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
  assert(!browse_start(BROWSE_ALBUM, "not-an-album", NULL));
  assert(browse_start(BROWSE_PLAYLIST, "PLfixture", NULL));
  assert(browse_pending());
  browse_cancel();
  assert(!browse_pending());
  assert(browse_start(BROWSE_ARTIST, "@fixture", NULL));
  browse_cancel();
  assert(!browse_pending());
  curl_global_cleanup();
  puts("browse metadata tests passed");
  return 0;
}
