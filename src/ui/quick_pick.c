/*
 * reichide/ui/quick_pick.c — modal fuzzy picker implementation.
 */
#include "reichide/ui/quick_pick.h"

#include "reichide/core/fuzzy.h"

#include <string.h>

typedef struct {
    char *id;
    char *title;
    char *detail;
    char *search_text;
} QuickItem;

struct _RhQuickPick {
    char *title;
    char *placeholder;
    char *empty_text;
    char *status_text;
    int width;
    int height;
    guint max_results;

    GtkWidget *window;
    GtkWidget *search;
    GtkWidget *list;
    GtkWidget *status;
    GtkWidget *scrolled;
    gboolean closed;

    GPtrArray *items; /* QuickItem* */
    RhQuickPickActivateFunc on_activate;
    gpointer activate_data;
    GDestroyNotify on_destroy;
    gpointer destroy_data;
};

RhQuickPickOptions rh_quick_pick_options_default(void) {
    RhQuickPickOptions opts = {0};
    opts.title = "Quick Pick";
    opts.placeholder = "Type to filter";
    opts.empty_text = "No matches";
    opts.width = 560;
    opts.height = 420;
    opts.max_results = 200;
    return opts;
}

static void quick_item_free(gpointer data) {
    QuickItem *item = data;
    if (item == NULL) {
        return;
    }
    g_free(item->id);
    g_free(item->title);
    g_free(item->detail);
    g_free(item->search_text);
    g_free(item);
}

static void quick_pick_free(RhQuickPick *self) {
    if (self == NULL) {
        return;
    }
    if (self->items != NULL) {
        g_ptr_array_unref(self->items);
    }
    g_free(self->title);
    g_free(self->placeholder);
    g_free(self->empty_text);
    g_free(self->status_text);
    g_free(self);
}

static void clear_rows(RhQuickPick *self) {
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

static void update_status(RhQuickPick *self, guint shown, guint total,
                          gboolean filtering) {
    if (self->status == NULL) {
        return;
    }
    if (self->status_text != NULL) {
        gtk_label_set_text(GTK_LABEL(self->status), self->status_text);
        return;
    }
    if (shown == 0) {
        gtk_label_set_text(GTK_LABEL(self->status),
                           self->empty_text != NULL ? self->empty_text : "");
        return;
    }
    char text[96];
    if (filtering) {
        g_snprintf(text, sizeof(text), "%u of %u matches", shown, total);
    } else {
        g_snprintf(text, sizeof(text), "%u item%s", total,
                   total == 1 ? "" : "s");
    }
    gtk_label_set_text(GTK_LABEL(self->status), text);
}

static void ensure_row_visible(RhQuickPick *self, GtkWidget *row) {
    if (self == NULL || self->scrolled == NULL || row == NULL) {
        return;
    }
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scrolled));
    if (adj == NULL) {
        return;
    }
    graphene_rect_t bounds;
    if (!gtk_widget_compute_bounds(row, self->list, &bounds)) {
        return;
    }
    double top = bounds.origin.y;
    double bottom = top + bounds.size.height;
    double value = gtk_adjustment_get_value(adj);
    double page = gtk_adjustment_get_page_size(adj);
    if (top < value) {
        gtk_adjustment_set_value(adj, top);
    } else if (page > 0.0 && bottom > value + page) {
        double target = bottom - page;
        gtk_adjustment_set_value(adj, target > 0.0 ? target : 0.0);
    }
}

static void select_row(RhQuickPick *self, GtkListBoxRow *row) {
    if (self == NULL || self->list == NULL) {
        return;
    }
    if (row == NULL) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(self->list));
        return;
    }
    gtk_list_box_select_row(GTK_LIST_BOX(self->list), row);
    ensure_row_visible(self, GTK_WIDGET(row));
}

static GtkListBoxRow *first_visible_row(RhQuickPick *self) {
    if (self->list == NULL) {
        return NULL;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(self->list);
         child != NULL; child = gtk_widget_get_next_sibling(child)) {
        if (gtk_widget_get_visible(child) &&
            GTK_IS_LIST_BOX_ROW(child)) {
            return GTK_LIST_BOX_ROW(child);
        }
    }
    return NULL;
}

