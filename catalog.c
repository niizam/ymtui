#include "catalog.h"
#include "app.h"
#include "library_bus.h"
#include <stdio.h>
#include <string.h>

CatalogPage *catalog_page(App *app) {
  return app->catalog.depth ? &app->catalog.pages[app->catalog.depth - 1]
                            : NULL;
}

const CatalogPage *catalog_current(const App *app) {
  return app->catalog.depth ? &app->catalog.pages[app->catalog.depth - 1]
                            : NULL;
}

void catalog_free(Catalog *catalog) {
  for (size_t i = 0; i < catalog->depth; i++)
    browse_free(&catalog->pages[i].result);
  *catalog = (Catalog){0};
}

const char *catalog_mode_name(enum CatalogMode mode) {
  return mode == CATALOG_TRACKS  ? "Tracks"
         : mode == CATALOG_LINKS ? "Browse"
                                 : "About";
}

const char *catalog_kind_name(enum BrowseKind kind) {
  switch (kind) {
  case BROWSE_ARTIST:
    return "Artist";
  case BROWSE_ALBUM:
    return "Album";
  case BROWSE_PLAYLIST:
    return "Playlist";
  case BROWSE_SECTION:
    return "Section";
  }
  return "Catalog";
}

void catalog_accept(App *app, BrowseResult *result, enum BrowseKind kind,
                    const char *fallback) {
  Catalog *catalog = &app->catalog;
  if (app->views.current != CATALOG || !catalog->depth) {
    catalog_free(catalog);
    catalog->back = app->views.current == CATALOG ? SONGS : app->views.current;
  } else {
    CatalogPage *old = catalog_page(app);
    old->position[old->mode] = app->pos[CATALOG];
  }
  if (catalog->depth == CATALOG_HISTORY) {
    browse_free(&catalog->pages[0].result);
    memmove(catalog->pages, catalog->pages + 1,
            (CATALOG_HISTORY - 1) * sizeof *catalog->pages);
    catalog->depth--;
  }
  CatalogPage *page = &catalog->pages[catalog->depth++];
  *page = (CatalogPage){.result = *result, .kind = kind};
  *result = (BrowseResult){0}; // transfer ownership
  if (!*page->result.title)
    snprintf(page->result.title, sizeof page->result.title, "%s",
             fallback && *fallback ? fallback : catalog_kind_name(kind));
  if (!page->result.count && page->result.link_count)
    page->mode = CATALOG_LINKS;
  else if (!page->result.count && *page->result.description)
    page->mode = CATALOG_ABOUT;
  app->views.current = CATALOG;
  app->pos[CATALOG] = 0;
}

/* Wrap at the last space that fits, retaining explicit line breaks. */
static const char *about_line(const char *text, int width, const char **next) {
  const char *p = text, *space = NULL;
  int used = 0;
  while (*p && *p != '\n') {
    size_t n = utf8_next(p, 0);
    int w = term_width(p, n);
    if (used + w > width && p != text)
      break;
    if (*p == ' ')
      space = p;
    used += w;
    p += n;
  }
  const char *end = p;
  if (*p && *p != '\n' && space && space > text)
    end = p = space;
  if (*p == '\n')
    p++;
  else
    while (*p == ' ')
      p++;
  *next = p;
  return end;
}

static size_t about_rows(const App *app, bool draw, size_t top) {
  const CatalogPage *page = catalog_current(app);
  const Term *t = &app->term;
  if (!page)
    return 0;
  int width = t->cols - 4;
  if (width > 90)
    width = 90;
  if (width < 1)
    width = 1;
  int margin = (t->cols - width) / 2;
  size_t row = 0;
  const char *text = page->result.description;
  for (; *text; row++) {
    const char *next;
    const char *end = about_line(text, width, &next);
    if (draw && row >= top && row - top < (size_t)t->page) {
      char line[sizeof page->result.description];
      size_t n = (size_t)(end - text);
      memcpy(line, text, n);
      line[n] = 0;
      term_line(t, 4 + (int)(row - top));
      printf("\033[%dG", margin + 1);
      term_fit(t, line, width);
    }
    text = next;
  }
  return row;
}

size_t catalog_count(const App *app) {
  const CatalogPage *page = catalog_current(app);
  if (!page)
    return 0;
  switch (page->mode) {
  case CATALOG_TRACKS:
    return page->result.count;
  case CATALOG_LINKS:
    return page->result.link_count;
  case CATALOG_ABOUT:
    return about_rows(app, false, 0);
  }
  return 0;
}

