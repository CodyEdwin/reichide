/*
 * reichide/ui/problems_panel.c — diagnostics list panel implementation.
 */
#include "reichide/ui/problems_panel.h"

#include <string.h>

typedef struct {
    char *path;
    int line;      /* 0-based LSP line */
    int column;    /* 0-based UTF-16 character */
    int severity;  /* 1 error, 2 warning, 3 info, 4 hint */
    char *message;
    char *source;
} ProblemItem;

struct _RhProblemsPanel {
    RhProblemOpenFunc open_callback;
    gpointer user_data;

    GtkWidget *root;
    GtkWidget *summary;
    GtkWidget *list;
    GHashTable *by_uri; /* char* uri -> GPtrArray* of ProblemItem* */
    GPtrArray *sorted;  /* borrowed ProblemItem* in display order */
    char *workspace_root;
    guint total_count;
};

static const char *severity_label(int severity) {
    switch (severity) {
    case 1: return "E";
    case 2: return "W";
    case 3: return "I";
    default: return "H";
    }
}

static const char *severity_name(int severity) {
    switch (severity) {
    case 1: return "error";
    case 2: return "warning";
    case 3: return "info";
    default: return "hint";
    }
}

static void problem_item_free(gpointer data) {
    ProblemItem *item = data;
    if (item == NULL) {
        return;
    }
    g_free(item->path);
    g_free(item->message);
    g_free(item->source);
    g_free(item);
}

static void problem_array_free(gpointer data) {
    GPtrArray *array = data;
    if (array != NULL) {
        g_ptr_array_unref(array);
    }
}

static int compare_problems(gconstpointer a, gconstpointer b) {
    const ProblemItem *left = *(const ProblemItem *const *)a;
    const ProblemItem *right = *(const ProblemItem *const *)b;
    int cmp = g_strcmp0(left->path, right->path);
    if (cmp != 0) {
        return cmp;
    }
    if (left->line != right->line) {
        return left->line - right->line;
    }
    if (left->column != right->column) {
        return left->column - right->column;
    }
    if (left->severity != right->severity) {
        return left->severity - right->severity;
    }
    return g_strcmp0(left->message, right->message);
}

static char *display_path(const RhProblemsPanel *self, const char *path) {
    if (path == NULL) {
        return g_strdup("");
    }
    if (self->workspace_root != NULL) {
        gsize root_len = strlen(self->workspace_root);
        if (root_len > 0 && strncmp(path, self->workspace_root, root_len) == 0 &&
            path[root_len] == '/') {
            return g_strdup(path + root_len + 1);
        }
    }
    return g_strdup(path);
}

