/*
 * reichide/ui/import_project_dialog.c — Import Project wizard implementation.
 */
#include "reichide/ui/import_project_dialog.h"

#include "reichide/core/project.h"
#include "reichide/core/util.h"
#include "reichide/ui/file_chooser.h"

#include <string.h>

typedef struct {
    gint refs;
    GtkWindow *window;
    GtkEntry *source_entry;
    GtkEntry *name_entry;
    GtkLabel *error_label;
    char *workspace;
    char *auto_name;
    RhImportProjectFunc on_imported;
    gpointer user_data;
} ImportProjectDialog;

static ImportProjectDialog *dialog_ref(ImportProjectDialog *self) {
    self->refs++;
    return self;
}

static void dialog_unref(ImportProjectDialog *self) {
    if (self == NULL) {
        return;
    }
    self->refs--;
    if (self->refs == 0) {
        g_free(self->workspace);
        g_free(self->auto_name);
        g_free(self);
    }
}

static void set_error(ImportProjectDialog *self, const char *message) {
    if (self->error_label != NULL) {
        gtk_label_set_text(self->error_label,
                           message != NULL ? message : "");
    }
}

static char *source_folder_basename(const char *text) {
    char *clean = rh_strdup_trim(text != NULL ? text : "");
    if (clean == NULL) {
        return g_strdup("");
    }
    gsize len = strlen(clean);
    while (len > 1 && clean[len - 1] == '/') {
        clean[len - 1] = '\0';
        len--;
    }
    char *base = g_path_get_basename(clean);
    g_free(clean);
    if (base == NULL || g_strcmp0(base, ".") == 0 ||
        g_strcmp0(base, "/") == 0) {
        g_free(base);
        return g_strdup("");
    }
    return base;
}

static void update_auto_name(ImportProjectDialog *self) {
    if (self == NULL || self->name_entry == NULL ||
        self->source_entry == NULL) {
        return;
    }
    const char *current = gtk_editable_get_text(
        GTK_EDITABLE(self->name_entry));
    if (current[0] != '\0' && g_strcmp0(current, self->auto_name) != 0) {
        return;
    }
    char *base = source_folder_basename(
        gtk_editable_get_text(GTK_EDITABLE(self->source_entry)));
    g_free(self->auto_name);
    self->auto_name = base;
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry),
                          base != NULL ? base : "");
}

static void on_source_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    ImportProjectDialog *self = user_data;
    set_error(self, NULL);
    update_auto_name(self);
}

static void on_name_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    set_error(user_data, NULL);
}

static void on_browse_chosen(const char *path, gpointer user_data) {
    ImportProjectDialog *self = user_data;
    if (path != NULL && self->source_entry != NULL) {
        gtk_editable_set_text(GTK_EDITABLE(self->source_entry), path);
        set_error(self, NULL);
    }
    dialog_unref(self);
}

static void on_browse_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    ImportProjectDialog *self = user_data;
    if (self->source_entry == NULL) {
        return;
    }
    const char *current = gtk_editable_get_text(
        GTK_EDITABLE(self->source_entry));
    char *fallback = NULL;
    const char *initial = current;
    if (initial == NULL || initial[0] == '\0' ||
        !g_file_test(initial, G_FILE_TEST_IS_DIR)) {
        if (!rh_ensure_default_workspace_dir(&fallback, NULL) ||
            fallback == NULL) {
            g_clear_pointer(&fallback, g_free);
            fallback = g_strdup(g_get_home_dir());
        }
        initial = fallback;
    }
    RhFileChooserOptions opts = {
        .title = "Choose Project Folder to Import",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_browse_chosen,
                            dialog_ref(self));
    g_free(fallback);
}

static void on_import_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    ImportProjectDialog *self = user_data;
    if (self->workspace == NULL || self->workspace[0] == '\0') {
        set_error(self, "Open or create a workspace before importing a project");
        return;
    }
    char *source = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->source_entry)));
    char *name = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->name_entry)));
    if (source[0] == '\0') {
        set_error(self, "Choose the project folder to import");
        g_free(source);
        g_free(name);
        gtk_widget_grab_focus(GTK_WIDGET(self->source_entry));
        return;
    }
    GError *error = NULL;
    char *project_dir = NULL;
    if (!rh_project_import(source, self->workspace, name, &project_dir,
                           &error)) {
        set_error(self, error != NULL ? error->message
                                      : "Could not import the project");
        g_clear_error(&error);
        g_free(source);
        g_free(name);
        return;
    }
    RhImportProjectFunc callback = self->on_imported;
    gpointer callback_data = self->user_data;
    char *created_dir = project_dir;
    GtkWindow *window = self->window;
    g_free(source);
    g_free(name);
    gtk_window_destroy(window);
    if (callback != NULL) {
        callback(created_dir, callback_data);
    }
    g_free(created_dir);
}

