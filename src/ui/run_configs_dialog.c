/*
 * reichide/ui/run_configs_dialog.c — modal saved run-config manager.
 */
#include "reichide/ui/run_configs_dialog.h"

typedef struct {
    GtkWindow *window;
    RhRunConfigs *draft;
    RhRunConfigsSavedFunc on_saved;
    gpointer user_data;

    GtkListBox *list;
    GtkEntry *name_entry;
    GtkEntry *tasks_entry;
    GtkEntry *args_entry;
    GtkLabel *status;
    GtkWidget *delete_button;
    gboolean refreshing;
} RunConfigsDialog;

static void set_status(RunConfigsDialog *self, const char *text,
                       gboolean error) {
    if (self->status == NULL) {
        return;
    }
    gtk_label_set_text(self->status, text != NULL ? text : "");
    if (error) {
        gtk_widget_remove_css_class(GTK_WIDGET(self->status), "rh-dialog-detail");
        gtk_widget_add_css_class(GTK_WIDGET(self->status), "rh-dialog-error");
    } else {
        gtk_widget_remove_css_class(GTK_WIDGET(self->status), "rh-dialog-error");
        gtk_widget_add_css_class(GTK_WIDGET(self->status), "rh-dialog-detail");
    }
}

static void clear_rows(RunConfigsDialog *self) {
    GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(self->list));
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(self->list, child);
        child = next;
    }
}

static void update_delete_sensitivity(RunConfigsDialog *self) {
    if (self->delete_button == NULL) {
        return;
    }
    GtkListBoxRow *row = gtk_list_box_get_selected_row(self->list);
    gtk_widget_set_sensitive(self->delete_button, row != NULL);
}

static void clear_form(RunConfigsDialog *self) {
    self->refreshing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->tasks_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(self->args_entry), "");
    self->refreshing = FALSE;
}

static void refresh_list(RunConfigsDialog *self, gint select_index) {
    self->refreshing = TRUE;
    clear_rows(self);
    guint count = rh_run_configs_count(self->draft);
    for (guint i = 0; i < count; i++) {
        RhRunConfigView view = {0};
        if (!rh_run_configs_get(self->draft, i, &view)) {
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
        GtkWidget *detail = NULL;
        if (view.args != NULL && view.args[0] != '\0') {
            char *line = g_strdup_printf("%s  %s", view.tasks, view.args);
            detail = gtk_label_new(line);
            g_free(line);
        } else {
            detail = gtk_label_new(view.tasks);
        }
        gtk_label_set_xalign(GTK_LABEL(detail), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(detail, "rh-dialog-detail");
        gtk_box_append(GTK_BOX(box), name);
        gtk_box_append(GTK_BOX(box), detail);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-run-index",
                          GINT_TO_POINTER((gint)i + 1));
        gtk_list_box_append(self->list, row);
    }
    self->refreshing = FALSE;
    if (select_index >= 0 && (guint)select_index < count) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(
            self->list, select_index);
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
    RunConfigsDialog *self = user_data;
    if (self->refreshing) {
        return;
    }
    update_delete_sensitivity(self);
    if (row == NULL) {
        return;
    }
    gint stored = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-run-index"));
    if (stored <= 0) {
        return;
    }
    guint index = (guint)(stored - 1);
    RhRunConfigView view = {0};
    if (!rh_run_configs_get(self->draft, index, &view)) {
        return;
    }
    self->refreshing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry), view.name);
    gtk_editable_set_text(GTK_EDITABLE(self->tasks_entry), view.tasks);
    gtk_editable_set_text(GTK_EDITABLE(self->args_entry), view.args);
    self->refreshing = FALSE;
}

static void on_new_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RunConfigsDialog *self = user_data;
    self->refreshing = TRUE;
    gtk_list_box_unselect_all(self->list);
    self->refreshing = FALSE;
    clear_form(self);
    update_delete_sensitivity(self);
    set_status(self, "Enter a name, tasks and optional Gradle arguments, "
                     "then click Save.", FALSE);
    gtk_widget_grab_focus(GTK_WIDGET(self->name_entry));
}

