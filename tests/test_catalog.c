#include "../app.h"
#include "../app_library.h"
#include "../library_bus.h"
#include "../ui.h"
#include <assert.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static BrowseResult artist(void) {
  BrowseResult result = {0};
  strcpy(result.id, "UCsynthetic");
  strcpy(result.title, "Synthetic Artist");
  strcpy(result.subtitle, "Monthly audience: 42");
  strcpy(result.description, "Synthetic artist biography.\nA second paragraph "
                             "with enough text to wrap in a small terminal.");
  result.tracks = calloc(2, sizeof *result.tracks);
  result.links = calloc(2, sizeof *result.links);
  assert(result.tracks && result.links);
  result.count = result.link_count = 2;
  strcpy(result.tracks[0].id, "seed0000001");
  strcpy(result.tracks[0].title, "Synthetic track one");
  strcpy(result.tracks[1].id, "seed0000002");
  strcpy(result.tracks[1].title, "Synthetic track two");
  strcpy(result.links[0].id, "MPREsynthetic");
  strcpy(result.links[0].title, "Synthetic Album");
  strcpy(result.links[0].section, "Albums");
  result.links[0].kind = BROWSE_ALBUM;
  strcpy(result.links[1].id, "VLPLsynthetic");
  strcpy(result.links[1].title, "Show all");
  strcpy(result.links[1].section, "Top songs");
  result.links[1].kind = BROWSE_SECTION;
  return result;
}

int main(int argc, char **argv) {
  setlocale(LC_CTYPE, "");
  App *app = calloc(1, sizeof *app);
  assert(app);
  app->term = (Term){.rows = 24, .cols = 80, .page = 15, .unicode = true};
  app->views.current = SAVED;
  BrowseResult r = artist();
  catalog_accept(app, &r, BROWSE_ARTIST, NULL);
  assert(!r.tracks && !r.links && app->views.current == CATALOG);
  assert(app_view(app).count == 2 && app->catalog.back == SAVED);
  if (argc > 1) {
    if (!strcmp(argv[1], "--links"))
      catalog_key(app, 'v');
    else if (!strcmp(argv[1], "--about")) {
      catalog_key(app, 'v');
      catalog_key(app, 'v');
    }
    ui_draw(app);
  } else {
    assert(catalog_key(app, 'v') &&
           catalog_current(app)->mode == CATALOG_LINKS);
    assert(catalog_count(app) == 2 && app_view(app).count == 0);
    assert(catalog_key(app, 'j') && app->pos[CATALOG] == 1);
    assert(catalog_key(app, 'v') &&
           catalog_current(app)->mode == CATALOG_ABOUT);
    assert(catalog_count(app) >= 2);
    assert(catalog_key(app, 'v') &&
           catalog_current(app)->mode == CATALOG_TRACKS);
    app->pos[CATALOG] = 1;
    BrowseResult child = {0};
    strcpy(child.id, "MPREsynthetic");
    catalog_accept(app, &child, BROWSE_ALBUM, "Synthetic Album");
    assert(app->catalog.depth == 2 &&
           !strcmp(catalog_current(app)->result.title, "Synthetic Album"));
    char dir[] = "/tmp/ymtui-album-XXXXXX";
    assert(mkdtemp(dir));
    const char *old_env = getenv("HOME");
    char *old = old_env ? strdup(old_env) : NULL;
    assert(!setenv("HOME", dir, 1) && !playlist_load(&app->playlists));
    CatalogPage *album = catalog_page(app);
    album->result.tracks = calloc(1, sizeof *album->result.tracks);
    album->result.count = 1;
    assert(album->result.tracks);
    strcpy(album->result.tracks[0].id, "seed0000003");
    strcpy(album->result.tracks[0].title, "Synthetic album track");
    assert(catalog_key(app, 'C') && app->playlists.count == 1 &&
           app->playlists.items[0].count == 1 &&
           !*app->playlists.items[0].source);
    /* Publish synthetic metadata to the independent bus catalog, then
       save the album via the same callback used by the real D-Bus method.
       No transport is connected, but the model mutation is observable. */
    app_library_init(app);
    BrowseResult bus_page = artist();
    *bus_page.title = 0;
    app->metadata_kind = BROWSE_ARTIST;
    app_library_publish_browse(app, &bus_page);
    assert(!bus_page.tracks && app->bus_catalog_kind == BROWSE_ARTIST &&
           !strcmp(app->bus_catalog.title, "Artist"));
    uint32_t artist_handle = app->bus_catalog_id;
    Message body = {0};
    put32(&body, artist_handle);
    Call call = {.member = "SaveAlbumPlaylist",
                 .sig = "u",
                 .sender = ":1.1",
                 .serial = 1,
                 .body = {.p = body.bytes, .n = body.n}};
    bool changed;
    assert(library_bus_call(&call, &changed) && !changed &&
           app->playlists.count == 1);

    bus_page = artist();
    strcpy(bus_page.id, "MPREsynthetic");
    strcpy(bus_page.title, "Bus album");
    app->metadata_kind = BROWSE_ALBUM;
    app_library_publish_browse(app, &bus_page);
    assert(!bus_page.tracks && app->bus_catalog_kind == BROWSE_ALBUM &&
           app->bus_catalog_id != artist_handle);
    call.body.at = 0;
    assert(library_bus_call(&call, &changed) && !changed &&
           app->playlists.count == 1);
    body = (Message){0};
    put32(&body, app->bus_catalog_id);
    call.body = (Reader){body.bytes, body.n, 0, false, false};
    assert(library_bus_call(&call, &changed) && changed &&
           app->playlists.count == 2 && app->playlists.items[1].count == 2 &&
           !*app->playlists.items[1].source &&
           !strcmp(app->playlists.items[1].name, "Bus album"));
    assert(app->catalog.depth == 2 && app->views.current == CATALOG);
    library_bus_close();
    browse_free(&app->bus_catalog);
    playlist_free(&app->playlists);
    assert(!playlist_load(&app->playlists) && app->playlists.count == 2);
    playlist_free(&app->playlists);
    const char *files[] = {"/.cache/ytm/playlists", "/.cache/ytm", "/.cache",
                           ""};
    char path[PATH_MAX];
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
      snprintf(path, sizeof path, "%s%s", dir, files[i]);
      assert(!remove(path));
    }
    if (old)
      setenv("HOME", old, 1);
    else
      unsetenv("HOME");
    free(old);
    assert(catalog_key(app, 27) && app->catalog.depth == 1 &&
           app->pos[CATALOG] == 1);
    assert(catalog_key(app, 27) && app->views.current == SAVED &&
           !app->catalog.depth);
    r = artist();
    catalog_accept(app, &r, BROWSE_ARTIST, NULL);
    assert(catalog_key(app, 9) && app->views.current == SAVED);
    puts("catalog view tests passed");
  }
  catalog_free(&app->catalog);
  free(app);
}
