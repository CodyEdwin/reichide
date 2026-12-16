/*
 * reichide/core/multicursor.h — pure multi-cursor edit planning.
 *
 * Responsibility: given UTF-8 text and sorted unique cursor character
 * offsets, compute the new text and cursor positions after inserting text,
 * deleting the character before each cursor (backspace), or deleting the
 * character at each cursor (delete). Overlapping/adjacent cursors are
 * handled by unioning deleted character ranges. All positions are Unicode
 * codepoint offsets (matching GtkTextBuffer offsets).
 */
#ifndef REICHIDE_CORE_MULTICURSOR_H
#define REICHIDE_CORE_MULTICURSOR_H

#include <glib.h>

/* Insert @insert at every cursor. @positions must be sorted ascending and
 * unique (n >= 1). @out_positions has @n entries and receives the post-edit
 * caret positions. Returns a newly allocated text. */
char *rh_multicursor_insert(const char *text, const int *positions, guint n,
                            const char *insert, int *out_positions);

/* Delete the character before each cursor (backspace). Cursors at offset 0
 * do nothing. Returns newly allocated text. */
char *rh_multicursor_backspace(const char *text, const int *positions,
                               guint n, int *out_positions);

/* Delete the character at each cursor (delete key). */
char *rh_multicursor_delete(const char *text, const int *positions, guint n,
                            int *out_positions);

#endif /* REICHIDE_CORE_MULTICURSOR_H */
