/*
 * reichide/core/textedit.h — pure line/selection text operations for the editor.
 *
 * Responsibility: implement comment toggle, duplicate lines, move lines and
 * line indent/outdent on an in-memory UTF-8 buffer plus a selection range.
 * All offsets are Unicode codepoint ("character") offsets, matching
 * GtkTextBuffer API used by the editor; newlines are '\n' (CR before newline
 * is preserved as part of the line text). A selection ending exactly at the
 * start of a line includes the previous line but not the following line.
 *
 * Threading: pure functions, no globals. Each call returns a newly allocated
 * text buffer (caller frees result.text with g_free); selection fields are
 * clamped and ordered. Invalid/NULL inputs return a safe copy of "" or text.
 */
#ifndef REICHIDE_CORE_TEXTEDIT_H
#define REICHIDE_CORE_TEXTEDIT_H

#include <glib.h>

typedef struct {
    char *text;          /* newly allocated result */
    int sel_start;       /* char offsets into text, sel_start <= sel_end */
    int sel_end;
} RhTextEditResult;

/* Toggle line comments using @prefix (e.g. "//" or "#"). Only lines that
 * contain non-whitespace are modified; blank lines keep their whitespace.
 * If every such line is already commented, the prefix and one optional
 * following space are removed; otherwise prefix + " " is inserted after the
 * line's leading indentation. */
RhTextEditResult rh_text_toggle_comment(const char *text, int sel_start,
                                        int sel_end, const char *prefix);

/* Duplicate the lines touched by the selection and move the selection to the
 * duplicated block (same columns). */
RhTextEditResult rh_text_duplicate_lines(const char *text, int sel_start,
                                         int sel_end);

/* Move the selected lines one line up (direction -1) or down (+1), preserving
 * columns. No-op at the first/last line or for other directions. */
RhTextEditResult rh_text_move_lines(const char *text, int sel_start,
                                    int sel_end, int direction);

/* Indent every touched line with @indent, or outdent by removing one leading
 * tab or up to one @indent worth of leading spaces. Selection columns follow
 * the edited lines. */
RhTextEditResult rh_text_indent_lines(const char *text, int sel_start,
                                      int sel_end, const char *indent,
                                      gboolean outdent);

#endif /* REICHIDE_CORE_TEXTEDIT_H */
