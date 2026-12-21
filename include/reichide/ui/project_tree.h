/*
 * reichide/ui/project_tree.h — sidebar workspace file tree.
 *
 * Responsibility: render an RhNode tree as an indented, collapsible list of
 * rows inside a GtkListBox (GTK4 removed GtkTreeView). Directories toggle
 * expanded state; files invoke the open callback with their absolute path.
 * A right-click context menu exposes New File, New Folder, Rename, Delete
 * and Refresh through callbacks; the widget only displays/routes, while all
 * filesystem validation and mutation lives in core/fileops + app.c.
 */
#ifndef REICHIDE_UI_PROJECT_TREE_H
#define REICHIDE_UI_PROJECT_TREE_H

#include <gtk/gtk.h>

#include "reichide/core/workspace.h"

typedef struct _RhProjectTree RhProjectTree;

/* Called when a file row is activated. @path is borrowed for the callback. */
typedef void (*RhProjectOpenFunc)(const char *path, gpointer user_data);

/* Tree context-menu actions. @path is borrowed for the callback: for
 * new-file/new-folder it is the target directory; for rename/delete it is the
 * selected item path (is_dir distinguishes folders/files); for refresh it is
 * the workspace root (may be NULL when no root). */
typedef void (*RhProjectTreeActionFunc)(const char *path, gboolean is_dir,
                                        gpointer user_data);

typedef struct {
    RhProjectOpenFunc on_open;
    RhProjectTreeActionFunc on_new_file;
    RhProjectTreeActionFunc on_new_folder;
    RhProjectTreeActionFunc on_rename;
    RhProjectTreeActionFunc on_delete;
    RhProjectTreeActionFunc on_refresh;
    RhProjectTreeActionFunc on_run_tests;
    RhProjectTreeActionFunc on_convert_gradle;
} RhProjectTreeCallbacks;

RhProjectTree *rh_project_tree_new(const RhProjectTreeCallbacks *callbacks,
                                   gpointer user_data);
void rh_project_tree_free(RhProjectTree *self);

/* The GtkListBox (inside a scrolled window) to place in the sidebar. */
GtkWidget *rh_project_tree_get_widget(RhProjectTree *self);

/* Take ownership of @root (NULL clears the tree) and reset expansion. */
void rh_project_tree_set_root(RhProjectTree *self, RhNode *root);

/* Take ownership of @root while keeping the expanded-path set (used after
 * filesystem mutations/refresh so open branches stay open). */
void rh_project_tree_set_root_preserve(RhProjectTree *self, RhNode *root);

/* Add @path to the expanded set and refresh (no-op when NULL). */
void rh_project_tree_expand(RhProjectTree *self, const char *path);

/* Filter visible rows by a case-insensitive substring matched against each
 * node's path; parent folders with matching descendants stay visible and
 * expanded. NULL/empty clears the filter. */
void rh_project_tree_set_filter(RhProjectTree *self, const char *filter);

void rh_project_tree_clear(RhProjectTree *self);

/* Rebuild rows using the current expanded-state set. */
void rh_project_tree_refresh(RhProjectTree *self);

#endif /* REICHIDE_UI_PROJECT_TREE_H */
