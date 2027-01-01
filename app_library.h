#ifndef YMTUI_APP_LIBRARY_H
#define YMTUI_APP_LIBRARY_H
#include "browse.h"
struct App;
void app_library_init(struct App *);
void app_library_publish_browse(struct App *, BrowseResult *);
const char *app_library_model_error(const char *);
#endif