static void on_save_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RunConfigsDialog *self = user_data;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(self->name_entry));
    const char *tasks = gtk_editable_get_text(GTK_EDITABLE(self->tasks_entry));
    const char *args = gtk_editable_get_text(GTK_EDITABLE(self->args_entry));
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(self->list);
    gint stored = selected != NULL
        ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(selected), "rh-run-index"))
        : 0;
    GError *error = NULL;
    gboolean ok = FALSE;
    gint target_index = -1;
    if (stored > 0) {
        guint index = (guint)(stored - 1);
        ok = rh_run_configs_update(self->draft, index, name, tasks, args,
                                   &error);
        target_index = (gint)index;
    } else {
        ok = rh_run_configs_add(self->draft, name, tasks, args, &error);
        target_index = (gint)rh_run_configs_count(self->draft) - 1;
    }
    if (!ok) {
        set_status(self, error != NULL ? error->message : "Invalid configuration",
                   TRUE);
        g_clear_error(&error);
        return;
    }
    refresh_list(self, target_index);
    char *message = g_strdup_printf(stored > 0 ? "Updated '%s'." : "Added '%s'.",
                                    rh_run_configs_count(self->draft) > 0
                                        ? name : "");
    set_status(self, message, FALSE);
    g_free(message);
}

static void on_delete_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RunConfigsDialog *self = user_data;
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(self->list);
    if (selected == NULL) {
        return;
    }
    gint stored = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(selected), "rh-run-index"));
    if (stored <= 0) {
        return;
    }
    if (!rh_run_configs_remove(self->draft, (guint)(stored - 1))) {
        set_status(self, "Could not remove configuration.", TRUE);
        return;
    }
    refresh_list(self, -1);
    set_status(self, "Configuration removed.", FALSE);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RunConfigsDialog *self = user_data;
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void on_apply_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RunConfigsDialog *self = user_data;
    if (self->on_saved != NULL) {
        self->on_saved(self->draft, self->user_data);
    }
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RunConfigsDialog *self = user_data;
    self->window = NULL;
    if (self->draft != NULL) {
        rh_run_configs_free(self->draft);
    }
    g_free(self);
}

void rh_run_configs_dialog_present(GtkWindow *parent,
                                   const RhRunConfigs *configs,
                                   RhRunConfigsSavedFunc on_saved,
                                   gpointer user_data) {
    RunConfigsDialog *self = g_new0(RunConfigsDialog, 1);
    self->draft = configs != NULL ? rh_run_configs_clone(configs)
                                  : rh_run_configs_new();
    self->on_saved = on_saved;
    self->user_data = user_data;

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "Run Configurations");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 640, 520);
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

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    const char *labels[] = {"Name", "Tasks", "Gradle arguments"};
    const char *placeholders[] = {
        "e.g. Build",
        "e.g. build test, :app:hello",
        "e.g. --info --stacktrace -Pkey=value",
    };
    GtkEntry **entries[] = {&self->name_entry, &self->tasks_entry,
                            &self->args_entry};
    for (int row = 0; row < 3; row++) {
        GtkWidget *label = gtk_label_new(labels[row]);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        GtkWidget *entry = gtk_entry_new();
        gtk_widget_set_hexpand(entry, TRUE);
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholders[row]);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), entry, 1, row, 1, 1);
        *entries[row] = GTK_ENTRY(entry);
    }
    gtk_box_append(GTK_BOX(root), grid);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *new_button = gtk_button_new_with_label("New");
    g_signal_connect(new_button, "clicked", G_CALLBACK(on_new_clicked), self);
    GtkWidget *save_button = gtk_button_new_with_label("Save");
    gtk_widget_set_tooltip_text(save_button,
                                "Add a new configuration or update the selected one");
    g_signal_connect(save_button, "clicked", G_CALLBACK(on_save_clicked), self);
    GtkWidget *delete_button = gtk_button_new_with_label("Delete");
    g_signal_connect(delete_button, "clicked", G_CALLBACK(on_delete_clicked),
                     self);
    self->delete_button = delete_button;
    gtk_box_append(GTK_BOX(buttons), new_button);
    gtk_box_append(GTK_BOX(buttons), save_button);
    gtk_box_append(GTK_BOX(buttons), delete_button);
    gtk_box_append(GTK_BOX(root), buttons);

    self->status = GTK_LABEL(gtk_label_new(
        "Select a configuration to edit it, or click New to add one."));
    gtk_label_set_xalign(self->status, 0.0f);
    gtk_label_set_wrap(self->status, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(self->status), "rh-dialog-detail");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(self->status));

    gtk_window_set_child(self->window, root);
    g_signal_connect(self->list, "row-selected", G_CALLBACK(on_row_selected),
                     self);
    g_signal_connect(self->window, "destroy", G_CALLBACK(on_window_destroy),
                     self);
    refresh_list(self, rh_run_configs_count(self->draft) > 0 ? 0 : -1);
    gtk_window_present(self->window);
}
