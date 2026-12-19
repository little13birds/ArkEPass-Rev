#ifndef SONIX_SEARCH_KEY_H
#define SONIX_SEARCH_KEY_H

#include "search_dict.h"

/* Compiles a multi-language token-lattice key using external dictionaries when
 * available, falling back to the built-in multi-reading CJK table. */
char *sonix_search_compile(sonix_dicts_t *dicts, const char *text);

/* Built-in-only wrapper retained for standalone benchmarks/tests. */
char *sonix_search_key(const char *text);

/* Returns 0 = no match, 1 = initials, 2 = ASCII substring, 3 = full/prefix hit. */
int sonix_search_score(const char *compiled, const char *query);
int sonix_search_match(const char *compiled, const char *query);

#endif