bool catalog_key(App *app, int key) {
  if (app->metadata_action == META_VISIT && !app->metadata_bus && key == 27) {
    browse_cancel();
    app->metadata_action = META_NONE;
    strcpy(app->notice, "Browse cancelled");
    return true;
  }
  if (app->views.current != CATALOG)
    return false;
  CatalogPage *page = catalog_page(app);
  if (!page) {
    app->views.current = SONGS;
    return true;
  }
  size_t *pos = &app->pos[CATALOG];
  if (key == 27 || key == 'B' || key == 9) {
    if (key == 9) {
      page->position[page->mode] = *pos;
      app->views.current = app->catalog.back;
    } else if (app->catalog.depth > 1) {
      browse_free(&page->result);
      app->catalog.depth--;
      page = catalog_page(app);
      *pos = page->position[page->mode];
    } else {
      enum View back = app->catalog.back;
      catalog_free(&app->catalog);
      app->views.current = back;
    }
    return true;
  }
  if (key == 'C' && page->kind == BROWSE_ALBUM) {
    PlaylistId id = 0;
    const char *err =
        playlist_snapshot(&app->playlists, page->result.title, "",
                          page->result.tracks, page->result.count, &id);
    snprintf(app->notice, sizeof app->notice, "%s",
             err ? err : "Album saved as a local playlist");
    if (!err)
      library_bus_changed(id);
    return true;
  }
  if (key == 'v') {
    page->position[page->mode] = *pos;
    for (int n = 0; n < 3; n++) {
      page->mode = (page->mode + 1) % 3;
      if ((page->mode == CATALOG_TRACKS && page->result.count) ||
          (page->mode == CATALOG_LINKS && page->result.link_count) ||
          (page->mode == CATALOG_ABOUT && *page->result.description))
        break;
    }
    *pos = page->position[page->mode];
    return true;
  }
  if (page->mode == CATALOG_TRACKS)
    return false;
  size_t count = catalog_count(app), last = count ? count - 1 : 0;
  if (page->mode == CATALOG_ABOUT)
    last = count > (size_t)app->term.page ? count - (size_t)app->term.page : 0;
  if (*pos > last)
    *pos = last;
  if (app_navigate(key, pos, last, app->term.page))
    return true;
  if ((key == 10 || key == 13) && page->mode == CATALOG_LINKS && count) {
    const BrowseLink *link = &page->result.links[*pos];
    const char *err =
        app_browse_page(app, link->kind, link->id, link->params, link->title);
    if (err)
      snprintf(app->notice, sizeof app->notice, "%s", err);
    return true;
  }
  return false;
}

void catalog_draw(App *app) {
  const CatalogPage *page = catalog_current(app);
  const Term *t = &app->term;
  if (!page)
    return;
  size_t pos = app->pos[CATALOG], count = catalog_count(app);
  term_line(t, 3);
  term_style(t, TERM_ACCENT);
  if (page->mode == CATALOG_ABOUT) {
    printf("  ABOUT   ");
    term_fit(t, page->result.subtitle, t->cols - 11);
    for (int i = 0; i < t->page; i++)
      term_line(t, i + 4);
    about_rows(app, true, pos);
    return;
  }
  int left = t->cols - 8;
  int section = t->cols >= 68 ? left / 4 : 0;
  int subtitle = t->cols >= 90 ? left / 4 : 0;
  int title = left - section - subtitle;
  printf("     ");
  term_field("TITLE", title);
  if (section)
    term_field("SECTION", section);
  if (subtitle)
    term_field("DETAILS", subtitle);
  size_t first = pos / (size_t)t->page * (size_t)t->page;
  for (int i = 0; i < t->page; i++) {
    term_line(t, i + 4);
    size_t k = first + (size_t)i;
    if (k >= count)
      continue;
    const BrowseLink *link = &page->result.links[k];
    term_style(t, k == pos ? TERM_SELECT : TERM_BOLD);
    printf(" %s%3zu ", k == pos ? (t->unicode ? "›" : ">") : " ", k + 1);
    term_fit(t, link->title, title - 1);
    putchar(' ');
    if (k != pos)
      term_style(t, TERM_DIM);
    if (section) {
      term_fit(t, link->section, section - 1);
      putchar(' ');
    }
    if (subtitle)
      term_fit(t, link->subtitle, subtitle);
    term_style(t, TERM_RESET);
  }
}
