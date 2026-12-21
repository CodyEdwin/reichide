/*
 * reichide/core/textpatch.h — apply LSP-style positional text edits.
 *
 * Responsibility: pure, deterministic application of a set of non-overlapping
 * edits described by 0-based line numbers and UTF-16 code-unit columns
 * (matching LSP ranges) to an in-memory UTF-8 document. Used for refactoring
 * previews and workspace-edit validation without GTK or json-glib.
 *
 * Threading: pure functions; caller owns the input strings and receives a
 * newly allocated result string via *@out_text (free with g_free()).
 */
#ifndef REICHIDE_CORE_TEXTPATCH_H
#define REICHIDE_CORE_TEXTPATCH_H

#include <glib.h>

typedef struct {
    int start_line;      /* 0-based line */
    int start_character; /* 0-based UTF-16 code units */
    int end_line;
    int end_character;
    const char *new_text; /* borrowed, may be NULL/"" for deletion */
} RhTextPatch;

/* Apply @n_patches to @text. Returns FALSE and fills @error when a position
 * is out of range, a range is reversed, patches overlap, or @out_text is
 * NULL. On success *@out_text is a newly allocated string (even when
 * @n_patches is 0). Edits are applied atomically: on failure *@out_text is
 * set to NULL. */
gboolean rh_text_apply_patches(const char *text, const RhTextPatch *patches,
                               guint n_patches, char **out_text,
                               GError **error);

#endif /* REICHIDE_CORE_TEXTPATCH_H */
