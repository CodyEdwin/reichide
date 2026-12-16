/*
 * reichide/core/word_completion.h — open-document identifier completion.
 *
 * Responsibility: collect unique Java/identifier words from a set of open
 * document texts and rank them against a typed prefix using core/fuzzy. Used
 * as an offline fallback when jdtls is starting/unavailable or for non-Java
 * files. Deterministic ordering (score descending, then prefix matches, then
 * case-insensitive lexicographic) makes it testable.
 */
#ifndef REICHIDE_CORE_WORD_COMPLETION_H
#define REICHIDE_CORE_WORD_COMPLETION_H

#include <glib.h>

typedef struct {
    char *word;   /* owned */
    int score;
} RhWordCandidate;

/* Allocate a GPtrArray of RhWordCandidate* sorted best-first. @prefix may be
 * NULL/empty to return the most frequent words. @max_results == 0 defaults to
 * 200. Caller frees with g_ptr_array_unref(). */
GPtrArray *rh_word_completions_collect(const char *const *texts,
                                       guint n_texts, const char *prefix,
                                       guint max_results);
/* Free an array returned by rh_word_completions_collect(). */
void rh_word_completions_free(GPtrArray *candidates);

/* Extract unique identifier words from @text into a GPtrArray of char*
 * (sorted alphabetically). Used by wizards and symbol heuristics; caller frees
 * with g_ptr_array_unref(). */
GPtrArray *rh_word_completions_from_text(const char *text);

#endif /* REICHIDE_CORE_WORD_COMPLETION_H */
