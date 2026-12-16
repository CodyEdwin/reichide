/*
 * reichide/core/tasks.c — task tag scanning.
 */
#include "reichide/core/tasks.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#include "reichide/core/util.h"
#include "reichide/core/workspace.h"

static const char *const DEFAULT_TAGS[] = {"TODO", "FIXME", "XXX", "HACK",
                                           "NOTE"};

void rh_task_marker_free(gpointer data) {
    RhTaskMarker *m = data;
    if (m == NULL) {
        return;
    }
    g_free(m->path);
    g_free(m->tag);
    g_free(m->message);
    g_free(m);
}

GPtrArray *rh_tasks_default_tags(void) {
    GPtrArray *tags = g_ptr_array_new_with_free_func(g_free);
    for (gsize i = 0; i < G_N_ELEMENTS(DEFAULT_TAGS); i++) {
        g_ptr_array_add(tags, g_strdup(DEFAULT_TAGS[i]));
    }
    return tags;
}

static gboolean is_ident_char(char c) {
    return g_ascii_isalnum(c) || c == '_';
}

static gboolean tag_matches_at(const char *p, const char *tag) {
    size_t n = strlen(tag);
    if (strncmp(p, tag, n) != 0) {
        return FALSE;
    }
    char after = p[n];
    if (after == '\0' || after == ':' || after == ' ' || after == '\t' ||
        after == '-' || after == '\r' || after == '\n' || after == ')' ||
        after == ']' || after == '.' || after == ',' || after == '*' ||
        after == '/') {
        return TRUE;
    }
    return !is_ident_char(after);
}

GPtrArray *rh_tasks_scan_text(const char *text, const char *path) {
    GPtrArray *out = g_ptr_array_new_with_free_func(rh_task_marker_free);
    if (text == NULL) {
        return out;
    }
    int line = 1;
    const char *line_start = text;
    const char *p = text;
    while (*p != '\0') {
        if (*p == '\n') {
            line++;
            p++;
            line_start = p;
            continue;
        }
        gboolean boundary = p == text || !is_ident_char(p[-1]);
        if (boundary) {
            for (gsize t = 0; t < G_N_ELEMENTS(DEFAULT_TAGS); t++) {
                const char *tag = DEFAULT_TAGS[t];
                if (tag_matches_at(p, tag)) {
                    /* Avoid matching XML/HTML tags or plain identifiers that
                     * continue with alnum; tag_matches_at handles those. */
                    const char *msg = p + strlen(tag);
                    if (*msg == ':') {
                        msg++;
                    }
                    while (*msg == ' ' || *msg == '\t') {
                        msg++;
                    }
                    const char *msg_end = msg;
                    while (*msg_end != '\0' && *msg_end != '\n' &&
                           *msg_end != '\r') {
                        msg_end++;
                    }
                    while (msg_end > msg &&
                           (msg_end[-1] == ' ' || msg_end[-1] == '\t' ||
                            msg_end[-1] == '*' || msg_end[-1] == '/')) {
                        msg_end--;
                    }
                    RhTaskMarker *m = g_new0(RhTaskMarker, 1);
                    m->path = g_strdup(path != NULL ? path : "");
                    m->tag = g_strdup(tag);
                    m->message = g_strndup(msg, (gsize)(msg_end - msg));
                    m->line = line;
                    m->column = (int)g_utf8_pointer_to_offset(line_start, p) + 1;
                    g_ptr_array_add(out, m);
                    p += strlen(tag);
                    goto next_char;
                }
            }
        }
        p++;
    next_char:;
    }
    return out;
}

static gboolean looks_binary(const char *data, gsize len) {
    gsize n = MIN(len, 4096u);
    for (gsize i = 0; i < n; i++) {
        if (data[i] == '\0') {
            return TRUE;
        }
    }
    return FALSE;
}

typedef struct {
    GPtrArray *markers;
    gboolean include_hidden;
    guint max_results;
    guint seen;
} TaskScan;

static void scan_file(TaskScan *scan, const char *path) {
    if (scan->markers->len >= scan->max_results) {
        return;
    }
    GStatBuf st;
    if (g_stat(path, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size > 1024 * 1024) {
        return;
    }
    char *content = NULL;
    gsize len = 0;
    GError *error = NULL;
    if (!rh_read_file(path, &content, &len, &error)) {
        g_clear_error(&error);
        return;
    }
    if (looks_binary(content, len) || !g_utf8_validate(content, (gssize)len,
                                                      NULL)) {
        g_free(content);
        return;
    }
    GPtrArray *found = rh_tasks_scan_text(content, path);
    for (guint i = 0; i < found->len &&
                     scan->markers->len < scan->max_results; i++) {
        RhTaskMarker *m = g_ptr_array_index(found, i);
        g_ptr_array_steal_index(found, i);
        g_ptr_array_add(scan->markers, m);
        i--;
    }
    g_ptr_array_unref(found);
    g_free(content);
}

static void scan_dir(TaskScan *scan, const char *dir) {
    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle == NULL) {
        return;
    }
    const char *name = NULL;
    while (scan->markers->len < scan->max_results &&
           (name = g_dir_read_name(handle)) != NULL) {
        if (name[0] == '.' && !scan->include_hidden) {
            continue;
        }
        char *child = g_build_filename(dir, name, NULL);
        GStatBuf st;
        if (g_lstat(child, &st) != 0) {
            g_free(child);
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            g_free(child);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!rh_workspace_is_ignored_dir(name)) {
                scan_dir(scan, child);
            }
        } else if (S_ISREG(st.st_mode)) {
            scan_file(scan, child);
        }
        g_free(child);
    }
    g_dir_close(handle);
}

GPtrArray *rh_tasks_scan_root(const char *root, gboolean include_hidden,
                              guint max_results, GError **error) {
    if (root == NULL || root[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Project path is required");
        return NULL;
    }
    char *canonical = g_canonicalize_filename(root, NULL);
    if (!g_file_test(canonical, G_FILE_TEST_IS_DIR)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "Project directory not found: %s", canonical);
        g_free(canonical);
        return NULL;
    }
    TaskScan scan = {
        .markers = g_ptr_array_new_with_free_func(rh_task_marker_free),
        .include_hidden = include_hidden,
        .max_results = max_results == 0 ? 2000 : max_results,
    };
    scan_dir(&scan, canonical);
    g_free(canonical);
    return scan.markers;
}
