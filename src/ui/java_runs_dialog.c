/*
 * reichide/ui/java_runs_dialog.c — modal saved Java-config manager.
 */
#include "reichide/ui/java_runs_dialog.h"

typedef struct {
    GtkWindow *window;
    RhJavaRuns *draft;
    RhJavaRunsSavedFunc on_saved;
    gpointer user_data;

    GtkListBox *list;
    GtkEntry *name_entry;
    GtkEntry *main_entry;
    GtkEntry *args_entry;
    GtkEntry *vm_entry;
    GtkEntry *dir_entry;
    GtkTextView *env_view;
    GtkLabel *status;
    GtkWidget *delete_button;
    gboolean refreshing;
} JavaRunsDialog;

static void set_status(JavaRunsDialog *self, const char *text,
                       gboolean error) {
    if (self->status == NULL) {
        return;
    }
    gtk_label_set_text(self->status, text != NULL ? text : "");
    if (error) {
        gtk_widget_remove_css_class(GTK_WIDGET(self->status),
                                    "rh-dialog-detail");
        gtk_widget_add_css_class(GTK_WIDGET(self->status),
                                 "rh-dialog-error");
    } else {
        gtk_widget_remove_css_class(GTK_WIDGET(self->status),
                                    "rh-dialog-error");
        gtk_widget_add_css_class(GTK_WIDGET(self->status),
                                 "rh-dialog-detail");
    }
}

static char *env_text(JavaRunsDialog *self) {
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(self->env_view);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}

static void set_env_text(JavaRunsDialog *self, const char *text) {
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(self->env_view),
                             text != NULL ? text : "", -1);
}

static void clear_rows(JavaRunsDialog *self) {
    GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(self->list));
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(self->list, child);
        child = next;
    }
}

static void update_delete_sensitivity(JavaRunsDialog *self) {
    if (self->delete_button == NULL) {
        return;
    }
    GtkListBoxRow *row = gtk_list_box_get_selected_row(self->list);
    gtk_widget_set_sensitive(self->delete_button, row != NULL);
}

static void clear_form(JavaRunsDialog *self) {
    self->refreshing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->main_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->args_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->vm_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->dir_entry), "");
    set_env_text(self, "");
    self->refreshing = FALSE;
}

static void refresh_list(JavaRunsDialog *self, gint select_index) {
    self->refreshing = TRUE;
    clear_rows(self);
    guint count = rh_java_runs_count(self->draft);
    for (guint i = 0; i < count; i++) {
        RhJavaRunView view = {0};
        if (!rh_java_runs_get(self->draft, i, &view)) {
            continue;
        }
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        gtk_widget_set_margin_start(box, 8);
        gtk_widget_set_margin_end(box, 8);
        GtkWidget *name = gtk_label_new(view.name);
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(name, "rh-dialog-title");
        GtkWidget *detail = gtk_label_new(view.main_class);
        gtk_label_set_xalign(GTK_LABEL(detail), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(detail, "rh-dialog-detail");
        gtk_box_append(GTK_BOX(box), name);
        gtk_box_append(GTK_BOX(box), detail);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-java-run-index",
                          GINT_TO_POINTER((gint)i + 1));
        gtk_list_box_append(self->list, row);
    }
    self->refreshing = FALSE;
    if (select_index >= 0 && (guint)select_index < count) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(self->list,
                                                          select_index);
        if (row != NULL) {
            gtk_list_box_select_row(self->list, row);
        }
    } else {
        gtk_list_box_unselect_all(self->list);
        clear_form(self);
        update_delete_sensitivity(self);
    }
}

