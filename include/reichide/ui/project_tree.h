/*
 * reichide/ui/project_tree.h — sidebar workspace file tree.
 *
 * Responsibility: render an RhNode tree as an indented, collapsible list of
 * rows inside a GtkListBox (GTK4 removed GtkTreeView). Directories toggle
 * expanded state; files invoke the open callback with their absolute path.
 * The widget only displays the model — scanning/filtering lives in
 * core/workspace.c and stays unit-testable without GTK.
 */
#ifndef REICHIDE_UI_PROJECT_TREE_H
#define REICHIDE_UI_PROJECT_TREE_H

#include <gtk/gtk.h>

#include "reichide/core/workspace.h"

typedef struct _RhProjectTree RhProjectTree;

/* Called when a file row is activated. @path is borrowed for the callback. */
typedef void (*RhProjectOpenFunc)(const char *path, gpointer user_data);

RhProjectTree *rh_project_tree_new(RhProjectOpenFunc on_open,
                                   gpointer user_data);
void rh_project_tree_free(RhProjectTree *self);

/* The GtkListBox (inside a scrolled window) to place in the sidebar. */
GtkWidget *rh_project_tree_get_widget(RhProjectTree *self);

/* Take ownership of @root (NULL clears the tree). */
void rh_project_tree_set_root(RhProjectTree *self, RhNode *root);
void rh_project_tree_clear(RhProjectTree *self);

/* Rebuild rows using the current expanded-state set. */
void rh_project_tree_refresh(RhProjectTree *self);

#endif /* REICHIDE_UI_PROJECT_TREE_H */
