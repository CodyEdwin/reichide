/*
 * reichide/core/history.c — capped local file history snapshots.
 */
#include "reichide/core/history.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#define HISTORY_MAX_SNAPSHOTS 30

char *rh_history_directory(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, canonical,
                                                -1);
    char *dir = g_build_filename(g_get_user_cache_dir(), "reichide", "history",
                                 hash, NULL);
    g_free(canonical);
    g_free(hash);
    return dir;
}

static gint compare_snapshot_names(gconstpointer a, gconstpointer b) {
    const char *na = *(const char *const *)a;
    const char *nb = *(const char *const *)b;
    /* Names begin with a zero-padded timestamp; lexicographic descending. */
    return g_strcmp0(nb, na);
}

static GPtrArray *list_names(const char *dir) {
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle == NULL) {
        return names;
    }
    const char *name = NULL;
    while ((name = g_dir_read_name(handle)) != NULL) {
        if (g_str_has_suffix(name, ".snapshot")) {
            g_ptr_array_add(names, g_strdup(name));
        }
    }
    g_dir_close(handle);
    g_ptr_array_sort(names, compare_snapshot_names);
    return names;
}

static void prune_history(const char *dir) {
    GPtrArray *names = list_names(dir);
    for (guint i = HISTORY_MAX_SNAPSHOTS; i < names->len; i++) {
        char *full = g_build_filename(dir, g_ptr_array_index(names, i), NULL);
        g_unlink(full);
        g_free(full);
    }
    g_ptr_array_unref(names);
}

gboolean rh_history_save(const char *path, const char *content,
                         gint64 timestamp_us, char **out_snapshot,
                         GError **error) {
    if (path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "File path is required");
        return FALSE;
    }
    char *dir = rh_history_directory(path);
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot create history directory: %s", dir);
        g_free(dir);
        return FALSE;
    }
    gint64 ts = timestamp_us != 0 ? timestamp_us : g_get_real_time();
    char *name = g_strdup_printf("%020" G_GINT64_FORMAT ".snapshot", ts);
    char *full = g_build_filename(dir, name, NULL);
    g_free(name);
    gboolean ok = g_file_set_contents(full, content != NULL ? content : "",
                                      -1, error);
    if (ok) {
        prune_history(dir);
        if (out_snapshot != NULL) {
            *out_snapshot = g_strdup(full);
        }
    }
    g_free(full);
    g_free(dir);
    return ok;
}

GPtrArray *rh_history_list(const char *path) {
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    if (path == NULL) {
        return out;
    }
    char *dir = rh_history_directory(path);
    GPtrArray *names = list_names(dir);
    for (guint i = 0; i < names->len; i++) {
        g_ptr_array_add(out, g_build_filename(dir, g_ptr_array_index(names, i),
                                              NULL));
    }
    g_ptr_array_unref(names);
    g_free(dir);
    return out;
}

char *rh_history_read(const char *snapshot_path, GError **error) {
    if (snapshot_path == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Snapshot path is required");
        return NULL;
    }
    char *content = NULL;
    gsize len = 0;
    if (!g_file_get_contents(snapshot_path, &content, &len, error)) {
        return NULL;
    }
    return content;
}

gboolean rh_history_clear(const char *path, GError **error) {
    (void)error;
    if (path == NULL) {
        return TRUE;
    }
    char *dir = rh_history_directory(path);
    GPtrArray *names = list_names(dir);
    for (guint i = 0; i < names->len; i++) {
        char *full = g_build_filename(dir, g_ptr_array_index(names, i), NULL);
        g_unlink(full);
        g_free(full);
    }
    g_ptr_array_unref(names);
    g_free(dir);
    return TRUE;
}
