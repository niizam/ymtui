#include "app.h"
#include "bus.h"
#include "ui.h"
#include <curl/curl.h>
#include <errno.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int interactive(App *app, bool start_local, bool plain) {
  if (!term_init(&app->term, plain)) {
    fprintf(stderr,
            "ymtui requires a terminal. Use --list QUERY for text output.\n");
    return 1;
  }
  term_signals();
  if (term_enter(&app->term))
    return 1;
  app_start(app, start_local);
  bool dirty = true;
  while (!term_stopped()) {
    if (term_take_suspend()) {
      term_restore(&app->term);
      raise(SIGSTOP);
      if (term_enter(&app->term))
        break;
      dirty = true;
    }
    if (app_poll(app))
      dirty = true;
    if (dirty || term_take_resize()) {
      ui_draw(app);
      dirty = false;
    }
    int ready;
    if (searching(UI_SEARCH)) {
      ready = pump(UI_SEARCH, 0, 150);
      if (!searching(UI_SEARCH))
        dirty = true;
    } else {
      struct pollfd fds[] = {{0, POLLIN, 0}, bus_pollfd()};
      if (poll(fds, 2, 80) < 0) {
        if (errno == EINTR)
          continue;
        break;
      }
      ready = fds[0].revents;
    }
    if (ready > 0) {
      int c = term_key();
      if (c < 0)
        break;
      app_input(app, c);
      dirty = true;
    }
  }
  app_close(app);
  term_restore(&app->term);
  return 0;
}

static int list(Search *search) {
  search_start(search);
  while (searching(UI_SEARCH))
    pump(UI_SEARCH, -1, 500);
  if (*search->results.error) {
    fprintf(stderr, "%s\n", search->results.error);
    return 1;
  }
  for (size_t i = 0; i < search->results.count; i++) {
    Track *t = &search->results.tracks[i];
    term_render(t->title, 1024);
    printf("\t");
    term_render(t->artists, 1024);
    printf("\t");
    term_render(t->album, 1024);
    printf("\t%s\t%s%s\n", t->duration, WATCH, t->id);
  }
  return 0;
}

int main(int argc, char **argv) {
  setlocale(LC_CTYPE, "");
  bool plain = getenv("NO_COLOR") != NULL;
  bool batch = argc > 1 && !strcmp(argv[1], "--list");
  if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    puts("Usage: ymtui [QUERY ...]\n       ymtui --list QUERY ...\n       "
         "ymtui --local\n       ymtui --video VIDEO_ID");
    return 0;
  }
  App *app = calloc(1, sizeof *app);
  if (!app)
    return 1;
  for (int i = batch ? 2 : 1; i < argc; i++) {
    if (strlen(app->search.query) + strlen(argv[i]) + 2 >
        sizeof app->search.query) {
      fprintf(stderr, "Query too long\n");
      free(app);
      return 2;
    }
    if (*app->search.query)
      strcat(app->search.query, " ");
    strcat(app->search.query, argv[i]);
  }
  if ((batch || argc > 1) &&
      !app->search.query[strspn(app->search.query, " \t\r\n")]) {
    fprintf(stderr, "Expected a search query\n");
    free(app);
    return 2;
  }
  if (argc > 1 && !strcmp(argv[1], "--video")) {
    if (argc != 3 || !valid_id(argv[2])) {
      fprintf(stderr, "Expected an 11-character video ID\n");
      free(app);
      return 2;
    }
    search_set_video(&app->search, argv[2]);
  }
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
    free(app);
    return 1;
  }
  bool start_local = argc == 2 && !strcmp(argv[1], "--local");
  if (start_local)
    *app->search.query = 0;
  int rc = batch ? list(&app->search) : interactive(app, start_local, plain);
  cancel_search(UI_SEARCH);
  curl_global_cleanup();
  free(app);
  return rc;
}
