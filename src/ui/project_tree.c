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
    GtkWidget *overlay;
    GtkWidget *scrolled;
    GtkWidget *list;
    RhNode *root;
    GHashTable *expanded; /* path -> GINT_TO_POINTER(1) */
    RhProjectTreeCallbacks callbacks;
    gpointer user_data;
    gboolean rebuilding;

    GtkWidget *popover;
    GtkWidget *rename_button;
    GtkWidget *delete_button;
    char *context_path;
    gboolean context_is_dir;
    char *filter_folded;
};

/* ---- context menu ----------------------------------------------------- */

static void popdown_context(RhProjectTree *self) {
    if (self->popover != NULL) {
        gtk_popover_popdown(GTK_POPOVER(self->popover));
    }
}

static void invoke_context_action(RhProjectTree *self,
                                  RhProjectTreeActionFunc callback,
                                  gboolean directory_action) {
    if (self == NULL || callback == NULL || self->context_path == NULL) {
        popdown_context(self);
        return;
    }
    char *path = NULL;
    if (directory_action) {
        path = self->context_is_dir
                   ? g_strdup(self->context_path)
                   : rh_path_dirname(self->context_path);
    } else {
        path = g_strdup(self->context_path);
    }
    gboolean is_dir = directory_action ? TRUE : self->context_is_dir;
    popdown_context(self);
    callback(path, is_dir, self->user_data);
    g_free(path);
}

static void on_new_file_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_new_file, TRUE);
}

static void on_new_folder_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_new_folder, TRUE);
}

static void on_rename_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_rename, FALSE);
}

static void on_delete_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_delete, FALSE);
}

static void on_run_tests_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_run_tests, FALSE);
}

static void on_convert_gradle_clicked(GtkButton *button,
                                      gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    invoke_context_action(self, self->callbacks.on_convert_gradle, TRUE);
}

static void on_refresh_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhProjectTree *self = user_data;
    const char *root_path = self->root != NULL ? rh_node_path(self->root)
                                               : NULL;
    popdown_context(self);
    if (self->callbacks.on_refresh != NULL) {
        self->callbacks.on_refresh(root_path, TRUE, self->user_data);
    }
}

static GtkWidget *make_context_button(const char *label,
                                      GCallback callback,
                                      gpointer user_data) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "rh-context-item");
    gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(button))),
                         0.0f);
    g_signal_connect(button, "clicked", callback, user_data);
    return button;
}

static void on_right_click(GtkGestureClick *gesture, int n_press,
                           double x, double y, gpointer user_data) {
    RhProjectTree *self = user_data;
    if (n_press != 1) {
        return;
    }
    gtk_gesture_set_state(GTK_GESTURE(gesture),
                          GTK_EVENT_SEQUENCE_CLAIMED);
    GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(self->list),
                                                   (gint)y);
    const char *path = NULL;
    gboolean is_dir = FALSE;
    if (row != NULL) {
        path = g_object_get_data(G_OBJECT(row), "rh-path");
        is_dir = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "rh-dir")) != 0;
    } else if (self->root != NULL) {
        path = rh_node_path(self->root);
        is_dir = TRUE;
    }
    if (path == NULL) {
        return;
    }
    g_free(self->context_path);
    self->context_path = g_strdup(path);
    self->context_is_dir = is_dir;
    gtk_widget_set_sensitive(self->rename_button, row != NULL);
    gtk_widget_set_sensitive(self->delete_button, row != NULL);
    GdkRectangle rect = {(int)x, (int)y, 1, 1};
    graphene_point_t point = GRAPHENE_POINT_INIT((float)x, (float)y);
    graphene_point_t translated;
    if (gtk_widget_compute_point(self->list, self->overlay, &point,
                                 &translated)) {
        rect.x = (int)translated.x;
        rect.y = (int)translated.y;
    }
    gtk_popover_set_pointing_to(GTK_POPOVER(self->popover), &rect);
    gtk_popover_popup(GTK_POPOVER(self->popover));
}

/* ---- row construction ------------------------------------------------- */

static gboolean node_path_contains(const RhNode *node, const char *folded) {
    const char *path = rh_node_path(node);
    if (path == NULL) {
        return FALSE;
    }
    char *lower = g_utf8_casefold(path, -1);
    gboolean hit = lower != NULL && strstr(lower, folded) != NULL;
    g_free(lower);
    return hit;
}

