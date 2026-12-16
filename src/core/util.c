/*
 * reichide/core/util.c — implementation of path, I/O and string helpers.
 *
 * Design notes:
 *  - All writes go through rh_write_file_atomic() so a crash or full disk can
 *    never truncate settings or source files.
 *  - XDG resolution reads the environment directly (instead of GLib's cached
 *    helpers) so tests can point HOME/XDG_* at temporary directories.
 */
#include "reichide/core/util.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

char *rh_strdup_trim(const char *s) {
    if (s == NULL) {
        return NULL;
    }
    const char *start = s;
    while (*start != '\0' && g_ascii_isspace(*start)) {
        start++;
    }
    const char *end = s + strlen(s);
    while (end > start && g_ascii_isspace(end[-1])) {
        end--;
    }
    return g_strndup(start, (gsize)(end - start));
}

char *rh_xdg_dir(const char *env_var, const char *fallback,
                 const char *subdir) {
    const char *base = g_getenv(env_var);
    char *root = NULL;
    if (base != NULL && base[0] != '\0' && g_path_is_absolute(base)) {
        root = g_strdup(base);
    } else {
        const char *home = g_getenv("HOME");
        if (home == NULL || home[0] == '\0') {
            home = g_get_home_dir();
        }
        root = g_build_filename(home, fallback, NULL);
    }
    char *result = g_build_filename(root, subdir, NULL);
    g_free(root);
    return result;
}

char *rh_config_dir(void) {
    return rh_xdg_dir("XDG_CONFIG_HOME", ".config", "reichide");
}

char *rh_data_dir(void) {
    return rh_xdg_dir("XDG_DATA_HOME", ".local/share", "reichide");
}

char *rh_cache_dir(void) {
    return rh_xdg_dir("XDG_CACHE_HOME", ".cache", "reichide");
}

char *rh_default_workspace_dir(void) {
    const char *home = g_getenv("HOME");
    if (home == NULL || home[0] == '\0') {
        home = g_get_home_dir();
    }
    char *path = g_build_filename(home, "reichide-workspace", NULL);
    char *canonical = g_canonicalize_filename(path, NULL);
    g_free(path);
    return canonical;
}

gboolean rh_ensure_default_workspace_dir(char **out_path, GError **error) {
    if (out_path != NULL) {
        *out_path = NULL;
    }
    char *path = rh_default_workspace_dir();
    if (g_mkdir_with_parents(path, 0755) != 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create default workspace %s: %s", path,
                    g_strerror(saved));
        g_free(path);
        return FALSE;
    }
    if (out_path != NULL) {
        *out_path = path;
    } else {
        g_free(path);
    }
    return TRUE;
}

char *rh_path_join(const char *base, const char *name) {
    if (base == NULL || base[0] == '\0') {
        return g_strdup(name != NULL ? name : "");
    }
    if (name == NULL || name[0] == '\0') {
        return g_strdup(base);
    }
    if (g_path_is_absolute(name)) {
        return g_strdup(name);
    }
    if (base[strlen(base) - 1] == G_DIR_SEPARATOR) {
        return g_strconcat(base, name, NULL);
    }
    return g_strconcat(base, G_DIR_SEPARATOR_S, name, NULL);
}

char *rh_path_dirname(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return g_strdup(".");
    }
    const char *last = strrchr(path, G_DIR_SEPARATOR);
    if (last == NULL) {
        return g_strdup(".");
    }
    if (last == path) {
        return g_strdup(G_DIR_SEPARATOR_S);
    }
    return g_strndup(path, (gsize)(last - path));
}

const char *rh_path_basename(const char *path) {
    if (path == NULL) {
        return "";
    }
    const char *last = strrchr(path, G_DIR_SEPARATOR);
    return last != NULL ? last + 1 : path;
}

gboolean rh_read_file(const char *path, char **out_data, gsize *out_len,
                      GError **error) {
    g_return_val_if_fail(path != NULL, FALSE);
    g_return_val_if_fail(out_data != NULL, FALSE);
    char *contents = NULL;
    gsize length = 0;
    if (!g_file_get_contents(path, &contents, &length, error)) {
        return FALSE;
    }
    *out_data = contents;
    if (out_len != NULL) {
        *out_len = length;
    }
    return TRUE;
}

gboolean rh_ensure_parent_dir(const char *path, GError **error) {
    char *dir = rh_path_dirname(path);
    gboolean ok = TRUE;
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int saved = errno;
        ok = FALSE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create directory %s: %s", dir,
                    g_strerror(saved));
    }
    g_free(dir);
    return ok;
}

/* Write every byte or fail; short writes and EINTR are handled explicitly
 * because settings/crashes must never leave a half-written file. */
static gboolean write_all(int fd, const char *data, gsize len,
                          GError **error) {
    gsize offset = 0;
    while (offset < len) {
        ssize_t n = write(fd, data + offset, len - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            int saved = errno;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                        "Write failed: %s", g_strerror(saved));
            return FALSE;
        }
        offset += (gsize)n;
    }
    return TRUE;
}

gboolean rh_write_file_atomic(const char *path, const char *data, gsize len,
                              GError **error) {
    g_return_val_if_fail(path != NULL, FALSE);
    g_return_val_if_fail(data != NULL || len == 0, FALSE);
    if (!rh_ensure_parent_dir(path, error)) {
        return FALSE;
    }
    char *tmpl = g_strdup_printf("%s.XXXXXX", path);
    int fd = g_mkstemp(tmpl);
    if (fd < 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot create temporary file for %s: %s", path,
                    g_strerror(saved));
        g_free(tmpl);
        return FALSE;
    }
    gboolean ok = TRUE;
    if (fchmod(fd, 0644) != 0) {
        int saved = errno;
        ok = FALSE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot set permissions on %s: %s", tmpl, g_strerror(saved));
    }
    if (ok && !write_all(fd, data != NULL ? data : "", len, error)) {
        ok = FALSE;
    }
    if (ok && fsync(fd) != 0) {
        int saved = errno;
        ok = FALSE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot flush %s: %s", tmpl, g_strerror(saved));
    }
    if (close(fd) != 0 && ok) {
        int saved = errno;
        ok = FALSE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot close %s: %s", tmpl, g_strerror(saved));
    }
    if (ok && g_rename(tmpl, path) != 0) {
        int saved = errno;
        ok = FALSE;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "Cannot replace %s: %s", path, g_strerror(saved));
    }
    if (!ok) {
        g_unlink(tmpl);
    }
    g_free(tmpl);
    return ok;
}

gboolean rh_file_looks_binary(const char *data, gsize len) {
    if (data == NULL) {
        return FALSE;
    }
    return memchr(data, '\0', len) != NULL;
}
