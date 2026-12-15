/*
 * reichide/core/workspace.h — scanned file tree for a workspace.
 *
 * Responsibility: turn a directory on disk into an immutable-in-spirit tree
 * of RhNode records used by the project sidebar and tests. This module never
 * touches GTK; it only reads directory metadata. Symlinked directories are
 * listed but not descended into (prevents cycles and escapes).
 *
 * Ownership: rh_workspace_scan() returns a tree owned by the caller; free it
 * with rh_workspace_free(). Child nodes are owned by their parent node.
 */
#ifndef REICHIDE_CORE_WORKSPACE_H
#define REICHIDE_CORE_WORKSPACE_H

#include <glib.h>

typedef enum {
    RH_NODE_DIR = 0, /* real directory (may have children) */
    RH_NODE_FILE,    /* regular file or other non-dir entry */
    RH_NODE_SYMLINK  /* symlink; never expanded, shown as a leaf */
} RhNodeKind;

typedef struct _RhNode RhNode;

/* Options controlling what the scan lists. Zero-initialisation is valid and
 * matches rh_scan_options_default() (hidden files hidden, no symlink follow). */
typedef struct {
    gboolean show_hidden; /* include names starting with '.' */
} RhScanOptions;

RhScanOptions rh_scan_options_default(void);

/* Tree queries — cheap, no allocation. */
const char *rh_node_name(const RhNode *node);
const char *rh_node_path(const RhNode *node);
RhNodeKind rh_node_kind(const RhNode *node);
gboolean rh_node_is_dir(const RhNode *node);
guint64 rh_node_size(const RhNode *node); /* bytes; 0 for directories */
gint64 rh_node_mtime(const RhNode *node); /* seconds since epoch */
/* Children array (possibly empty/len 0) for directories; NULL otherwise. */
GPtrArray *rh_node_children(const RhNode *node);

/* Scan @root recursively. Returns a new root node whose name is the final
 * path component; @root is canonicalised to an absolute path. Returns NULL
 * and fills @error if @root does not exist or is not a directory. */
RhNode *rh_workspace_scan(const char *root, const RhScanOptions *options,
                          GError **error);

/* Find a direct child by name; returns NULL when not found. Borrowed. */
RhNode *rh_node_find_child(const RhNode *parent, const char *name);

/* Recursively release a node tree (NULL-safe). */
void rh_workspace_free(RhNode *node);

/* True for generated/VCS directories always hidden from the explorer:
 * .git, .hg, .svn, build, out, target, node_modules, __pycache__. */
gboolean rh_workspace_is_ignored_dir(const char *name);

#endif /* REICHIDE_CORE_WORKSPACE_H */