static void add_row(RhQuickPick *self, guint item_index) {
    QuickItem *item = g_ptr_array_index(self->items, item_index);
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(box, 8);
    gtk_widget_set_margin_end(box, 8);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    GtkWidget *title = gtk_label_new(item->title != NULL ? item->title : "");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_selectable(GTK_LABEL(title), FALSE);
    gtk_widget_add_css_class(title, "rh-dialog-title");
    gtk_box_append(GTK_BOX(box), title);
    if (item->detail != NULL && item->detail[0] != '\0') {
        GtkWidget *detail = gtk_label_new(item->detail);
        gtk_label_set_xalign(GTK_LABEL(detail), 1.0f);
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_START);
        gtk_label_set_selectable(GTK_LABEL(detail), FALSE);
        gtk_widget_add_css_class(detail, "rh-dialog-detail");
        gtk_widget_set_hexpand(detail, TRUE);
        gtk_box_append(GTK_BOX(box), detail);
    } else {
        gtk_widget_set_hexpand(title, TRUE);
    }
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data(G_OBJECT(row), "rh-item-index",
                      GUINT_TO_POINTER(item_index + 1));
    gtk_list_box_append(GTK_LIST_BOX(self->list), row);
}

typedef struct {
    int score;
    guint index;
} RankedItem;

static int compare_ranked(gconstpointer a, gconstpointer b) {
    const RankedItem *left = *(const RankedItem *const *)a;
    const RankedItem *right = *(const RankedItem *const *)b;
    if (left->score != right->score) {
        return right->score - left->score;
    }
    return (int)left->index - (int)right->index;
}

void rh_quick_pick_refresh(RhQuickPick *self) {
    if (self == NULL || self->closed || self->list == NULL) {
        return;
    }
    clear_rows(self);
    const char *query = self->search != NULL
                            ? gtk_editable_get_text(GTK_EDITABLE(self->search))
                            : "";
    gboolean filtering = query != NULL && query[0] != '\0';
    guint total = self->items != NULL ? self->items->len : 0;
    guint shown = 0;
    if (total > 0) {
        if (!filtering) {
            for (guint i = 0; i < total && shown < self->max_results; i++) {
                add_row(self, i);
                shown++;
            }
        } else {
            GPtrArray *ranked = g_ptr_array_new();
            for (guint i = 0; i < total; i++) {
                QuickItem *item = g_ptr_array_index(self->items, i);
                int score = rh_fuzzy_score(query, item->search_text);
                if (score < 0) {
                    continue;
                }
                RankedItem *entry = g_new(RankedItem, 1);
                entry->score = score;
                entry->index = i;
                g_ptr_array_add(ranked, entry);
            }
            g_ptr_array_sort(ranked, compare_ranked);
            for (guint i = 0; i < ranked->len && shown < self->max_results;
                 i++) {
                RankedItem *entry = g_ptr_array_index(ranked, i);
                add_row(self, entry->index);
                shown++;
                g_free(entry);
            }
            for (guint i = shown; i < ranked->len; i++) {
                g_free(g_ptr_array_index(ranked, i));
            }
            g_ptr_array_unref(ranked);
        }
    }
    select_row(self, first_visible_row(self));
    update_status(self, shown, total, filtering);
}

void rh_quick_pick_add(RhQuickPick *self, const char *id, const char *title,
                       const char *detail, const char *search_text) {
    if (self == NULL || self->closed || self->items == NULL) {
        return;
    }
    QuickItem *item = g_new0(QuickItem, 1);
    item->id = g_strdup(id != NULL ? id : "");
    item->title = g_strdup(title != NULL ? title : "");
    item->detail = g_strdup(detail != NULL ? detail : "");
    if (search_text != NULL) {
        item->search_text = g_strdup(search_text);
    } else {
        item->search_text = g_strdup_printf("%s %s", item->title,
                                            item->detail);
    }
    g_ptr_array_add(self->items, item);
}

