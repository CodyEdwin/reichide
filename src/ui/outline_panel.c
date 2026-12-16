/*
 * reichide/ui/outline_panel.c — Java structure outline sidebar page.
 */
#include "reichide/ui/outline_panel.h"

#include <string.h>

#include "reichide/core/fuzzy.h"

typedef struct {
    char *path;
    int line;      /* 1-based */
    int character; /* 0-based */
    char *search;
} OutlineRow;

struct _RhOutlinePanel {
    RhOutlineOpenFunc open_cb;
    gpointer user_data;
    GtkWidget *root;
    GtkWidget *search;
    GtkWidget *list;
    GtkWidget *sort_button;
    GtkWidget *summary;
    RhEditor *editor;
    GPtrArray *symbols; /* RhJavaSymbol* copied */
    gboolean alphabetical;
    int cursor_line;
};

static void outline_row_free(gpointer data) {
    OutlineRow *row = data;
    if (row == NULL) {
        return;
    }
    g_free(row->path);
    g_free(row->search);
    g_free(row);
}

static void clear_symbols(RhOutlinePanel *self) {
    if (self->symbols != NULL) {
        g_ptr_array_unref(self->symbols);
        self->symbols = NULL;
    }
}

static void rebuild_rows(RhOutlinePanel *self) {
    if (self->list == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(self->list);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(self->list), child);
        child = next;
    }
    if (self->symbols == NULL) {
        if (self->summary != NULL) {
            gtk_label_set_text(GTK_LABEL(self->summary), "No symbol information");
        }
        return;
    }
    guint count = 0;
    for (guint i = 0; i < self->symbols->len; i++) {
        RhJavaSymbol *sym = g_ptr_array_index(self->symbols, i);
        if (sym->kind == RH_JAVA_KIND_PACKAGE) {
            continue;
        }
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_margin_start(box, 4 + sym->depth * 12);
        gtk_widget_set_margin_end(box, 4);
        gtk_widget_set_margin_top(box, 2);
        gtk_widget_set_margin_bottom(box, 2);
        GtkWidget *label = gtk_label_new(sym->name);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(box), label);
        if (sym->detail != NULL && sym->detail[0] != '\0' &&
            (sym->kind == RH_JAVA_KIND_METHOD ||
             sym->kind == RH_JAVA_KIND_CONSTRUCTOR)) {
            GtkWidget *detail = gtk_label_new(sym->detail);
            gtk_label_set_xalign(GTK_LABEL(detail), 1.0f);
            gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(detail), 22);
            gtk_widget_add_css_class(detail, "dim-label");
            gtk_box_append(GTK_BOX(box), detail);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        OutlineRow *meta = g_new0(OutlineRow, 1);
        meta->path = g_strdup(rh_editor_get_path(self->editor));
        meta->line = sym->line;
        meta->character = 0;
        meta->search = g_strdup_printf("%s %s", sym->name,
                                       sym->detail != NULL ? sym->detail : "");
        g_object_set_data_full(G_OBJECT(row), "rh-outline-row", meta,
                               outline_row_free);
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
        count++;
    }
    if (self->summary != NULL) {
        char text[64];
        g_snprintf(text, sizeof(text), "%u symbol%s", count,
                   count == 1 ? "" : "s");
        gtk_label_set_text(GTK_LABEL(self->summary), text);
    }
    /* Filter current rows via search text. */
    const char *query = self->search != NULL
        ? gtk_editable_get_text(GTK_EDITABLE(self->search)) : "";
    for (GtkWidget *row = gtk_widget_get_first_child(self->list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
        OutlineRow *meta = g_object_get_data(G_OBJECT(row), "rh-outline-row");
        gboolean show = query[0] == '\0' || meta == NULL ||
                        rh_fuzzy_score(query, meta->search) >= 0;
        gtk_widget_set_visible(row, show);
    }
}

static gint compare_by_start(gconstpointer a, gconstpointer b) {
    const RhJavaSymbol *sa = *(const RhJavaSymbol *const *)a;
    const RhJavaSymbol *sb = *(const RhJavaSymbol *const *)b;
    if (sa->start_char != sb->start_char) {
        return sa->start_char - sb->start_char;
    }
    return sa->depth - sb->depth;
}