static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    ImportProjectDialog *self = user_data;
    if (keyval == GDK_KEY_Escape) {
        if (self->window != NULL) {
            gtk_window_destroy(self->window);
        }
        return TRUE;
    }
    return FALSE;
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    ImportProjectDialog *self = user_data;
    self->window = NULL;
    self->source_entry = NULL;
    self->name_entry = NULL;
    self->error_label = NULL;
    dialog_unref(self);
}

static void grid_add(GtkGrid *grid, int row, const char *label_text,
                     GtkWidget *widget) {
    GtkWidget *label = gtk_label_new(label_text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
}

void rh_import_project_dialog_present(GtkWindow *parent, const char *workspace,
                                      RhImportProjectFunc on_imported,
                                      gpointer user_data) {
    ImportProjectDialog *self = g_new0(ImportProjectDialog, 1);
    self->refs = 1;
    self->workspace = workspace != NULL && workspace[0] != '\0'
                          ? g_canonicalize_filename(workspace, NULL)
                          : NULL;
    self->auto_name = g_strdup("");
    self->on_imported = on_imported;
    self->user_data = user_data;

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "Import Project");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 640, 360);
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }
    g_signal_connect(self->window, "destroy",
                     G_CALLBACK(on_window_destroy), self);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(root, 16);
    gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 18);
    gtk_widget_set_margin_end(root, 18);

    GtkWidget *title = gtk_label_new("Import an existing project folder");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "rh-dialog-title");
    gtk_box_append(GTK_BOX(root), title);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_widget_set_hexpand(grid, TRUE);

    GtkWidget *source_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->source_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(self->source_entry), TRUE);
    gtk_entry_set_placeholder_text(self->source_entry,
                                   "Existing project folder");
    g_signal_connect(self->source_entry, "changed",
                     G_CALLBACK(on_source_changed), self);
    GtkWidget *browse = gtk_button_new_with_label("Browse\xE2\x80\xA6");
    g_signal_connect(browse, "clicked", G_CALLBACK(on_browse_clicked), self);
    gtk_box_append(GTK_BOX(source_row), GTK_WIDGET(self->source_entry));
    gtk_box_append(GTK_BOX(source_row), browse);
    grid_add(GTK_GRID(grid), 0, "Source folder", source_row);

    self->name_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(self->name_entry), TRUE);
    gtk_entry_set_placeholder_text(self->name_entry,
                                   "Folder name inside the workspace");
    g_signal_connect(self->name_entry, "changed",
                     G_CALLBACK(on_name_changed), self);
    g_signal_connect(self->name_entry, "activate",
                     G_CALLBACK(on_import_clicked), self);
    grid_add(GTK_GRID(grid), 1, "Project name", GTK_WIDGET(self->name_entry));
    gtk_box_append(GTK_BOX(root), grid);

    char *workspace_text = self->workspace != NULL
        ? g_strdup_printf("Destination workspace: %s", self->workspace)
        : g_strdup("No workspace is open. Choose Open Workspace first.");
    GtkWidget *workspace_label = gtk_label_new(workspace_text);
    g_free(workspace_text);
    gtk_label_set_xalign(GTK_LABEL(workspace_label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(workspace_label), TRUE);
    gtk_widget_add_css_class(workspace_label, "dim-label");
    gtk_box_append(GTK_BOX(root), workspace_label);

    GtkWidget *note = gtk_label_new(
        "The folder is copied into the workspace as a new project; the "
        "original folder is left unchanged. Existing destinations are never "
        "overwritten.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(root), note);

    self->error_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(self->error_label, 0.0f);
    gtk_label_set_wrap(self->error_label, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(self->error_label),
                             "rh-dialog-error");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(self->error_label));

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             self->window);
    GtkWidget *import = gtk_button_new_with_label("Import Project");
    gtk_widget_add_css_class(import, "suggested-action");
    g_signal_connect(import, "clicked", G_CALLBACK(on_import_clicked), self);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), import);
    gtk_box_append(GTK_BOX(root), buttons);

    gtk_window_set_child(self->window, root);
    gtk_window_set_default_widget(self->window, import);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
    gtk_widget_add_controller(GTK_WIDGET(self->window), keys);

    if (self->workspace == NULL) {
        set_error(self, "Open or create a workspace before importing a project");
    }
    gtk_window_present(self->window);
    gtk_widget_grab_focus(GTK_WIDGET(self->source_entry));
}
