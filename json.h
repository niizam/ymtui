#ifndef YMTUI_JSON_H
#define YMTUI_JSON_H
#include <stdbool.h>
#include <stddef.h>
typedef struct Json Json;
typedef struct {
  Json *root;
  char *strings;
} JsonDoc;

JsonDoc json_parse(const char *data);
void json_free(JsonDoc *doc);
Json *get(Json *object, const char *key);
Json *at(Json *array, size_t index);
bool is_array(Json *value);
size_t length(Json *array);
const char *str(Json *object, const char *key);
long long json_integer(Json *object, const char *key);
bool json_integer_checked(Json *object, const char *key, long long *out);
// Returns a heap string including the surrounding quotes.
char *json_quote(const char *s);
#endif