void rh_quick_pick_clear(RhQuickPick *self) {
    if (self == NULL || self->closed) {
        return;
    }
    clear_rows(self);
    if (self->items != NULL) {
        g_ptr_array_set_size(self->items, 0);
    }
    update_status(self, 0, 0, FALSE);
}

void rh_quick_pick_set_status(RhQuickPick *self, const char *text) {
    if (self == NULL || self->closed) {
        return;
    }
    g_free(self->status_text);
    self->status_text = text != NULL ? g_strdup(text) : NULL;
    if (self->status != NULL) {
        if (self->status_text != NULL) {
            gtk_label_set_text(GTK_LABEL(self->status), self->status_text);
        } else {
            rh_quick_pick_refresh(self);
        }
    }
}

void rh_quick_pick_set_empty_text(RhQuickPick *self, const char *text) {
    if (self == NULL || self->closed) {
        return;
    }
    g_free(self->empty_text);
    self->empty_text = g_strdup(text != NULL ? text : "");
}

static void activate_row(RhQuickPick *self, GtkListBoxRow *row) {
    if (self == NULL || row == NULL || self->closed) {
        return;
    }
    guint stored = GPOINTER_TO_UINT(
        g_object_get_data(G_OBJECT(row), "rh-item-index"));
    if (stored == 0 || self->items == NULL || stored > self->items->len) {
        return;
    }
    QuickItem *item = g_ptr_array_index(self->items, stored - 1);
    char *id = g_strdup(item->id);
    RhQuickPickActivateFunc callback = self->on_activate;
    gpointer data = self->activate_data;
    if (callback != NULL) {
        callback(id, data);
    }
    g_free(id);
    if (!self->closed && self->window != NULL) {
        gtk_window_destroy(GTK_WINDOW(self->window));
    }
}

static void activate_selected(RhQuickPick *self) {
    if (self == NULL || self->list == NULL) {
        return;
    }
    GtkListBoxRow *row = gtk_list_box_get_selected_row(
        GTK_LIST_BOX(self->list));
    if (row == NULL || !gtk_widget_get_visible(GTK_WIDGET(row))) {
        row = first_visible_row(self);
    }
    if (row != NULL) {
        activate_row(self, row);
    }
}

static GtkListBoxRow *move_selection(RhQuickPick *self, int delta) {
    if (self == NULL || self->list == NULL) {
        return NULL;
    }
    GtkListBoxRow *current = gtk_list_box_get_selected_row(
        GTK_LIST_BOX(self->list));
    GtkWidget *target = NULL;
    if (current == NULL) {
        if (delta < 0) {
            for (GtkWidget *child = gtk_widget_get_last_child(self->list);
                 child != NULL; child = gtk_widget_get_prev_sibling(child)) {
                if (gtk_widget_get_visible(child) &&
                    GTK_IS_LIST_BOX_ROW(child)) {
                    target = child;
                    break;
                }
            }
        } else {
            target = GTK_WIDGET(first_visible_row(self));
        }
    } else {
        int remaining = delta < 0 ? -delta : delta;
        int step = delta < 0 ? -1 : 1;
        GtkWidget *cursor = GTK_WIDGET(current);
        while (remaining > 0) {
            GtkWidget *next = step < 0
                ? gtk_widget_get_prev_sibling(cursor)
                : gtk_widget_get_next_sibling(cursor);
            if (next == NULL) {
                break;
            }
            cursor = next;
            if (gtk_widget_get_visible(cursor) &&
                GTK_IS_LIST_BOX_ROW(cursor)) {
                remaining--;
            }
        }
        if (cursor != NULL && gtk_widget_get_visible(cursor) &&
            GTK_IS_LIST_BOX_ROW(cursor)) {
            target = cursor;
        } else {
            target = GTK_WIDGET(current);
        }
    }
    if (target == NULL) {
        return NULL;
    }
    GtkListBoxRow *row = GTK_LIST_BOX_ROW(target);
    select_row(self, row);
    return row;
}

