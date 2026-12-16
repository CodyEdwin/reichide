/*
 * reichide/ui/tests_panel.c — JUnit discovery tree with run/debug actions.
 */
#include "reichide/ui/tests_panel.h"

#include <string.h>

struct _RhTestsPanel {
    RhTestsRunFunc run_cb;
    RhTestsRefreshFunc refresh_cb;
    gpointer user_data;
    GtkWidget *root;
    GtkWidget *list;
    GtkWidget *summary;
    GPtrArray *entries; /* RhTestEntry* owned */
    GPtrArray *extra_entries; /* class-level RhTestEntry* owned */
    char *root_path;
};

void rh_test_entry_free(gpointer data) {
    RhTestEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->path);
    g_free(entry->class_name);
    g_free(entry->method_name);
    g_free(entry->framework);
    g_free(entry);
}

void rh_test_entries_free(GPtrArray *entries) {
    if (entries != NULL) {
        g_ptr_array_unref(entries);
    }
}

static void clear_rows(RhTestsPanel *self) {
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

static void on_run_clicked(GtkButton *button, gpointer user_data) {
    RhTestsPanel *self = user_data;
    RhTestEntry *entry = g_object_get_data(G_OBJECT(button), "rh-test-entry");
    gboolean debug = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),
                                                       "rh-test-debug")) != 0;
    if (self == NULL || entry == NULL || self->run_cb == NULL) {
        return;
    }
    self->run_cb(entry->path, entry->class_name, entry->method_name, debug,
                 self->user_data);
}

static GtkWidget *make_run_button(RhTestsPanel *self, RhTestEntry *entry,
                                  const char *label, gboolean debug) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "rh-test-action");
    g_object_set_data(G_OBJECT(button), "rh-test-entry", entry);
    g_object_set_data(G_OBJECT(button), "rh-test-debug",
                      GINT_TO_POINTER(debug ? 1 : 0));
    g_signal_connect(button, "clicked", G_CALLBACK(on_run_clicked), self);
    return button;
}

static void rebuild(RhTestsPanel *self) {
    if (self == NULL) {
        return;
    }
    clear_rows(self);
    guint methods = 0;
    if (self->entries != NULL) {
        for (guint i = 0; i < self->entries->len; i++) {
            RhTestEntry *e = g_ptr_array_index(self->entries, i);
            if (e->method_name != NULL) {
                methods++;
            }
        }
    }
    if (self->summary != NULL) {
        char text[96];
        g_snprintf(text, sizeof(text), "%u test%s", methods,
                   methods == 1 ? "" : "s");
        gtk_label_set_text(GTK_LABEL(self->summary), text);
    }
    if (self->list == NULL || self->entries == NULL) {
        return;
    }
    if (self->extra_entries == NULL) {
        self->extra_entries = g_ptr_array_new_with_free_func(rh_test_entry_free);
    } else {
        g_ptr_array_set_size(self->extra_entries, 0);
    }
    char *last_class = NULL;
    for (guint i = 0; i < self->entries->len; i++) {
        RhTestEntry *e = g_ptr_array_index(self->entries, i);
        if (e->method_name == NULL) {
            continue;
        }
        if (g_strcmp0(last_class, e->class_name) != 0) {
            GtkWidget *row = gtk_list_box_row_new();
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
            GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            gtk_widget_set_margin_start(box, 4);
            gtk_widget_set_margin_end(box, 4);
            gtk_widget_set_margin_top(box, 4);
            gtk_widget_set_margin_bottom(box, 2);
            GtkWidget *label = gtk_label_new(e->class_name);
            gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
            gtk_widget_set_hexpand(label, TRUE);
            gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
            gtk_widget_add_css_class(label, "rh-problem-path");
            gtk_box_append(GTK_BOX(box), label);
            RhTestEntry *class_entry = g_new0(RhTestEntry, 1);
            class_entry->path = g_strdup(e->path);
            class_entry->class_name = g_strdup(e->class_name);
            class_entry->method_name = NULL;
            class_entry->framework = g_strdup(e->framework);
            class_entry->line = e->line;
            g_ptr_array_add(self->extra_entries, class_entry);
            gtk_box_append(GTK_BOX(box),
                           make_run_button(self, class_entry, "Run", FALSE));
            gtk_box_append(GTK_BOX(box),
                           make_run_button(self, class_entry, "Debug", TRUE));
            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
            gtk_list_box_append(GTK_LIST_BOX(self->list), row);

            g_free(last_class);
            last_class = g_strdup(e->class_name);
        }
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_margin_start(box, 16);
        gtk_widget_set_margin_end(box, 4);
        gtk_widget_set_margin_top(box, 2);
        gtk_widget_set_margin_bottom(box, 2);
        GtkWidget *label = gtk_label_new(e->method_name);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(box), label);
        if (e->framework != NULL && e->framework[0] != '\0') {
            GtkWidget *fw = gtk_label_new(e->framework);
            gtk_widget_add_css_class(fw, "dim-label");
            gtk_box_append(GTK_BOX(box), fw);
        }
        gtk_box_append(GTK_BOX(box),
                       make_run_button(self, e, "Run", FALSE));
        gtk_box_append(GTK_BOX(box),
                       make_run_button(self, e, "Debug", TRUE));
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
    }
    g_free(last_class);
}

