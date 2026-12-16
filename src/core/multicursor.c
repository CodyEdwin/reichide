/*
 * reichide/core/multicursor.c — multi-cursor text edit planning.
 */
#include "reichide/core/multicursor.h"

#include <string.h>

static glong text_chars(const char *text) {
    return g_utf8_strlen(text != NULL ? text : "", -1);
}

char *rh_multicursor_insert(const char *text, const int *positions, guint n,
                            const char *insert, int *out_positions) {
    const char *src = text != NULL ? text : "";
    const char *ins = insert != NULL ? insert : "";
    int ins_chars = (int)g_utf8_strlen(ins, -1);
    glong total = text_chars(src);
    int *pos = g_new(int, n > 0 ? n : 1);
    for (guint i = 0; i < n; i++) {
        pos[i] = MAX(0, MIN(positions[i], (int)total));
    }
    GString *out = g_string_new(NULL);
    guint pi = 0;
    int out_chars = 0;
    const char *p = src;
    for (int i = 0; i <= total; i++) {
        while (pi < n && pos[pi] == i) {
            g_string_append(out, ins);
            out_chars += ins_chars;
            if (out_positions != NULL) {
                out_positions[pi] = out_chars;
            }
            pi++;
        }
        if (i < total) {
            const char *next = g_utf8_next_char(p);
            g_string_append_len(out, p, (gssize)(next - p));
            out_chars++;
            p = next;
        }
    }
    g_free(pos);
    return g_string_free(out, FALSE);
}

static char *multicursor_delete(const char *text, const int *positions,
                                guint n, gboolean forward,
                                int *out_positions) {
    const char *src = text != NULL ? text : "";
    glong total = text_chars(src);
    int *pos = g_new(int, n > 0 ? n : 1);
    gboolean *del = g_new0(gboolean, (gsize)total + 1);
    for (guint i = 0; i < n; i++) {
        pos[i] = MAX(0, MIN(positions[i], (int)total));
        int idx = forward ? pos[i] : pos[i] - 1;
        if (idx >= 0 && idx < total) {
            del[idx] = TRUE;
        }
    }
    int *kept_before = g_new0(int, (gsize)total + 1);
    GString *out = g_string_new(NULL);
    const char *p = src;
    int kept = 0;
    for (int i = 0; i < total; i++) {
        kept_before[i] = kept;
        const char *next = g_utf8_next_char(p);
        if (!del[i]) {
            g_string_append_len(out, p, (gssize)(next - p));
            kept++;
        }
        p = next;
    }
    kept_before[total] = kept;
    if (out_positions != NULL) {
        for (guint i = 0; i < n; i++) {
            out_positions[i] = kept_before[pos[i]];
        }
    }
    g_free(kept_before);
    g_free(del);
    g_free(pos);
    return g_string_free(out, FALSE);
}

char *rh_multicursor_backspace(const char *text, const int *positions,
                               guint n, int *out_positions) {
    return multicursor_delete(text, positions, n, FALSE, out_positions);
}

char *rh_multicursor_delete(const char *text, const int *positions, guint n,
                            int *out_positions) {
    return multicursor_delete(text, positions, n, TRUE, out_positions);
}
