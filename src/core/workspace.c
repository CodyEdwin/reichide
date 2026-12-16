/*
 * reichide/core/workspace.c — directory scanning for the project tree.
 *
 * Design notes:
 *  - lstat() is used so symlinks are visible but never followed; following a
 *    directory symlink could escape the workspace or loop forever.
 *  - Entries are sorted directories-first, then case-insensitive name, which
 *    is what developers expect from an IDE tree regardless of readdir order.
 *  - Unreadable child directories are listed as empty directories rather than
 *    failing the whole workspace scan; only an invalid root is an error.
 */
#include "reichide/core/workspace.h"

#include "reichide/core/util.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

struct _RhNode {
    char *name;
    char *path;
    RhNodeKind kind;
    guint64 size;
    gint64 mtime;
    GPtrArray *children; /* NULL for non-directories */
};

RhScanOptions rh_scan_options_default(void) {
    RhScanOptions opts = {0};
    opts.show_hidden = FALSE;
    return opts;
}

const char *rh_node_name(const RhNode *node) {
    return node != NULL ? node->name : "";
}

const char *rh_node_path(const RhNode *node) {
    return node != NULL ? node->path : "";
}

RhNodeKind rh_node_kind(const RhNode *node) {
    return node != NULL ? node->kind : RH_NODE_FILE;
}

gboolean rh_node_is_dir(const RhNode *node) {
    return node != NULL && node->kind == RH_NODE_DIR;
}

guint64 rh_node_size(const RhNode *node) {
    return node != NULL ? node->size : 0;
}

gint64 rh_node_mtime(const RhNode *node) {
    return node != NULL ? node->mtime : 0;
}

GPtrArray *rh_node_children(const RhNode *node) {
    return node != NULL ? node->children : NULL;
}

gboolean rh_workspace_is_ignored_dir(const char *name) {
    if (name == NULL) {
        return FALSE;
    }
    static const char *const ignored[] = {
        ".git",  ".hg",  ".svn", ".reichide", "build", "out",
        "target", "node_modules", "__pycache__",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(ignored); i++) {
        if (g_strcmp0(name, ignored[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

/* Sort directories before files, then by case-folded name. qsort callback
 * operates on RhNode* stored in a GPtrArray. */
static int compare_nodes(gconstpointer a, gconstpointer b) {
    const RhNode *na = *(const RhNode *const *)a;
    const RhNode *nb = *(const RhNode *const *)b;
    gboolean da = na->kind == RH_NODE_DIR;
    gboolean db = nb->kind == RH_NODE_DIR;
    if (da != db) {
        return da ? -1 : 1;
    }
    char *ca = g_utf8_casefold(na->name, -1);
    char *cb = g_utf8_casefold(nb->name, -1);
    int cmp = g_strcmp0(ca, cb);
    g_free(ca);
    g_free(cb);
    if (cmp != 0) {
        return cmp;
    }
    return g_strcmp0(na->name, nb->name);
}

/* Create a directory node shell; children are filled by scan_dir(). */
static RhNode *node_new(const char *name, const char *path, RhNodeKind kind) {
    RhNode *node = g_new0(RhNode, 1);
    node->name = g_strdup(name);
    node->path = g_strdup(path);
    node->kind = kind;
    if (kind == RH_NODE_DIR) {
        node->children = g_ptr_array_new_with_free_func(
            (GDestroyNotify)rh_workspace_free);
    }
    return node;
}

/* Recursively fill @dir's children. Directory read errors leave the node
 * empty (the entry was still visible in its parent). */
static void scan_dir(RhNode *dir, const RhScanOptions *options) {
    GError *error = NULL;
    GDir *handle = g_dir_open(dir->path, 0, &error);
    if (handle == NULL) {
        g_clear_error(&error);
        return;
    }
    const char *entry_name;
    while ((entry_name = g_dir_read_name(handle)) != NULL) {
        if (entry_name[0] == '.' &&
            (entry_name[1] == '\0' ||
             (entry_name[1] == '.' && entry_name[2] == '\0'))) {
            continue;
        }
        if (entry_name[0] == '.' && !options->show_hidden) {
            continue;
        }
        char *path = g_build_filename(dir->path, entry_name, NULL);
        struct stat st;
        if (g_lstat(path, &st) != 0) {
            g_free(path);
            continue;
        }
        RhNode *child = NULL;
        if (S_ISLNK(st.st_mode)) {
            child = node_new(entry_name, path, RH_NODE_SYMLINK);
            child->mtime = (gint64)st.st_mtime;
        } else if (S_ISDIR(st.st_mode)) {
            if (rh_workspace_is_ignored_dir(entry_name)) {
                g_free(path);
                continue;
            }
            child = node_new(entry_name, path, RH_NODE_DIR);
            child->mtime = (gint64)st.st_mtime;
            scan_dir(child, options);
        } else {
            child = node_new(entry_name, path, RH_NODE_FILE);
            child->size = st.st_size > 0 ? (guint64)st.st_size : 0;
            child->mtime = (gint64)st.st_mtime;
        }
        g_ptr_array_add(dir->children, child);
        g_free(path);
    }
    g_dir_close(handle);
    if (dir->children->len > 1) {
        g_ptr_array_sort(dir->children, compare_nodes);
    }
}

RhNode *rh_workspace_scan(const char *root, const RhScanOptions *options,
                          GError **error) {
    g_return_val_if_fail(root != NULL, NULL);
    RhScanOptions defaults = rh_scan_options_default();
    const RhScanOptions *opts = options != NULL ? options : &defaults;
    char *canonical = g_canonicalize_filename(root, NULL);
    GStatBuf st;
    if (g_stat(canonical, &st) != 0) {
        int saved = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved),
                    "Cannot open workspace %s: %s", canonical,
                    g_strerror(saved));
        g_free(canonical);
        return NULL;
    }
    if (!S_ISDIR(st.st_mode)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOTDIR,
                    "Workspace is not a directory: %s", canonical);
        g_free(canonical);
        return NULL;
    }
    const char *base = rh_path_basename(canonical);
    if (base[0] == '\0') {
        base = "/";
    }
    RhNode *root_node = node_new(base, canonical, RH_NODE_DIR);
    root_node->mtime = (gint64)st.st_mtime;
    scan_dir(root_node, opts);
    g_free(canonical);
    return root_node;
}

RhNode *rh_node_find_child(const RhNode *parent, const char *name) {
    if (parent == NULL || parent->children == NULL || name == NULL) {
        return NULL;
    }
    for (guint i = 0; i < parent->children->len; i++) {
        RhNode *child = g_ptr_array_index(parent->children, i);
        if (g_strcmp0(child->name, name) == 0) {
            return child;
        }
    }
    return NULL;
}

void rh_workspace_free(RhNode *node) {
    if (node == NULL) {
        return;
    }
    g_free(node->name);
    g_free(node->path);
    if (node->children != NULL) {
        g_ptr_array_unref(node->children);
    }
    g_free(node);
}
