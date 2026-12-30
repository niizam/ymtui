#ifndef YMTUI_ROMAN_H
#define YMTUI_ROMAN_H
#include <stdbool.h>
#include <stddef.h>

#define ROMAN_URL_LIMIT 6000

bool roman_has_cjk(const char *text, size_t length);
// Concatenates every sentences[].src_translit. Returns NULL if there is none.
char *parse_roman(const char *data);
/* Fills outputs[0..count) by splitting the transliteration at separator.
   Entries already in outputs receive the additional text after a space. */
bool roman_map(const char *data, const char *separator, const size_t *lines,
               size_t count, char **outputs);

// fetch returns a heap response, or NULL with error set.
typedef char *(*RomanFetch)(const char *url, char error[160]);
char *romanize_with(const char *lyrics, char error[160], RomanFetch fetch);

bool roman_start(const char *lyrics);
void roman_cancel(void);
bool roman_pending(void);
// Returns true once when a request finishes.
bool roman_poll(char **result, char error[160]);
#endif
