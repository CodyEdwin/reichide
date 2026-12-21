/*
 * reichide/core/textpatch.c — apply LSP-style positional edits to UTF-8 text.
 */
#include "reichide/core/textpatch.h"

#include <gio/gio.h>
#include <string.h>

typedef struct {
    gsize start;
    gsize end;
    guint order;
    const char *text;
} Span;

static gboolean line_bounds(const char *text, gsize len, int line,
                            gsize *out_start, gsize *out_end,
                            GError **error) {
    if (line < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Negative line number %d", line);
        return FALSE;
    }
    gsize pos = 0;
    for (int current = 0; current < line; current++) {
        const char *nl = pos <= len
            ? memchr(text + pos, '\n', len - pos) : NULL;
        if (nl == NULL) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Line %d is out of range", line);
            return FALSE;
        }
        pos = (gsize)(nl - text) + 1;
    }
    gsize end = pos;
    while (end < len && text[end] != '\n' && text[end] != '\r') {
        end++;
    }
    *out_start = pos;
    *out_end = end;
    return TRUE;
}

static gboolean position_offset(const char *text, gsize len, int line,
                                int character, gsize *out_offset,
                                GError **error) {
    if (character < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Negative column %d", character);
        return FALSE;
    }
    gsize start = 0;
    gsize end = 0;
    if (!line_bounds(text, len, line, &start, &end, error)) {
        return FALSE;
    }
    gsize pos = start;
    gint64 units = 0;
    while (pos < end && units < character) {
        gunichar ch = g_utf8_get_char_validated(text + pos, (gssize)(end - pos));
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Invalid UTF-8 near line %d", line);
            return FALSE;
        }
        gint64 width = ch > 0xFFFF ? 2 : 1;
        if (units + width > character) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Column %d splits a UTF-16 surrogate pair on line %d",
                        character, line);
            return FALSE;
        }
        units += width;
        pos = (gsize)(g_utf8_next_char(text + pos) - text);
    }
    if (units != character) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Column %d is past the end of line %d", character, line);
        return FALSE;
    }
    *out_offset = pos;
    return TRUE;
}

static gint compare_spans(gconstpointer a, gconstpointer b) {
    const Span *left = a;
    const Span *right = b;
    if (left->start != right->start) {
        return left->start < right->start ? -1 : 1;
    }
    if (left->end != right->end) {
        return left->end < right->end ? -1 : 1;
    }
    return left->order < right->order ? -1
         : left->order > right->order ? 1 : 0;
}

gboolean rh_text_apply_patches(const char *text, const RhTextPatch *patches,
                               guint n_patches, char **out_text,
                               GError **error) {
    if (out_text == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing output text pointer");
        return FALSE;
    }
    *out_text = NULL;
    const char *source = text != NULL ? text : "";
    if (n_patches > 0 && patches == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing patches");
        return FALSE;
    }
    gsize len = strlen(source);
    GArray *spans = g_array_new(FALSE, FALSE, sizeof(Span));
    for (guint i = 0; i < n_patches; i++) {
        const RhTextPatch *patch = &patches[i];
        gsize start = 0;
        gsize end = 0;
        if (!position_offset(source, len, patch->start_line,
                             patch->start_character, &start, error) ||
            !position_offset(source, len, patch->end_line,
                             patch->end_character, &end, error)) {
            g_array_free(spans, TRUE);
            return FALSE;
        }
        if (end < start) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Patch range end precedes start");
            g_array_free(spans, TRUE);
            return FALSE;
        }
        Span span = {
            .start = start,
            .end = end,
            .order = i,
            .text = patch->new_text != NULL ? patch->new_text : "",
        };
        g_array_append_val(spans, span);
    }
    g_array_sort(spans, compare_spans);
    for (guint i = 1; i < spans->len; i++) {
        Span *previous = &g_array_index(spans, Span, i - 1);
        Span *current = &g_array_index(spans, Span, i);
        if (current->start < previous->end) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Overlapping edits are not supported");
            g_array_free(spans, TRUE);
            return FALSE;
        }
    }
    GString *result = g_string_new_len(source, (gssize)len);
    for (guint i = spans->len; i > 0; i--) {
        Span *span = &g_array_index(spans, Span, i - 1);
        g_string_erase(result, (gssize)span->start,
                       (gssize)(span->end - span->start));
        g_string_insert(result, (gssize)span->start, span->text);
    }
    g_array_free(spans, TRUE);
    *out_text = g_string_free(result, FALSE);
    return TRUE;
}