static gboolean on_window_key(GtkEventControllerKey *controller,
                              guint keyval, guint keycode,
                              GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    RhQuickPick *self = user_data;
    if (self == NULL || self->closed) {
        return FALSE;
    }
    switch (keyval) {
    case GDK_KEY_Escape:
        if (self->window != NULL) {
            gtk_window_destroy(GTK_WINDOW(self->window));
        }
        return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        move_selection(self, -1);
        return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        move_selection(self, 1);
        return TRUE;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
        move_selection(self, -8);
        return TRUE;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
        move_selection(self, 8);
        return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        activate_selected(self);
        return TRUE;
    default:
        return FALSE;
    }
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer user_data) {
    (void)list;
    activate_row(user_data, row);
}

static void on_search_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    rh_quick_pick_refresh(user_data);
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhQuickPick *self = user_data;
    self->closed = TRUE;
    self->window = NULL;
    self->search = NULL;
    self->list = NULL;
    self->status = NULL;
    self->scrolled = NULL;
    GDestroyNotify callback = self->on_destroy;
    gpointer data = self->destroy_data;
    self->on_destroy = NULL;
    if (callback != NULL) {
        callback(data);
    }
    quick_pick_free(self);
}

RhQuickPick *rh_quick_pick_new(GtkWindow *parent,
                               const RhQuickPickOptions *options) {
    RhQuickPickOptions opts = options != NULL ? *options
                                              : rh_quick_pick_options_default();
    RhQuickPick *self = g_new0(RhQuickPick, 1);
    if (opts.title == NULL) {
        opts.title = "Quick Pick";
    }
    if (opts.placeholder == NULL) {
        opts.placeholder = "Type to filter";
    }
    if (opts.empty_text == NULL) {
        opts.empty_text = "No matches";
    }
    self->title = g_strdup(opts.title);
    self->placeholder = g_strdup(opts.placeholder);
    self->empty_text = g_strdup(opts.empty_text);
    self->width = opts.width > 0 ? opts.width : 560;
    self->height = opts.height > 0 ? opts.height : 420;
    self->max_results = opts.max_results > 0 ? opts.max_results : 200;
    self->items = g_ptr_array_new_with_free_func(quick_item_free);

    self->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(self->window), self->title);
    if (parent != NULL) {
        gtk_window_set_transient_for(GTK_WINDOW(self->window), parent);
    }
    gtk_window_set_modal(GTK_WINDOW(self->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(self->window), self->width,
                                self->height);
    gtk_widget_add_css_class(self->window, "rh-quick-pick");

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);
    GtkWidget *search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search),
                                          self->placeholder);
    gtk_box_append(GTK_BOX(root), search);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    gtk_widget_add_css_class(list, "rh-dialog-list");
    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scrolled, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
    gtk_box_append(GTK_BOX(root), scrolled);
    GtkWidget *status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(status), 0.0f);
    gtk_widget_add_css_class(status, "rh-dialog-detail");
    gtk_box_append(GTK_BOX(root), status);
    gtk_window_set_child(GTK_WINDOW(self->window), root);

    self->search = search;
    self->list = list;
    self->scrolled = scrolled;
    self->status = status;

    g_signal_connect(search, "changed", G_CALLBACK(on_search_changed), self);
    g_signal_connect(list, "row-activated", G_CALLBACK(on_row_activated),
                     self);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_window_key), self);
    gtk_widget_add_controller(self->window, keys);
    g_signal_connect(self->window, "destroy", G_CALLBACK(on_window_destroy),
                     self);
    return self;
}

void rh_quick_pick_present(RhQuickPick *self,
                           RhQuickPickActivateFunc on_activate,
                           gpointer user_data, GDestroyNotify on_destroy,
                           gpointer destroy_data) {
    if (self == NULL) {
        return;
    }
    self->on_activate = on_activate;
    self->activate_data = user_data;
    self->on_destroy = on_destroy;
    self->destroy_data = destroy_data;
    rh_quick_pick_refresh(self);
    gtk_window_present(GTK_WINDOW(self->window));
    if (self->search != NULL) {
        gtk_widget_grab_focus(self->search);
    }
}
