#ifndef YMTUI_CATALOG_H
#define YMTUI_CATALOG_H

#include "browse.h"
#include "views.h"

#define CATALOG_HISTORY 8

struct App;
enum CatalogMode { CATALOG_TRACKS, CATALOG_LINKS, CATALOG_ABOUT };

typedef struct {
  BrowseResult result;
  enum BrowseKind kind;
  enum CatalogMode mode;
  size_t position[3];
} CatalogPage;

typedef struct {
  CatalogPage pages[CATALOG_HISTORY];
  size_t depth;
  enum View back;
} Catalog;

CatalogPage *catalog_page(struct App *app);
const CatalogPage *catalog_current(const struct App *app);
void catalog_free(Catalog *catalog);
void catalog_accept(struct App *app, BrowseResult *result, enum BrowseKind kind,
                    const char *fallback);
bool catalog_key(struct App *app, int key);
size_t catalog_count(const struct App *app);
void catalog_draw(struct App *app);
const char *catalog_mode_name(enum CatalogMode mode);
const char *catalog_kind_name(enum BrowseKind kind);

#endif
