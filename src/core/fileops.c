/*
 * reichide/core/fileops.c — validated filesystem mutations for the IDE tree.
 */
#include "reichide/core/fileops.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void set_errno_error(GError **error, int saved_errno,
                            const char *action, const char *path) {
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved_errno),
                "%s %s: %s", action, path != NULL ? path : "",
                g_strerror(saved_errno));
}

gboolean rh_fileops_validate_name(const char *name, GError **error) {
    if (name == NULL || name[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Name is required");
        return FALSE;
    }
    if (g_strcmp0(name, ".") == 0 || g_strcmp0(name, "..") == 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Name cannot be '.' or '..'");
        return FALSE;
    }
    if (!g_utf8_validate(name, -1, NULL)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Name must be valid UTF-8");
        return FALSE;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0';
         p++) {
        if (*p == '/' || *p == '\\') {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Name cannot contain path separators");
            return FALSE;
        }
        if (*p < 0x20 || *p == 0x7f) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "Name cannot contain control characters");
            return FALSE;
        }
    }
    return TRUE;
}

gboolean rh_fileops_path_within(const char *root, const char *path) {
    if (root == NULL || path == NULL || root[0] == '\0' || path[0] == '\0') {
        return FALSE;
    }
    char *clean_root = g_canonicalize_filename(root, NULL);
    char *clean_path = g_canonicalize_filename(path, NULL);
    size_t root_len = strlen(clean_root);
    gboolean inside = FALSE;
    if (g_strcmp0(clean_root, clean_path) == 0) {
        inside = TRUE;
    } else if (root_len == 1 && clean_root[0] == '/') {
        inside = clean_path[0] == '/';
    } else if (strncmp(clean_path, clean_root, root_len) == 0 &&
               clean_path[root_len] == '/') {
        inside = TRUE;
    }
    g_free(clean_root);
    g_free(clean_path);
    return inside;
}

gboolean rh_fileops_create_file(const char *path, GError **error) {
    if (path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "File path is required");
        return FALSE;
    }
    int fd = g_open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        set_errno_error(error, errno, "Cannot create file", path);
        return FALSE;
    }
    if (close(fd) != 0) {
        int saved = errno;
        set_errno_error(error, saved, "Cannot close new file", path);
        return FALSE;
    }
    return TRUE;
}

gboolean rh_fileops_create_dir(const char *path, GError **error) {
    if (path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Folder path is required");
        return FALSE;
    }
    if (g_mkdir(path, 0755) != 0) {
        set_errno_error(error, errno, "Cannot create folder", path);
        return FALSE;
    }
    return TRUE;
}

gboolean rh_fileops_rename(const char *old_path, const char *new_path,
                           GError **error) {
    if (old_path == NULL || old_path[0] == '\0' || new_path == NULL ||
        new_path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Source and destination paths are required");
        return FALSE;
    }
    if (strcmp(old_path, new_path) == 0) {
        return TRUE;
    }
    struct stat st;
    if (g_lstat(old_path, &st) != 0) {
        set_errno_error(error, errno, "Cannot rename", old_path);
        return FALSE;
    }
    struct stat destination;
    if (g_lstat(new_path, &destination) == 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS,
                    "Destination already exists: %s", new_path);
        return FALSE;
    }
    if (errno != ENOENT) {
        set_errno_error(error, errno, "Cannot inspect destination",
                        new_path);
        return FALSE;
    }
    if (g_rename(old_path, new_path) != 0) {
        set_errno_error(error, errno, "Cannot rename", old_path);
        return FALSE;
    }
    return TRUE;
}

static gboolean delete_inner(const char *path, gboolean top_level,
                             GError **error) {
    struct stat st;
    if (g_lstat(path, &st) != 0) {
        if (errno == ENOENT && !top_level) {
            return TRUE;
        }
        set_errno_error(error, errno, "Cannot delete", path);
        return FALSE;
    }
    if (S_ISDIR(st.st_mode)) {
        GError *open_error = NULL;
        GDir *dir = g_dir_open(path, 0, &open_error);
        if (dir == NULL) {
            g_propagate_prefixed_error(error, open_error,
                                       "Cannot open folder for deletion: ");
            return FALSE;
        }
        gboolean ok = TRUE;
        const char *name;
        GError *child_error = NULL;
        while ((name = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, name, NULL);
            if (!delete_inner(child, FALSE, &child_error)) {
                g_free(child);
                ok = FALSE;
                break;
            }
            g_free(child);
        }
        g_dir_close(dir);
        if (!ok) {
            g_propagate_error(error, child_error);
            return FALSE;
        }
        if (g_rmdir(path) != 0) {
            set_errno_error(error, errno, "Cannot remove folder", path);
            return FALSE;
        }
        return TRUE;
    }
    if (g_unlink(path) != 0) {
        if (errno == ENOENT && !top_level) {
            return TRUE;
        }
        set_errno_error(error, errno, "Cannot delete", path);
        return FALSE;
    }
    return TRUE;
}

gboolean rh_fileops_delete(const char *path, GError **error) {
    if (path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Path is required");
        return FALSE;
    }
    if (g_strcmp0(path, "/") == 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Refusing to delete the filesystem root");
        return FALSE;
    }
    return delete_inner(path, TRUE, error);
}