static gboolean node_matches_filter(const RhNode *node, const char *folded) {
    if (folded == NULL || folded[0] == '\0') {
        return TRUE;
    }
    if (node == NULL) {
        return FALSE;
    }
    if (node_path_contains(node, folded)) {
        return TRUE;
    }
    if (!rh_node_is_dir(node)) {
        return FALSE;
    }
    GPtrArray *children = rh_node_children(node);
    for (guint i = 0; children != NULL && i < children->len; i++) {
        if (node_matches_filter(g_ptr_array_index(children, i), folded)) {
            return TRUE;
        }
    }
    return FALSE;
}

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
    } else if (self->callbacks.on_open != NULL) {
        self->callbacks.on_open(path, self->user_data);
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
        if (self->filter_folded != NULL && self->filter_folded[0] != '\0' &&
            !node_matches_filter(node, self->filter_folded)) {
            continue;
        }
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

        gboolean filter_active = self->filter_folded != NULL &&
                                 self->filter_folded[0] != '\0';
        gboolean expanded = is_dir && (filter_active ||
                            g_hash_table_contains(self->expanded,
                                                  rh_node_path(node)));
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

RhProjectTree *rh_project_tree_new(const RhProjectTreeCallbacks *callbacks,
                                   gpointer user_data) {
    RhProjectTree *self = g_new0(RhProjectTree, 1);
    if (callbacks != NULL) {
        self->callbacks = *callbacks;
    }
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
    self->overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(self->overlay), self->scrolled);
    gtk_widget_set_vexpand(self->overlay, TRUE);
    gtk_widget_set_hexpand(self->overlay, TRUE);

    self->popover = gtk_popover_new();
    gtk_widget_add_css_class(self->popover, "rh-context-popover");
    GtkWidget *menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(menu, 6);
    gtk_widget_set_margin_bottom(menu, 6);
    gtk_widget_set_margin_start(menu, 6);
    gtk_widget_set_margin_end(menu, 6);
    gtk_box_append(GTK_BOX(menu), make_context_button(
        "New File\xE2\x80\xA6", G_CALLBACK(on_new_file_clicked), self));
    gtk_box_append(GTK_BOX(menu), make_context_button(
        "New Folder\xE2\x80\xA6", G_CALLBACK(on_new_folder_clicked), self));
    self->rename_button = make_context_button(
        "Rename\xE2\x80\xA6", G_CALLBACK(on_rename_clicked), self);
    gtk_box_append(GTK_BOX(menu), self->rename_button);
    self->delete_button = make_context_button(
        "Delete\xE2\x80\xA6", G_CALLBACK(on_delete_clicked), self);
    gtk_box_append(GTK_BOX(menu), self->delete_button);
    gtk_box_append(GTK_BOX(menu), make_context_button(
        "Refresh", G_CALLBACK(on_refresh_clicked), self));
    gtk_box_append(GTK_BOX(menu), make_context_button(
        "Run Tests", G_CALLBACK(on_run_tests_clicked), self));
    gtk_box_append(GTK_BOX(menu), make_context_button(
        "Convert to Gradle", G_CALLBACK(on_convert_gradle_clicked), self));
    gtk_popover_set_child(GTK_POPOVER(self->popover), menu);
    gtk_widget_set_parent(self->popover, self->overlay);

    GtkGesture *right_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right_click),
                                  GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(
        GTK_EVENT_CONTROLLER(right_click), GTK_PHASE_CAPTURE);
    g_signal_connect(right_click, "pressed", G_CALLBACK(on_right_click), self);
    gtk_widget_add_controller(self->list, GTK_EVENT_CONTROLLER(right_click));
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
    g_free(self->context_path);
    g_free(self->filter_folded);
    g_free(self);
}

GtkWidget *rh_project_tree_get_widget(RhProjectTree *self) {
    return self->overlay;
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

void rh_project_tree_set_root_preserve(RhProjectTree *self, RhNode *root) {
    if (self->root == root) {
        rh_project_tree_refresh(self);
        return;
    }
    if (self->root != NULL) {
        rh_workspace_free(self->root);
    }
    self->root = root;
    if (root != NULL &&
        !g_hash_table_contains(self->expanded, rh_node_path(root))) {
        g_hash_table_add(self->expanded, g_strdup(rh_node_path(root)));
    }
    rh_project_tree_refresh(self);
}

void rh_project_tree_expand(RhProjectTree *self, const char *path) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    if (!g_hash_table_contains(self->expanded, path)) {
        g_hash_table_add(self->expanded, g_strdup(path));
    }
    rh_project_tree_refresh(self);
}

void rh_project_tree_clear(RhProjectTree *self) {
    rh_project_tree_set_root(self, NULL);
}

void rh_project_tree_refresh(RhProjectTree *self) {
    popdown_context(self);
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


void rh_project_tree_set_filter(RhProjectTree *self, const char *filter) {
    if (self == NULL) {
        return;
    }
    char *folded = (filter != NULL && filter[0] != '\0')
        ? g_utf8_casefold(filter, -1) : NULL;
    if (g_strcmp0(self->filter_folded, folded) == 0) {
        g_free(folded);
        return;
    }
    g_free(self->filter_folded);
    self->filter_folded = folded;
    rh_project_tree_refresh(self);
}