static void on_row_selected(GtkListBox *list, GtkListBoxRow *row,
                            gpointer user_data) {
    (void)list;
    JavaRunsDialog *self = user_data;
    if (self->refreshing) {
        return;
    }
    update_delete_sensitivity(self);
    if (row == NULL) {
        return;
    }
    gint stored = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-java-run-index"));
    if (stored <= 0) {
        return;
    }
    RhJavaRunView view = {0};
    if (!rh_java_runs_get(self->draft, (guint)(stored - 1), &view)) {
        return;
    }
    self->refreshing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry), view.name);
    gtk_editable_set_text(GTK_EDITABLE(self->main_entry), view.main_class);
    gtk_editable_set_text(GTK_EDITABLE(self->args_entry), view.args);
    gtk_editable_set_text(GTK_EDITABLE(self->vm_entry), view.vm_args);
    gtk_editable_set_text(GTK_EDITABLE(self->dir_entry), view.working_dir);
    set_env_text(self, view.env);
    self->refreshing = FALSE;
}

static void on_new_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JavaRunsDialog *self = user_data;
    self->refreshing = TRUE;
    gtk_list_box_unselect_all(self->list);
    self->refreshing = FALSE;
    clear_form(self);
    update_delete_sensitivity(self);
    set_status(self, "Enter a name and main class, then click Save.", FALSE);
    gtk_widget_grab_focus(GTK_WIDGET(self->name_entry));
}

static void on_save_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JavaRunsDialog *self = user_data;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(self->name_entry));
    const char *main_class = gtk_editable_get_text(GTK_EDITABLE(self->main_entry));
    const char *args = gtk_editable_get_text(GTK_EDITABLE(self->args_entry));
    const char *vm_args = gtk_editable_get_text(GTK_EDITABLE(self->vm_entry));
    const char *working_dir = gtk_editable_get_text(GTK_EDITABLE(self->dir_entry));
    char *env = env_text(self);
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(self->list);
    gint stored = selected != NULL
        ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(selected),
                                            "rh-java-run-index"))
        : 0;
    GError *error = NULL;
    gboolean ok;
    gint target_index;
    if (stored > 0) {
        guint index = (guint)(stored - 1);
        ok = rh_java_runs_update(self->draft, index, name, main_class, args,
                                 vm_args, working_dir, env, &error);
        target_index = (gint)index;
    } else {
        ok = rh_java_runs_add(self->draft, name, main_class, args, vm_args,
                              working_dir, env, &error);
        target_index = (gint)rh_java_runs_count(self->draft) - 1;
    }
    g_free(env);
    if (!ok) {
        set_status(self, error != NULL ? error->message
                                       : "Invalid configuration", TRUE);
        g_clear_error(&error);
        return;
    }
    refresh_list(self, target_index);
    char *message = g_strdup_printf(stored > 0 ? "Updated '%s'." : "Added '%s'.",
                                    name);
    set_status(self, message, FALSE);
    g_free(message);
}

static void on_delete_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JavaRunsDialog *self = user_data;
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(self->list);
    if (selected == NULL) {
        return;
    }
    gint stored = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(selected), "rh-java-run-index"));
    if (stored <= 0 ||
        !rh_java_runs_remove(self->draft, (guint)(stored - 1))) {
        set_status(self, "Could not remove configuration.", TRUE);
        return;
    }
    refresh_list(self, -1);
    set_status(self, "Configuration removed.", FALSE);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JavaRunsDialog *self = user_data;
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void on_apply_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JavaRunsDialog *self = user_data;
    if (self->on_saved != NULL) {
        self->on_saved(self->draft, self->user_data);
    }
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    JavaRunsDialog *self = user_data;
    self->window = NULL;
    if (self->draft != NULL) {
        rh_java_runs_free(self->draft);
    }
    g_free(self);
}

static GtkWidget *form_row(GtkWidget *grid, int row, const char *label_text,
                           GtkWidget *field) {
    GtkWidget *label = gtk_label_new(label_text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_valign(label, GTK_ALIGN_START);
    gtk_widget_set_hexpand(field, TRUE);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), field, 1, row, 1, 1);
    return field;
}

