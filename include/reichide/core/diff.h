/*
 * reichide/core/diff.h — line-based text diff for compare views.
 *
 * Responsibility: compute a deterministic line diff (LCS edit script) between
 * two UTF-8 texts, with 1-based old/new line numbers for display in the
 * Compare editor and local-history previews.
 */
#ifndef REICHIDE_CORE_DIFF_H
#define REICHIDE_CORE_DIFF_H

#include <glib.h>

typedef enum {
    RH_DIFF_EQUAL = 0,
    RH_DIFF_DELETE,
    RH_DIFF_INSERT,
} RhDiffKind;

typedef struct {
    RhDiffKind kind;
    char *text;   /* owned line text without newline */
    int old_line; /* 1-based, 0 for inserted lines */
    int new_line; /* 1-based, 0 for deleted lines */
} RhDiffLine;

void rh_diff_line_free(gpointer data);
void rh_diff_free(GPtrArray *lines); /* GPtrArray of RhDiffLine* */

/* Diff @old_text against @new_text. NULL texts are treated as "". */
GPtrArray *rh_diff_lines(const char *old_text, const char *new_text);

/* Count added/removed lines; outputs may be NULL. */
void rh_diff_counts(const GPtrArray *lines, int *added, int *removed);

#endif /* REICHIDE_CORE_DIFF_H */
