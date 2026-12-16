/*
 * reichide/ui/new_project_dialog.c — New Project wizard implementation.
 */
#include "reichide/ui/new_project_dialog.h"

#include "reichide/core/project.h"
#include "reichide/core/util.h"
#include "reichide/ui/file_chooser.h"

#include <string.h>

typedef struct {
    gint refs;
    GtkWindow *window;
    GtkEntry *name_entry;
    GtkEntry *location_entry;
    GtkEntry *package_entry;
    GtkEntry *class_entry;
    GtkDropDown *kind_dropdown;
    GtkCheckButton *sample_check;
    GtkLabel *error_label;
    char *auto_package;
    RhNewProjectCreatedFunc on_created;
    gpointer user_data;
} NewProjectDialog;

static NewProjectDialog *dialog_ref(NewProjectDialog *self) {
    self->refs++;
    return self;
}

static void dialog_unref(NewProjectDialog *self) {
    if (self == NULL) {
        return;
    }
    self->refs--;
    if (self->refs == 0) {
        g_free(self->auto_package);
        g_free(self);
    }
}

static void set_error(NewProjectDialog *self, const char *message) {
    if (self->error_label != NULL) {
        gtk_label_set_text(self->error_label,
                           message != NULL ? message : "");
    }
}

static void update_auto_package(NewProjectDialog *self) {
    if (self == NULL || self->package_entry == NULL ||
        self->name_entry == NULL) {
        return;
    }
    const char *current = gtk_editable_get_text(
        GTK_EDITABLE(self->package_entry));
    if (current[0] != '\0' &&
        g_strcmp0(current, self->auto_package) != 0) {
        return; /* user customized the package: leave it alone */
    }
    GString *slug = g_string_new(NULL);
    const char *name = gtk_editable_get_text(GTK_EDITABLE(self->name_entry));
    for (const char *p = name != NULL ? name : ""; *p != '\0'; p++) {
        unsigned char ch = (unsigned char)*p;
        if (g_ascii_isalnum(ch)) {
            g_string_append_c(slug, g_ascii_tolower(ch));
        }
    }
    if (slug->len == 0) {
        g_string_append(slug, "demo");
    }
    char *next = g_strdup_printf("com.example.%s", slug->str);
    g_string_free(slug, TRUE);
    g_free(self->auto_package);
    self->auto_package = next;
    gtk_editable_set_text(GTK_EDITABLE(self->package_entry), next);
}

static void on_name_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    set_error(user_data, NULL);
    update_auto_package(user_data);
}

static void on_field_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    set_error(user_data, NULL);
}

static void on_browse_chosen(const char *path, gpointer user_data) {
    NewProjectDialog *self = user_data;
    if (path != NULL && self->location_entry != NULL) {
        gtk_editable_set_text(GTK_EDITABLE(self->location_entry), path);
        set_error(self, NULL);
    }
    dialog_unref(self);
}

static void on_browse_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    NewProjectDialog *self = user_data;
    if (self->location_entry == NULL) {
        return;
    }
    const char *current = gtk_editable_get_text(
        GTK_EDITABLE(self->location_entry));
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
        .title = "Choose Project Location",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_browse_chosen,
                            dialog_ref(self));
    g_free(fallback);
}

static void on_create_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    NewProjectDialog *self = user_data;
    char *name = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->name_entry)));
    char *location = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->location_entry)));
    char *package_name = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->package_entry)));
    char *main_class = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->class_entry)));
    guint kind_index = gtk_drop_down_get_selected(self->kind_dropdown);
    guint kind_count = 0;
    const char *const *labels = rh_project_kind_labels(&kind_count);
    (void)labels;
    RhProjectKind kind = (kind_index == GTK_INVALID_LIST_POSITION ||
                          kind_index >= kind_count)
                             ? RH_PROJECT_GRADLE_APP
                             : (RhProjectKind)kind_index;
    gboolean create_sample = gtk_check_button_get_active(self->sample_check);
    GError *error = NULL;
    char *project_dir = NULL;
    if (location[0] == '\0') {
        g_set_error(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Choose a location folder");
    } else if (!rh_project_create(location, name, kind, package_name,
                                  main_class, create_sample, &project_dir,
                                  &error)) {
        /* error filled by core/project */
    }
    if (error != NULL || project_dir == NULL) {
        set_error(self, error != NULL ? error->message
                                      : "Could not create project");
        g_clear_error(&error);
        g_free(project_dir);
        g_free(name);
        g_free(location);
        g_free(package_name);
        g_free(main_class);
        return;
    }
    RhNewProjectCreatedFunc callback = self->on_created;
    gpointer callback_data = self->user_data;
    char *canonical_location = g_canonicalize_filename(location, NULL);
    char *created_dir = project_dir;
    GtkWindow *window = self->window;
    g_free(name);
    g_free(location);
    g_free(package_name);
    g_free(main_class);
    gtk_window_destroy(window);
    if (callback != NULL) {
        callback(created_dir, canonical_location, callback_data);
    }
    g_free(created_dir);
    g_free(canonical_location);
}

static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    NewProjectDialog *self = user_data;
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
    NewProjectDialog *self = user_data;
    self->window = NULL;
    self->name_entry = NULL;
    self->location_entry = NULL;
    self->package_entry = NULL;
    self->class_entry = NULL;
    self->kind_dropdown = NULL;
    self->sample_check = NULL;
    self->error_label = NULL;
    dialog_unref(self);
}