static void clear_rows(RhProblemsPanel *self) {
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

static void on_problem_activated(GtkListBox *list, GtkListBoxRow *row,
                                 gpointer user_data) {
    (void)list;
    RhProblemsPanel *self = user_data;
    if (self == NULL || row == NULL || self->open_callback == NULL) {
        return;
    }
    ProblemItem *item = g_object_get_data(G_OBJECT(row), "rh-problem");
    if (item != NULL) {
        self->open_callback(item->path, item->line, item->column,
                            self->user_data);
    }
}

static void rebuild(RhProblemsPanel *self) {
    g_ptr_array_set_size(self->sorted, 0);
    guint errors = 0;
    guint warnings = 0;
    self->total_count = 0;
    if (self->by_uri != NULL) {
        GHashTableIter iter;
        gpointer value = NULL;
        g_hash_table_iter_init(&iter, self->by_uri);
        while (g_hash_table_iter_next(&iter, NULL, &value)) {
            GPtrArray *items = value;
            for (guint i = 0; i < items->len; i++) {
                ProblemItem *item = g_ptr_array_index(items, i);
                g_ptr_array_add(self->sorted, item);
                self->total_count++;
                if (item->severity == 1) {
                    errors++;
                } else if (item->severity == 2) {
                    warnings++;
                }
            }
        }
    }
    if (self->sorted->len > 1) {
        g_ptr_array_sort(self->sorted, compare_problems);
    }
    if (self->summary == NULL) {
        return; /* widget tree already destroyed */
    }
    if (self->total_count == 0) {
        gtk_label_set_text(GTK_LABEL(self->summary), "No problems");
    } else {
        unsigned int infos = self->total_count - errors - warnings;
        char text[160];
        g_snprintf(text, sizeof(text), "%u problem%s · %u error%s · %u warning%s",
                   self->total_count, self->total_count == 1 ? "" : "s",
                   errors, errors == 1 ? "" : "s",
                   warnings, warnings == 1 ? "" : "s");
        gtk_label_set_text(GTK_LABEL(self->summary), text);
        (void)infos;
    }
    if (self->list == NULL) {
        return;
    }
    clear_rows(self);
    for (guint i = 0; i < self->sorted->len; i++) {
        ProblemItem *item = g_ptr_array_index(self->sorted, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        gtk_widget_set_margin_start(box, 6);
        gtk_widget_set_margin_end(box, 6);
        GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *severity = gtk_label_new(severity_label(item->severity));
        gtk_label_set_xalign(GTK_LABEL(severity), 0.0f);
        char *css = g_strdup_printf("rh-problem-%s",
                                    severity_name(item->severity));
        gtk_widget_add_css_class(severity, css);
        g_free(css);
        char *relative = display_path(self, item->path);
        char *location = g_strdup_printf("%s:%d:%d", relative, item->line + 1,
                                         item->column + 1);
        GtkWidget *loc_label = gtk_label_new(location);
        gtk_label_set_xalign(GTK_LABEL(loc_label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(loc_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(loc_label, TRUE);
        gtk_widget_add_css_class(loc_label, "rh-problem-path");
        gtk_widget_set_tooltip_text(loc_label, location);
        g_free(location);
        g_free(relative);
        gtk_box_append(GTK_BOX(head), severity);
        gtk_box_append(GTK_BOX(head), loc_label);
        gtk_box_append(GTK_BOX(box), head);
        GtkWidget *message = gtk_label_new(item->message != NULL
                                               ? item->message : "");
        gtk_label_set_xalign(GTK_LABEL(message), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(message), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(message), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(message), 32);
        gtk_label_set_lines(GTK_LABEL(message), 4);
        gtk_label_set_ellipsize(GTK_LABEL(message), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(message, "rh-problem-message");
        if (item->message != NULL) {
            gtk_widget_set_tooltip_text(message, item->message);
        }
        gtk_box_append(GTK_BOX(box), message);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-problem", item);
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
    }
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhProblemsPanel *self = user_data;
    self->root = NULL;
    self->summary = NULL;
    self->list = NULL;
    if (self->sorted != NULL) {
        g_ptr_array_set_size(self->sorted, 0);
    }
}

RhProblemsPanel *rh_problems_panel_new(RhProblemOpenFunc open_callback,
                                       gpointer user_data) {
    RhProblemsPanel *self = g_new0(RhProblemsPanel, 1);
    self->open_callback = open_callback;
    self->user_data = user_data;
    self->by_uri = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                         problem_array_free);
    self->sorted = g_ptr_array_new();
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);
    self->summary = gtk_label_new("No problems");
    gtk_label_set_xalign(GTK_LABEL(self->summary), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->summary), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(self->summary, "rh-problems-summary");
    gtk_widget_set_margin_top(self->summary, 5);
    gtk_widget_set_margin_bottom(self->summary, 5);
    gtk_widget_set_margin_start(self->summary, 8);
    gtk_widget_set_margin_end(self->summary, 8);
    gtk_box_append(GTK_BOX(self->root), self->summary);
    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(self->list), TRUE);
    gtk_widget_add_css_class(self->list, "rh-dialog-list");
    gtk_widget_add_css_class(self->list, "rh-problems-list");
    g_signal_connect(self->list, "row-activated",
                     G_CALLBACK(on_problem_activated), self);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->list);
    gtk_box_append(GTK_BOX(self->root), scroll);
    return self;
}

void rh_problems_panel_free(RhProblemsPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    if (self->by_uri != NULL) {
        g_hash_table_destroy(self->by_uri);
    }
    if (self->sorted != NULL) {
        g_ptr_array_unref(self->sorted);
    }
    g_free(self->workspace_root);
    g_free(self);
}

GtkWidget *rh_problems_panel_get_widget(RhProblemsPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_problems_panel_set_root(RhProblemsPanel *self, const char *root) {
    if (self == NULL) {
        return;
    }
    if (g_strcmp0(self->workspace_root, root) == 0) {
        return;
    }
    g_free(self->workspace_root);
    self->workspace_root = g_strdup(root);
    rebuild(self);
}

void rh_problems_panel_set_diagnostics(RhProblemsPanel *self, const char *uri,
                                       JsonNode *diagnostics) {
    if (self == NULL) {
        return;
    }
    if (uri == NULL) {
        rh_problems_panel_clear(self);
        return;
    }
    g_hash_table_remove(self->by_uri, uri);
    if (diagnostics != NULL && JSON_NODE_HOLDS_ARRAY(diagnostics)) {
        JsonArray *array = json_node_get_array(diagnostics);
        guint n = json_array_get_length(array);
        GPtrArray *items = g_ptr_array_new_with_free_func(problem_item_free);
        GError *uri_error = NULL;
        char *path = g_filename_from_uri(uri, NULL, &uri_error);
        g_clear_error(&uri_error);
        char *fallback_path = NULL;
        if (path == NULL) {
            fallback_path = g_strdup(uri);
            path = fallback_path;
        }
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(array, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *diag = json_node_get_object(node);
            ProblemItem *item = g_new0(ProblemItem, 1);
            item->path = g_strdup(path);
            item->line = 0;
            item->column = 0;
            if (json_object_has_member(diag, "range")) {
                JsonNode *range_node = json_object_get_member(diag, "range");
                if (range_node != NULL && JSON_NODE_HOLDS_OBJECT(range_node)) {
                    JsonObject *range = json_node_get_object(range_node);
                    if (json_object_has_member(range, "start")) {
                        JsonNode *start_node = json_object_get_member(range,
                                                                      "start");
                        if (start_node != NULL &&
                            JSON_NODE_HOLDS_OBJECT(start_node)) {
                            JsonObject *start = json_node_get_object(start_node);
                            item->line = (int)json_object_get_int_member_with_default(
                                start, "line", 0);
                            item->column = (int)json_object_get_int_member_with_default(
                                start, "character", 0);
                        }
                    }
                }
            }
            item->severity = (int)json_object_get_int_member_with_default(
                diag, "severity", 1);
            if (item->severity < 1 || item->severity > 4) {
                item->severity = 1;
            }
            item->message = g_strdup(json_object_get_string_member_with_default(
                diag, "message", ""));
            item->source = g_strdup(json_object_get_string_member_with_default(
                diag, "source", "jdtls"));
            g_ptr_array_add(items, item);
        }
        g_free(path);
        if (items->len > 0) {
            g_hash_table_insert(self->by_uri, g_strdup(uri), items);
        } else {
            g_ptr_array_unref(items);
        }
    }
    rebuild(self);
}

void rh_problems_panel_clear(RhProblemsPanel *self) {
    if (self == NULL) {
        return;
    }
    g_hash_table_remove_all(self->by_uri);
    rebuild(self);
}

guint rh_problems_panel_count(const RhProblemsPanel *self) {
    return self != NULL ? self->total_count : 0;
}
