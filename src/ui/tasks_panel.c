/*
 * reichide/ui/tasks_panel.c — task marker list sidebar panel.
 */
#include "reichide/ui/tasks_panel.h"

#include <string.h>

struct _RhTasksPanel {
    RhTasksOpenFunc open_cb;
    RhTasksRefreshFunc refresh_cb;
    gpointer user_data;
    GtkWidget *root;
    GtkWidget *list;
    GtkWidget *filter;
    GtkWidget *summary;
    GPtrArray *markers;
    char *root_path;
};

static void clear_rows(RhTasksPanel *self) {
    if (self->list == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(self->list);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(self->list), child);
        child = next;
    }
}

static void apply_task_filter(RhTasksPanel *self) {
    if (self->list == NULL) {
        return;
    }
    const char *raw = self->filter != NULL
        ? gtk_editable_get_text(GTK_EDITABLE(self->filter)) : "";
    char *folded = g_utf8_casefold(raw != NULL ? raw : "", -1);
    for (GtkWidget *row = gtk_widget_get_first_child(self->list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
        const char *search = g_object_get_data(G_OBJECT(row), "rh-task-search");
        gboolean show = folded[0] == '\0' ||
                        (search != NULL && strstr(search, folded) != NULL);
        gtk_widget_set_visible(row, show);
    }
    g_free(folded);
}

static void on_task_filter_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    apply_task_filter(user_data);
}

static void rebuild(RhTasksPanel *self) {
    if (self == NULL) {
        return;
    }
    clear_rows(self);
    guint count = self->markers != NULL ? self->markers->len : 0;
    if (self->summary != NULL) {
        char text[64];
        g_snprintf(text, sizeof(text), "%u task%s", count,
                   count == 1 ? "" : "s");
        gtk_label_set_text(GTK_LABEL(self->summary), text);
    }
    if (self->list == NULL || self->markers == NULL) {
        return;
    }
    for (guint i = 0; i < self->markers->len; i++) {
        RhTaskMarker *m = g_ptr_array_index(self->markers, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_margin_top(box, 3);
        gtk_widget_set_margin_bottom(box, 3);
        gtk_widget_set_margin_start(box, 6);
        gtk_widget_set_margin_end(box, 6);
        GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *tag = gtk_label_new(m->tag);
        gtk_widget_add_css_class(tag, "rh-problem-warning");
        gtk_box_append(GTK_BOX(head), tag);
        const char *display = m->path;
        if (self->root_path != NULL && m->path != NULL &&
            g_str_has_prefix(m->path, self->root_path) &&
            m->path[strlen(self->root_path)] == '/') {
            display = m->path + strlen(self->root_path) + 1;
        }
        char *loc = g_strdup_printf("%s:%d:%d", display != NULL ? display : "",
                                    m->line, m->column);
        GtkWidget *loc_label = gtk_label_new(loc);
        g_free(loc);
        gtk_label_set_xalign(GTK_LABEL(loc_label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(loc_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(loc_label, TRUE);
        gtk_widget_add_css_class(loc_label, "rh-problem-path");
        gtk_box_append(GTK_BOX(head), loc_label);
        gtk_box_append(GTK_BOX(box), head);
        if (m->message != NULL && m->message[0] != '\0') {
            GtkWidget *msg = gtk_label_new(m->message);
            gtk_label_set_xalign(GTK_LABEL(msg), 0.0f);
            gtk_label_set_wrap(GTK_LABEL(msg), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(msg), 34);
            gtk_label_set_ellipsize(GTK_LABEL(msg), PANGO_ELLIPSIZE_END);
            gtk_widget_add_css_class(msg, "rh-problem-message");
            gtk_box_append(GTK_BOX(box), msg);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-task", m);
        char *search = g_strdup_printf("%s %s %s", m->tag,
                                       m->message != NULL ? m->message : "",
                                       m->path != NULL ? m->path : "");
        g_object_set_data_full(G_OBJECT(row), "rh-task-search",
                               g_utf8_casefold(search, -1), g_free);
        g_free(search);
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
    }
    apply_task_filter(self);
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer user_data) {
    (void)list;
    RhTasksPanel *self = user_data;
    if (self == NULL || row == NULL || self->open_cb == NULL) {
        return;
    }
    RhTaskMarker *m = g_object_get_data(G_OBJECT(row), "rh-task");
    if (m != NULL) {
        self->open_cb(m->path, m->line - 1, m->column - 1, self->user_data);
    }
}

static void on_refresh_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhTasksPanel *self = user_data;
    if (self != NULL && self->refresh_cb != NULL) {
        self->refresh_cb(self->user_data);
    }
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhTasksPanel *self = user_data;
    self->root = NULL;
    self->list = NULL;
    self->filter = NULL;
    self->summary = NULL;
}

RhTasksPanel *rh_tasks_panel_new(RhTasksOpenFunc open_cb,
                                 RhTasksRefreshFunc refresh_cb,
                                 gpointer user_data) {
    RhTasksPanel *self = g_new0(RhTasksPanel, 1);
    self->open_cb = open_cb;
    self->refresh_cb = refresh_cb;
    self->user_data = user_data;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(self->root, 4);
    gtk_widget_set_margin_bottom(self->root, 4);
    gtk_widget_set_margin_start(self->root, 4);
    gtk_widget_set_margin_end(self->root, 4);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);
    self->filter = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->filter),
                                          "Filter tasks");
    g_signal_connect(self->filter, "changed",
                     G_CALLBACK(on_task_filter_changed), self);
    gtk_box_append(GTK_BOX(self->root), self->filter);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->summary = gtk_label_new("0 tasks");
    gtk_label_set_xalign(GTK_LABEL(self->summary), 0.0f);
    gtk_widget_set_hexpand(self->summary, TRUE);
    gtk_widget_add_css_class(self->summary, "dim-label");
    gtk_box_append(GTK_BOX(tools), self->summary);
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_refresh_clicked), self);
    gtk_box_append(GTK_BOX(tools), refresh);
    gtk_box_append(GTK_BOX(self->root), tools);
    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(self->list, "row-activated",
                     G_CALLBACK(on_row_activated), self);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->list);
    gtk_box_append(GTK_BOX(self->root), scroll);
    return self;
}

void rh_tasks_panel_free(RhTasksPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    if (self->markers != NULL) {
        g_ptr_array_unref(self->markers);
    }
    g_free(self->root_path);
    g_free(self);
}

GtkWidget *rh_tasks_panel_get_widget(RhTasksPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_tasks_panel_set_markers(RhTasksPanel *self, GPtrArray *markers) {
    if (self == NULL) {
        if (markers != NULL) {
            g_ptr_array_unref(markers);
        }
        return;
    }
    if (self->markers != NULL) {
        g_ptr_array_unref(self->markers);
    }
    self->markers = markers;
    rebuild(self);
}

void rh_tasks_panel_set_root(RhTasksPanel *self, const char *root) {
    if (self == NULL) {
        return;
    }
    g_free(self->root_path);
    self->root_path = g_strdup(root);
    rebuild(self);
}