static GtkWidget *make_entry(const char *value, const char *placeholder) {
    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), value != NULL ? value : "");
    if (placeholder != NULL) {
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholder);
    }
    gtk_widget_set_hexpand(entry, TRUE);
    return entry;
}

static void grid_add(GtkGrid *grid, int row, const char *label_text,
                     GtkWidget *widget) {
    GtkWidget *label = gtk_label_new(label_text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
}

void rh_new_project_dialog_present(GtkWindow *parent,
                                   const char *default_location,
                                   RhNewProjectCreatedFunc on_created,
                                   gpointer user_data) {
    NewProjectDialog *self = g_new0(NewProjectDialog, 1);
    self->refs = 1;
    self->on_created = on_created;
    self->user_data = user_data;
    self->auto_package = g_strdup("com.example.demo");

    char *fallback = NULL;
    const char *location = default_location;
    if (location == NULL || location[0] == '\0' ||
        !g_file_test(location, G_FILE_TEST_IS_DIR)) {
        if (!rh_ensure_default_workspace_dir(&fallback, NULL) ||
            fallback == NULL) {
            g_clear_pointer(&fallback, g_free);
            fallback = g_strdup(g_get_home_dir());
        }
        location = fallback;
    }

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "New Project");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 620, 460);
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

    GtkWidget *title = gtk_label_new("Create a new Java project");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "rh-dialog-title");
    gtk_box_append(GTK_BOX(root), title);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_widget_set_hexpand(grid, TRUE);

    self->name_entry = GTK_ENTRY(make_entry("", "MyProject"));
    g_signal_connect(self->name_entry, "changed",
                     G_CALLBACK(on_name_changed), self);
    grid_add(GTK_GRID(grid), 0, "Project name", GTK_WIDGET(self->name_entry));

    GtkWidget *location_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->location_entry = GTK_ENTRY(make_entry(location, "Parent folder"));
    g_signal_connect(self->location_entry, "changed",
                     G_CALLBACK(on_field_changed), self);
    GtkWidget *browse = gtk_button_new_with_label("Browse\xE2\x80\xA6");
    g_signal_connect(browse, "clicked", G_CALLBACK(on_browse_clicked), self);
    gtk_box_append(GTK_BOX(location_row), GTK_WIDGET(self->location_entry));
    gtk_box_append(GTK_BOX(location_row), browse);
    grid_add(GTK_GRID(grid), 1, "Location", location_row);

    self->kind_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    guint kind_count = 0;
    const char *const *kind_labels = rh_project_kind_labels(&kind_count);
    GtkStringList *kinds = gtk_string_list_new(NULL);
    for (guint i = 0; i < kind_count; i++) {
        gtk_string_list_append(kinds, kind_labels[i]);
    }
    gtk_drop_down_set_model(self->kind_dropdown, G_LIST_MODEL(kinds));
    g_object_unref(kinds);
    gtk_widget_set_hexpand(GTK_WIDGET(self->kind_dropdown), TRUE);
    grid_add(GTK_GRID(grid), 2, "Project type",
             GTK_WIDGET(self->kind_dropdown));

    self->package_entry = GTK_ENTRY(make_entry(
        self->auto_package, "com.example.myproject"));
    g_signal_connect(self->package_entry, "changed",
                     G_CALLBACK(on_field_changed), self);
    grid_add(GTK_GRID(grid), 3, "Java package",
             GTK_WIDGET(self->package_entry));

    self->class_entry = GTK_ENTRY(make_entry("Main", "Main"));
    g_signal_connect(self->class_entry, "changed",
                     G_CALLBACK(on_field_changed), self);
    grid_add(GTK_GRID(grid), 4, "Main class", GTK_WIDGET(self->class_entry));

    GtkWidget *sample_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    self->sample_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(
        "Create a sample source file"));
    gtk_check_button_set_active(self->sample_check, TRUE);
    gtk_box_append(GTK_BOX(sample_row), GTK_WIDGET(self->sample_check));
    grid_add(GTK_GRID(grid), 5, "Sample", sample_row);
    gtk_box_append(GTK_BOX(root), grid);

    GtkWidget *note = gtk_label_new(
        "Creates the project folder inside Location with Gradle or Eclipse "
        "project files. Existing files and folders are never overwritten.");
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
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
    GtkWidget *create = gtk_button_new_with_label("Create Project");
    gtk_widget_add_css_class(create, "suggested-action");
    g_signal_connect(create, "clicked", G_CALLBACK(on_create_clicked), self);
    g_signal_connect(self->name_entry, "activate",
                     G_CALLBACK(on_create_clicked), self);
    g_signal_connect(self->location_entry, "activate",
                     G_CALLBACK(on_create_clicked), self);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), create);
    gtk_box_append(GTK_BOX(root), buttons);

    gtk_window_set_child(self->window, root);
    gtk_window_set_default_widget(self->window, create);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
    gtk_widget_add_controller(GTK_WIDGET(self->window), keys);

    gtk_window_present(self->window);
    gtk_widget_grab_focus(GTK_WIDGET(self->name_entry));
    g_free(fallback);
}
