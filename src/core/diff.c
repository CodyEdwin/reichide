/*
 * reichide/core/diff.c — LCS line diff.
 */
#include "reichide/core/diff.h"

#include <string.h>

void rh_diff_line_free(gpointer data) {
    RhDiffLine *line = data;
    if (line == NULL) {
        return;
    }
    g_free(line->text);
    g_free(line);
}

void rh_diff_free(GPtrArray *lines) {
    if (lines != NULL) {
        g_ptr_array_unref(lines);
    }
}

static GPtrArray *split_lines(const char *text) {
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    if (text == NULL || text[0] == '\0') {
        return lines;
    }
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        const char *end = nl != NULL ? nl : p + strlen(p);
        gsize len = (gsize)(end - p);
        if (len > 0 && p[len - 1] == '\r') {
            len--;
        }
        g_ptr_array_add(lines, g_strndup(p, len));
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    return lines;
}

static void add_diff_line(GPtrArray *out, RhDiffKind kind, const char *text,
                          int old_line, int new_line) {
    RhDiffLine *line = g_new0(RhDiffLine, 1);
    line->kind = kind;
    line->text = g_strdup(text != NULL ? text : "");
    line->old_line = old_line;
    line->new_line = new_line;
    g_ptr_array_add(out, line);
}

GPtrArray *rh_diff_lines(const char *old_text, const char *new_text) {
    GPtrArray *out = g_ptr_array_new_with_free_func(rh_diff_line_free);
    GPtrArray *a = split_lines(old_text);
    GPtrArray *b = split_lines(new_text);
    guint n = a->len;
    guint m = b->len;
    if ((n > 2000 || m > 2000) || (guint64)n * (guint64)m > 4000000ULL) {
        for (guint i = 0; i < n; i++) {
            add_diff_line(out, RH_DIFF_DELETE, g_ptr_array_index(a, i),
                          (int)i + 1, 0);
        }
        for (guint j = 0; j < m; j++) {
            add_diff_line(out, RH_DIFF_INSERT, g_ptr_array_index(b, j), 0,
                          (int)j + 1);
        }
        g_ptr_array_unref(a);
        g_ptr_array_unref(b);
        return out;
    }
    guint cols = m + 1;
    guint *lcs = g_new0(guint, (gsize)(n + 1) * cols);
    for (gint i = (gint)n - 1; i >= 0; i--) {
        const char *la = g_ptr_array_index(a, (guint)i);
        for (gint j = (gint)m - 1; j >= 0; j--) {
            const char *lb = g_ptr_array_index(b, (guint)j);
            guint idx = (guint)i * cols + (guint)j;
            if (g_strcmp0(la, lb) == 0) {
                lcs[idx] = lcs[(guint)(i + 1) * cols + (guint)(j + 1)] + 1;
            } else {
                guint down = lcs[(guint)(i + 1) * cols + (guint)j];
                guint right = lcs[(guint)i * cols + (guint)(j + 1)];
                lcs[idx] = down >= right ? down : right;
            }
        }
    }
    guint i = 0;
    guint j = 0;
    while (i < n && j < m) {
        const char *la = g_ptr_array_index(a, i);
        const char *lb = g_ptr_array_index(b, j);
        if (g_strcmp0(la, lb) == 0) {
            add_diff_line(out, RH_DIFF_EQUAL, la, (int)i + 1, (int)j + 1);
            i++;
            j++;
        } else if (lcs[(i + 1) * cols + j] >= lcs[i * cols + (j + 1)]) {
            add_diff_line(out, RH_DIFF_DELETE, la, (int)i + 1, 0);
            i++;
        } else {
            add_diff_line(out, RH_DIFF_INSERT, lb, 0, (int)j + 1);
            j++;
        }
    }
    while (i < n) {
        add_diff_line(out, RH_DIFF_DELETE, g_ptr_array_index(a, i),
                      (int)i + 1, 0);
        i++;
    }
    while (j < m) {
        add_diff_line(out, RH_DIFF_INSERT, g_ptr_array_index(b, j), 0,
                      (int)j + 1);
        j++;
    }
    g_free(lcs);
    g_ptr_array_unref(a);
    g_ptr_array_unref(b);
    return out;
}

void rh_diff_counts(const GPtrArray *lines, int *added, int *removed) {
    int add = 0;
    int rem = 0;
    if (lines != NULL) {
        for (guint i = 0; i < lines->len; i++) {
            const RhDiffLine *line = g_ptr_array_index(lines, i);
            if (line->kind == RH_DIFF_INSERT) {
                add++;
            } else if (line->kind == RH_DIFF_DELETE) {
                rem++;
            }
        }
    }
    if (added != NULL) {
        *added = add;
    }
    if (removed != NULL) {
        *removed = rem;
    }
}