static void on_refresh_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhTestsPanel *self = user_data;
    if (self != NULL && self->refresh_cb != NULL) {
        self->refresh_cb(self->user_data);
    }
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhTestsPanel *self = user_data;
    self->root = NULL;
    self->list = NULL;
    self->summary = NULL;
}

RhTestsPanel *rh_tests_panel_new(RhTestsRunFunc run_cb,
                                 RhTestsRefreshFunc refresh_cb,
                                 gpointer user_data) {
    RhTestsPanel *self = g_new0(RhTestsPanel, 1);
    self->run_cb = run_cb;
    self->refresh_cb = refresh_cb;
    self->user_data = user_data;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(self->root, 4);
    gtk_widget_set_margin_bottom(self->root, 4);
    gtk_widget_set_margin_start(self->root, 4);
    gtk_widget_set_margin_end(self->root, 4);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->summary = gtk_label_new("0 tests");
    gtk_label_set_xalign(GTK_LABEL(self->summary), 0.0f);
    gtk_widget_set_hexpand(self->summary, TRUE);
    gtk_widget_add_css_class(self->summary, "dim-label");
    gtk_box_append(GTK_BOX(tools), self->summary);
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    gtk_widget_add_css_class(refresh, "rh-test-action");
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_refresh_clicked), self);
    gtk_box_append(GTK_BOX(tools), refresh);
    gtk_box_append(GTK_BOX(self->root), tools);
    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_NONE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->list);
    gtk_box_append(GTK_BOX(self->root), scroll);
    return self;
}

void rh_tests_panel_free(RhTestsPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    if (self->entries != NULL) {
        g_ptr_array_unref(self->entries);
    }
    if (self->extra_entries != NULL) {
        g_ptr_array_unref(self->extra_entries);
    }
    g_free(self->root_path);
    g_free(self);
}

GtkWidget *rh_tests_panel_get_widget(RhTestsPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_tests_panel_set_tests(RhTestsPanel *self, GPtrArray *entries) {
    if (self == NULL) {
        if (entries != NULL) {
            g_ptr_array_unref(entries);
        }
        return;
    }
    if (self->entries != NULL) {
        g_ptr_array_unref(self->entries);
    }
    self->entries = entries;
    rebuild(self);
}

void rh_tests_panel_set_root(RhTestsPanel *self, const char *root) {
    if (self == NULL) {
        return;
    }
    g_free(self->root_path);
    self->root_path = g_strdup(root);
    rebuild(self);
}