static gint compare_by_name(gconstpointer a, gconstpointer b) {
    const RhJavaSymbol *sa = *(const RhJavaSymbol *const *)a;
    const RhJavaSymbol *sb = *(const RhJavaSymbol *const *)b;
    int cmp = g_ascii_strcasecmp(sa->name, sb->name);
    if (cmp != 0) {
        return cmp;
    }
    return sa->start_char - sb->start_char;
}

static void on_sort_toggled(GtkToggleButton *button, gpointer user_data) {
    RhOutlinePanel *self = user_data;
    self->alphabetical = gtk_toggle_button_get_active(button);
    rh_outline_panel_refresh(self);
}

void rh_outline_panel_refresh(RhOutlinePanel *self) {
    if (self == NULL) {
        return;
    }
    clear_symbols(self);
    if (self->editor != NULL) {
        const char *path = rh_editor_get_path(self->editor);
        if (path != NULL && g_str_has_suffix(path, ".java")) {
            char *text = rh_editor_get_text(self->editor, NULL);
            if (text != NULL) {
                self->symbols = rh_java_outline(text);
                g_free(text);
            }
        }
    }
    if (self->symbols != NULL && self->symbols->len > 1) {
        g_ptr_array_sort(self->symbols,
                         self->alphabetical ? compare_by_name : compare_by_start);
    }
    rebuild_rows(self);
}

void rh_outline_panel_set_editor(RhOutlinePanel *self, RhEditor *editor) {
    if (self == NULL) {
        return;
    }
    self->editor = editor;
    rh_outline_panel_refresh(self);
}

void rh_outline_panel_set_cursor_line(RhOutlinePanel *self, int line1) {
    if (self == NULL) {
        return;
    }
    self->cursor_line = line1;
    (void)self->cursor_line;
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer user_data) {
    (void)list;
    RhOutlinePanel *self = user_data;
    if (self == NULL || row == NULL || self->open_cb == NULL) {
        return;
    }
    OutlineRow *meta = g_object_get_data(G_OBJECT(row), "rh-outline-row");
    if (meta != NULL && meta->path != NULL) {
        self->open_cb(meta->path, meta->line - 1, meta->character,
                      self->user_data);
    }
}

static void on_filter_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    RhOutlinePanel *self = user_data;
    const char *query = gtk_editable_get_text(GTK_EDITABLE(self->search));
    for (GtkWidget *row = gtk_widget_get_first_child(self->list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
        OutlineRow *meta = g_object_get_data(G_OBJECT(row), "rh-outline-row");
        gboolean show = query[0] == '\0' || meta == NULL ||
                        rh_fuzzy_score(query, meta->search) >= 0;
        gtk_widget_set_visible(row, show);
    }
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhOutlinePanel *self = user_data;
    self->root = NULL;
    self->search = NULL;
    self->list = NULL;
    self->sort_button = NULL;
    self->summary = NULL;
    clear_symbols(self);
}

RhOutlinePanel *rh_outline_panel_new(RhOutlineOpenFunc open_cb,
                                     gpointer user_data) {
    RhOutlinePanel *self = g_new0(RhOutlinePanel, 1);
    self->open_cb = open_cb;
    self->user_data = user_data;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(self->root, 4);
    gtk_widget_set_margin_bottom(self->root, 4);
    gtk_widget_set_margin_start(self->root, 4);
    gtk_widget_set_margin_end(self->root, 4);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);
    self->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->search),
                                          "Filter outline");
    g_signal_connect(self->search, "changed",
                     G_CALLBACK(on_filter_changed), self);
    gtk_box_append(GTK_BOX(self->root), self->search);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->summary = gtk_label_new("No symbol information");
    gtk_label_set_xalign(GTK_LABEL(self->summary), 0.0f);
    gtk_widget_set_hexpand(self->summary, TRUE);
    gtk_widget_add_css_class(self->summary, "dim-label");
    gtk_box_append(GTK_BOX(tools), self->summary);
    self->sort_button = gtk_toggle_button_new_with_label("A→Z");
    gtk_widget_set_tooltip_text(self->sort_button,
                                "Toggle alphabetical sorting");
    g_signal_connect(self->sort_button, "toggled",
                     G_CALLBACK(on_sort_toggled), self);
    gtk_box_append(GTK_BOX(tools), self->sort_button);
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

void rh_outline_panel_free(RhOutlinePanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    clear_symbols(self);
    g_free(self);
}

GtkWidget *rh_outline_panel_get_widget(RhOutlinePanel *self) {
    return self != NULL ? self->root : NULL;
}
