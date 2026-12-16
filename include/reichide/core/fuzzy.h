/*
 * reichide/core/fuzzy.h — case-insensitive subsequence fuzzy scoring.
 *
 * Responsibility: rank short user queries (quick open paths, command palette)
 * against candidate strings. Matching is case-insensitive per Unicode
 * codepoint; query characters must appear in candidate order (not necessarily
 * adjacent). The score rewards consecutive runs, word/component boundaries
 * (start, path separators, '_', '-', '.', space), camelCase humps and matches
 * inside the basename, subtracts a small penalty for gaps and long candidates,
 * and adds a prefix/exact-stem bonus for basename matches.
 *
 * Threading: pure functions, no globals. Inputs must be valid UTF-8.
 * Ownership: no allocations are returned.
 */
#ifndef REICHIDE_CORE_FUZZY_H
#define REICHIDE_CORE_FUZZY_H

#include <glib.h>

/* Return a nonnegative match score (higher is better), or -1 when @query is
 * not a subsequence of @candidate or either input is invalid UTF-8. An empty
 * or NULL query matches everything with score 0. NULL candidate is treated as
 * the empty string. */
int rh_fuzzy_score(const char *query, const char *candidate);

#endif /* REICHIDE_CORE_FUZZY_H */