void rh_java_runs_dialog_present(GtkWindow *parent, const RhJavaRuns *runs,
                                 RhJavaRunsSavedFunc on_saved,
                                 gpointer user_data) {
    JavaRunsDialog *self = g_new0(JavaRunsDialog, 1);
    self->draft = runs != NULL ? rh_java_runs_clone(runs) : rh_java_runs_new();
    self->on_saved = on_saved;
    self->user_data = user_data;

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "Java Run Configurations");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 760, 620);
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }

    GtkWidget *header = gtk_header_bar_new();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), self);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), cancel);
    GtkWidget *apply = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect(apply, "clicked", G_CALLBACK(on_apply_clicked), self);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), apply);
    gtk_window_set_titlebar(self->window, header);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    gtk_widget_add_css_class(list, "rh-dialog-list");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_box_append(GTK_BOX(root), scroll);
    self->list = GTK_LIST_BOX(list);
    g_signal_connect(list, "row-selected", G_CALLBACK(on_row_selected), self);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *new_button = gtk_button_new_with_label("New");
    g_signal_connect(new_button, "clicked", G_CALLBACK(on_new_clicked), self);
    gtk_box_append(GTK_BOX(buttons), new_button);
    self->delete_button = gtk_button_new_with_label("Delete");
    g_signal_connect(self->delete_button, "clicked",
                     G_CALLBACK(on_delete_clicked), self);
    gtk_widget_set_sensitive(self->delete_button, FALSE);
    gtk_box_append(GTK_BOX(buttons), self->delete_button);
    gtk_box_append(GTK_BOX(root), buttons);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_widget_set_vexpand(grid, TRUE);
    self->name_entry = GTK_ENTRY(gtk_entry_new());
    self->main_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(self->main_entry, "com.example.Main");
    self->args_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(self->args_entry, "--port 8080");
    self->vm_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(self->vm_entry, "-Xmx512m -ea");
    self->dir_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(self->dir_entry, "Defaults to workspace");
    GtkWidget *env_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(env_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(
        GTK_SCROLLED_WINDOW(env_scroll), 90);
    self->env_view = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_monospace(self->env_view, TRUE);
    gtk_text_view_set_top_margin(self->env_view, 4);
    gtk_text_view_set_bottom_margin(self->env_view, 4);
    gtk_text_view_set_left_margin(self->env_view, 6);
    gtk_text_view_set_right_margin(self->env_view, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(env_scroll),
                                  GTK_WIDGET(self->env_view));
    gtk_widget_set_size_request(env_scroll, -1, 100);
    gtk_widget_set_hexpand(env_scroll, TRUE);

    int row = 0;
    form_row(grid, row++, "Name", GTK_WIDGET(self->name_entry));
    form_row(grid, row++, "Main class", GTK_WIDGET(self->main_entry));
    form_row(grid, row++, "Program arguments", GTK_WIDGET(self->args_entry));
    form_row(grid, row++, "VM arguments", GTK_WIDGET(self->vm_entry));
    form_row(grid, row++, "Working directory", GTK_WIDGET(self->dir_entry));
    form_row(grid, row++, "Environment (KEY=VALUE per line)", env_scroll);
    gtk_box_append(GTK_BOX(root), grid);

    self->status = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(self->status, 0.0f);
    gtk_label_set_wrap(self->status, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(self->status), "rh-dialog-detail");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(self->status));

    GtkWidget *done = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(done, GTK_ALIGN_END);
    GtkWidget *save = gtk_button_new_with_label("Save");
    g_signal_connect(save, "clicked", G_CALLBACK(on_save_clicked), self);
    gtk_box_append(GTK_BOX(done), save);
    gtk_box_append(GTK_BOX(root), done);

    gtk_window_set_child(self->window, root);
    g_object_set_data_full(G_OBJECT(self->window), "rh-java-runs", self,
                           NULL);
    g_signal_connect(self->window, "destroy",
                     G_CALLBACK(on_window_destroy), self);

    refresh_list(self, -1);
    update_delete_sensitivity(self);
    gtk_window_present(self->window);
}
