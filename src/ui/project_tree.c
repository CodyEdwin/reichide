/*
 * reichide/ui/project_tree.c — collapsible project tree on GtkListBox.
 *
 * Rows are rebuilt from the RhNode model on every expand/collapse; for a
 * workspace tree this is cheap and eliminates incremental row-bookkeeping
 * bugs. Expanded directories are remembered by absolute path in a hash set,
 * so refreshes preserve the user's open branches.
 */
#include "reichide/ui/project_tree.h"

#include "reichide/core/util.h"

#include <string.h>

struct _RhProjectTree {
    GtkWidget *scrolled;
    GtkWidget *list;
    RhNode *root;
    GHashTable *expanded; /* path -> GINT_TO_POINTER(1) */
    RhProjectOpenFunc on_open;
    gpointer user_data;
    gboolean rebuilding;
};

/* ---- row construction ------------------------------------------------- */

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer user_data) {
    (void)list;
    RhProjectTree *self = user_data;
    if (self->rebuilding || row == NULL) {
        return;
    }
    const char *path = g_object_get_data(G_OBJECT(row), "rh-path");
    gboolean is_dir = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row),
                                                        "rh-dir")) != 0;
    if (path == NULL) {
        return;
    }
    if (is_dir) {
        if (g_hash_table_contains(self->expanded, path)) {
            g_hash_table_remove(self->expanded, path);
        } else {
            g_hash_table_add(self->expanded, g_strdup(path));
        }
        rh_project_tree_refresh(self);
    } else if (self->on_open != NULL) {
        self->on_open(path, self->user_data);
    }
}

static void add_rows(RhProjectTree *self, const RhNode *dir, int depth) {
    GPtrArray *children = rh_node_children(dir);
    if (children == NULL) {
        return;
    }
    for (guint i = 0; i < children->len; i++) {
        const RhNode *node = g_ptr_array_index(children, i);
        gboolean is_dir = rh_node_is_dir(node);
        GtkWidget *row = gtk_list_box_row_new();
        g_object_set_data_full(G_OBJECT(row), "rh-path",
                               g_strdup(rh_node_path(node)), g_free);
        g_object_set_data(G_OBJECT(row), "rh-dir",
                          GINT_TO_POINTER(is_dir ? 1 : 0));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);

        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        gtk_widget_set_margin_start(box, 4 + depth * 14);
        gtk_widget_set_margin_end(box, 4);
        gtk_widget_set_margin_top(box, 1);
        gtk_widget_set_margin_bottom(box, 1);

        gboolean expanded = is_dir &&
                            g_hash_table_contains(self->expanded,
                                                  rh_node_path(node));
        GtkWidget *arrow = gtk_label_new("");
        gtk_label_set_text(GTK_LABEL(arrow), is_dir ? (expanded ? "▾" : "▸")
                                                    : " ");
        gtk_widget_set_size_request(arrow, 12, -1);
        gtk_widget_add_css_class(arrow, "dim-label");
        gtk_box_append(GTK_BOX(box), arrow);

        GtkWidget *icon = gtk_image_new_from_icon_name(
            is_dir ? "folder" : "text-x-generic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
        gtk_box_append(GTK_BOX(box), icon);

        GtkWidget *label = gtk_label_new(rh_node_name(node));
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_widget_set_tooltip_text(label, rh_node_path(node));
        gtk_box_append(GTK_BOX(box), label);

        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);

        if (is_dir && expanded) {
            add_rows(self, node, depth + 1);
        }
    }
}

/* ---- public API ------------------------------------------------------- */

RhProjectTree *rh_project_tree_new(RhProjectOpenFunc on_open,
                                   gpointer user_data) {
    RhProjectTree *self = g_new0(RhProjectTree, 1);
    self->on_open = on_open;
    self->user_data = user_data;
    self->expanded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                           NULL);

    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_SINGLE);
    gtk_widget_add_css_class(self->list, "rh-sidebar");
    g_signal_connect(self->list, "row-activated",
                     G_CALLBACK(on_row_activated), self);

    self->scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(self->scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->scrolled),
                                  self->list);
    gtk_widget_set_vexpand(self->scrolled, TRUE);
    gtk_widget_set_hexpand(self->scrolled, TRUE);
    return self;
}

void rh_project_tree_free(RhProjectTree *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        rh_workspace_free(self->root);
    }
    g_hash_table_unref(self->expanded);
    g_free(self);
}

GtkWidget *rh_project_tree_get_widget(RhProjectTree *self) {
    return self->scrolled;
}

void rh_project_tree_set_root(RhProjectTree *self, RhNode *root) {
    if (self->root == root) {
        return;
    }
    if (self->root != NULL) {
        rh_workspace_free(self->root);
    }
    self->root = root;
    g_hash_table_remove_all(self->expanded);
    if (root != NULL) {
        g_hash_table_add(self->expanded, g_strdup(rh_node_path(root)));
    }
    rh_project_tree_refresh(self);
}

void rh_project_tree_clear(RhProjectTree *self) {
    rh_project_tree_set_root(self, NULL);
}

void rh_project_tree_refresh(RhProjectTree *self) {
    self->rebuilding = TRUE;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(self->list)) != NULL) {
        gtk_list_box_remove(GTK_LIST_BOX(self->list), child);
    }
    if (self->root != NULL) {
        add_rows(self, self->root, 0);
    }
    self->rebuilding = FALSE;
}
