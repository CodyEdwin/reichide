/*
 * reichide/ui/file_chooser.c — local directory/file chooser for ReichIDE.
 */
#include "reichide/ui/file_chooser.h"

#include "reichide/core/fileops.h"
#include "reichide/core/util.h"

#include <string.h>

typedef struct {
    char *name;
    gboolean is_dir;
} FsEntry;

typedef struct {
    GtkWindow *window;
    RhFileChooserMode mode;
    RhFileChooserCallback callback;
    gpointer user_data;
    gboolean finished;

    GtkWidget *list;
    GtkWidget *list_overlay;
    GtkWidget *popover;
    GtkEntry *location_entry;
    GtkEntry *name_entry;
    GtkWidget *name_box;
    GtkWidget *new_folder_box;
    GtkEntry *new_folder_entry;
    GtkWidget *accept_button;
    GtkWidget *error_label;
    GtkCheckButton *hidden_check;

    char *current_dir;
    char *base_accept_label;
    char *overwrite_path;
} FileChooser;

static void fs_entry_free(gpointer data) {
    FsEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->name);
    g_free(entry);
}

static int compare_entries(gconstpointer a, gconstpointer b) {
    const FsEntry *left = *(const FsEntry *const *)a;
    const FsEntry *right = *(const FsEntry *const *)b;
    if (left->is_dir != right->is_dir) {
        return left->is_dir ? -1 : 1;
    }
    char *fa = g_utf8_casefold(left->name, -1);
    char *fb = g_utf8_casefold(right->name, -1);
    int cmp = g_strcmp0(fa, fb);
    g_free(fa);
    g_free(fb);
    if (cmp != 0) {
        return cmp;
    }
    return g_strcmp0(left->name, right->name);
}

static void clear_overwrite(FileChooser *self) {
    if (self->overwrite_path == NULL) {
        return;
    }
    g_clear_pointer(&self->overwrite_path, g_free);
    if (self->accept_button != NULL) {
        gtk_button_set_label(GTK_BUTTON(self->accept_button),
                             self->base_accept_label);
    }
}

static void set_error(FileChooser *self, const char *message) {
    if (self->error_label != NULL) {
        gtk_label_set_text(GTK_LABEL(self->error_label),
                           message != NULL ? message : "");
    }
}

static void clear_rows(FileChooser *self) {
    GtkWidget *child = gtk_widget_get_first_child(self->list);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(self->list), child);
        child = next;
    }
}

static gboolean load_directory(FileChooser *self, const char *path,
                               gboolean report_error) {
    char *canonical = g_canonicalize_filename(
        path != NULL && path[0] != '\0' ? path : g_get_home_dir(), NULL);
    if (!g_file_test(canonical, G_FILE_TEST_IS_DIR)) {
        if (report_error) {
            char *message = g_strdup_printf("Not a folder: %s", canonical);
            set_error(self, message);
            g_free(message);
        }
        g_free(canonical);
        return FALSE;
    }
    GError *error = NULL;
    GDir *dir = g_dir_open(canonical, 0, &error);
    if (dir == NULL) {
        if (report_error) {
            char *message = g_strdup_printf("Cannot open folder: %s",
                                            error != NULL ? error->message
                                                          : "unknown error");
            set_error(self, message);
            g_free(message);
        }
        g_clear_error(&error);
        g_free(canonical);
        return FALSE;
    }
    gboolean show_hidden = self->hidden_check != NULL &&
                           gtk_check_button_get_active(self->hidden_check);
    GPtrArray *entries = g_ptr_array_new_with_free_func(fs_entry_free);
    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
        if (name[0] == '.' && name[1] == '\0') {
            continue;
        }
        if (name[0] == '.' && name[1] == '.' && name[2] == '\0') {
            continue;
        }
        if (name[0] == '.' && !show_hidden) {
            continue;
        }
        char *full = g_build_filename(canonical, name, NULL);
        gboolean is_dir = g_file_test(full, G_FILE_TEST_IS_DIR);
        g_free(full);
        if (!is_dir && self->mode == RH_FILE_CHOOSER_FOLDER) {
            continue;
        }
        FsEntry *entry = g_new0(FsEntry, 1);
        entry->name = g_strdup(name);
        entry->is_dir = is_dir;
        g_ptr_array_add(entries, entry);
    }
    g_dir_close(dir);
    if (entries->len > 1) {
        g_ptr_array_sort(entries, compare_entries);
    }
    clear_rows(self);
    for (guint i = 0; i < entries->len; i++) {
        FsEntry *entry = g_ptr_array_index(entries, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        gtk_widget_set_margin_start(box, 8);
        gtk_widget_set_margin_end(box, 8);
        GtkWidget *icon = gtk_image_new_from_icon_name(
            entry->is_dir ? "folder" : "text-x-generic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
        gtk_box_append(GTK_BOX(box), icon);
        GtkWidget *label = gtk_label_new(entry->name);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_box_append(GTK_BOX(box), label);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data_full(G_OBJECT(row), "rh-name",
                               g_strdup(entry->name), g_free);
        g_object_set_data(G_OBJECT(row), "rh-dir",
                          GINT_TO_POINTER(entry->is_dir ? 1 : 0));
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
    }
    g_ptr_array_unref(entries);
    g_free(self->current_dir);
    self->current_dir = canonical;
    gtk_editable_set_text(GTK_EDITABLE(self->location_entry),
                          self->current_dir);
    set_error(self, NULL);
    clear_overwrite(self);
    return TRUE;
}

static void hide_new_folder_prompt(FileChooser *self) {
    if (self == NULL) {
        return;
    }
    if (self->new_folder_box != NULL) {
        gtk_widget_set_visible(self->new_folder_box, FALSE);
    }
    if (self->new_folder_entry != NULL) {
        gtk_editable_set_text(GTK_EDITABLE(self->new_folder_entry), "");
    }
}

static void show_new_folder_prompt(FileChooser *self) {
    if (self == NULL || self->new_folder_box == NULL ||
        self->new_folder_entry == NULL || self->current_dir == NULL) {
        return;
    }
    if (self->popover != NULL &&
        gtk_widget_get_visible(self->popover)) {
        gtk_popover_popdown(GTK_POPOVER(self->popover));
    }
    set_error(self, NULL);
    clear_overwrite(self);
    gtk_editable_set_text(GTK_EDITABLE(self->new_folder_entry), "");
    gtk_widget_set_visible(self->new_folder_box, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(self->new_folder_entry));
}

static void select_entry_by_name(FileChooser *self, const char *name) {
    if (self == NULL || self->list == NULL || name == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(self->list);
    while (child != NULL) {
        if (GTK_IS_LIST_BOX_ROW(child)) {
            const char *entry_name =
                g_object_get_data(G_OBJECT(child), "rh-name");
            if (g_strcmp0(entry_name, name) == 0) {
                gtk_list_box_select_row(GTK_LIST_BOX(self->list),
                                        GTK_LIST_BOX_ROW(child));
                break;
            }
        }
        child = gtk_widget_get_next_sibling(child);
    }
}

static void on_new_folder_create(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    FileChooser *self = user_data;
    if (self == NULL || self->current_dir == NULL ||
        self->new_folder_entry == NULL) {
        return;
    }
    char *name = rh_strdup_trim(gtk_editable_get_text(
        GTK_EDITABLE(self->new_folder_entry)));
    GError *error = NULL;
    if (name == NULL || !rh_fileops_validate_name(name, &error)) {
        set_error(self, error != NULL ? error->message
                                      : "Invalid folder name");
        g_clear_error(&error);
        g_free(name);
        gtk_widget_grab_focus(GTK_WIDGET(self->new_folder_entry));
        return;
    }
    char *path = g_build_filename(self->current_dir, name, NULL);
    if (!rh_fileops_create_dir(path, &error)) {
        set_error(self, error != NULL ? error->message
                                      : "Could not create folder");
        g_clear_error(&error);
        g_free(path);
        g_free(name);
        gtk_editable_select_region(GTK_EDITABLE(self->new_folder_entry),
                                   0, -1);
        gtk_widget_grab_focus(GTK_WIDGET(self->new_folder_entry));
        return;
    }
    g_free(path);
    gtk_widget_set_visible(self->new_folder_box, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(self->new_folder_entry), "");
    if (load_directory(self, self->current_dir, TRUE)) {
        select_entry_by_name(self, name);
    }
    g_free(name);
}

static void on_new_folder_cancelled(GtkButton *button, gpointer user_data) {
    (void)button;
    FileChooser *self = user_data;
    hide_new_folder_prompt(self);
    set_error(self, NULL);
}

static void on_new_folder_button_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    show_new_folder_prompt(user_data);
}

static void on_new_folder_menu_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    show_new_folder_prompt(user_data);
}

static void on_list_right_click(GtkGestureClick *gesture, int n_press,
                                double x, double y, gpointer user_data) {
    FileChooser *self = user_data;
    if (n_press != 1 || self == NULL) {
        return;
    }
    gtk_gesture_set_state(GTK_GESTURE(gesture),
                          GTK_EVENT_SEQUENCE_CLAIMED);
    if (self->popover == NULL || self->list_overlay == NULL) {
        return;
    }
    GdkRectangle rect = {(int)x, (int)y, 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(self->popover), &rect);
    gtk_popover_popup(GTK_POPOVER(self->popover));
}

static void finish_chooser(FileChooser *self, const char *path) {
    if (self == NULL || self->finished) {
        return;
    }
    self->finished = TRUE;
    RhFileChooserCallback callback = self->callback;
    gpointer data = self->user_data;
    self->callback = NULL;
    char *result = path != NULL ? g_strdup(path) : NULL;
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
    if (callback != NULL) {
        callback(result, data);
    }
    g_free(result);
}

static char *selected_path(FileChooser *self) {
    GtkListBoxRow *row = gtk_list_box_get_selected_row(
        GTK_LIST_BOX(self->list));
    if (row == NULL) {
        return NULL;
    }
    const char *name = g_object_get_data(G_OBJECT(row), "rh-name");
    gboolean is_dir = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-dir")) != 0;
    if (name == NULL) {
        return NULL;
    }
    if (self->mode == RH_FILE_CHOOSER_FOLDER && !is_dir) {
        return NULL;
    }
    return g_build_filename(self->current_dir, name, NULL);
}

static void accept_chooser(FileChooser *self) {
    if (self == NULL) {
        return;
    }
    if (self->mode == RH_FILE_CHOOSER_FOLDER) {
        char *selected = selected_path(self);
        char *path = selected != NULL ? selected
                                      : g_strdup(self->current_dir);
        finish_chooser(self, path);
        g_free(path);
        return;
    }
    char *name = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(self->name_entry)));
    if (name == NULL || name[0] == '\0') {
        set_error(self, "Enter a file name");
        g_free(name);
        gtk_widget_grab_focus(GTK_WIDGET(self->name_entry));
        return;
    }
    char *path = g_path_is_absolute(name)
                     ? g_canonicalize_filename(name, NULL)
                     : g_build_filename(self->current_dir, name, NULL);
    if (self->mode == RH_FILE_CHOOSER_OPEN_FILE) {
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            char *message = g_strdup_printf("File not found: %s", name);
            set_error(self, message);
            g_free(message);
            g_free(path);
            g_free(name);
            return;
        }
        finish_chooser(self, path);
        g_free(path);
        g_free(name);
        return;
    }
    /* Save mode: validate a single filename (or absolute existing path). */
    GError *error = NULL;
    char *base = g_path_get_basename(name);
    if (!g_path_is_absolute(name) &&
        !rh_fileops_validate_name(base, &error)) {
        set_error(self, error != NULL ? error->message : "Invalid file name");
        g_clear_error(&error);
        g_free(base);
        g_free(path);
        g_free(name);
        return;
    }
    if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
        set_error(self, "A folder with that name already exists");
        g_free(base);
        g_free(path);
        g_free(name);
        return;
    }
    if (g_file_test(path, G_FILE_TEST_EXISTS) &&
        g_strcmp0(self->overwrite_path, path) != 0) {
        g_free(self->overwrite_path);
        self->overwrite_path = g_strdup(path);
        gtk_button_set_label(GTK_BUTTON(self->accept_button), "Replace");
        char *message = g_strdup_printf(
            "File exists — press Replace to overwrite %s", base);
        set_error(self, message);
        g_free(message);
        g_free(base);
        g_free(path);
        g_free(name);
        return;
    }
    g_free(base);
    finish_chooser(self, path);
    g_free(path);
    g_free(name);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    finish_chooser(user_data, NULL);
}

static void on_accept_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    accept_chooser(user_data);
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer user_data) {
    (void)list;
    FileChooser *self = user_data;
    const char *name = g_object_get_data(G_OBJECT(row), "rh-name");
    gboolean is_dir = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-dir")) != 0;
    if (name == NULL) {
        return;
    }
    if (is_dir) {
        char *full = g_build_filename(self->current_dir, name, NULL);
        load_directory(self, full, TRUE);
        g_free(full);
        return;
    }
    gtk_editable_set_text(GTK_EDITABLE(self->name_entry), name);
    clear_overwrite(self);
    if (self->mode == RH_FILE_CHOOSER_OPEN_FILE) {
        accept_chooser(self);
    }
}

static void on_row_selected(GtkListBox *list, GtkListBoxRow *row,
                            gpointer user_data) {
    (void)list;
    FileChooser *self = user_data;
    clear_overwrite(self);
    set_error(self, NULL);
    if (row == NULL || self->mode == RH_FILE_CHOOSER_FOLDER) {
        return;
    }
    const char *name = g_object_get_data(G_OBJECT(row), "rh-name");
    gboolean is_dir = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-dir")) != 0;
    if (name != NULL && !is_dir) {
        gtk_editable_set_text(GTK_EDITABLE(self->name_entry), name);
    }
}

static void navigate_from_location(FileChooser *self) {
    const char *text = gtk_editable_get_text(
        GTK_EDITABLE(self->location_entry));
    if (!load_directory(self, text, TRUE)) {
        gtk_editable_set_text(GTK_EDITABLE(self->location_entry),
                              self->current_dir);
    }
}

static void on_location_activate(GtkEntry *entry, gpointer user_data) {
    (void)entry;
    navigate_from_location(user_data);
}

static void on_up_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    FileChooser *self = user_data;
    char *parent = rh_path_dirname(self->current_dir);
    load_directory(self, parent, TRUE);
    g_free(parent);
}

static void on_places_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    FileChooser *self = user_data;
    GtkWidget *stack = g_object_get_data(G_OBJECT(button), "rh-stack");
    int which = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),
                                                  "rh-place"));
    const char *target = NULL;
    char *allocated = NULL;
    switch (which) {
    case 0:
        target = g_get_home_dir();
        break;
    case 1: {
        if (!rh_ensure_default_workspace_dir(&allocated, NULL) ||
            allocated == NULL) {
            g_clear_pointer(&allocated, g_free);
            allocated = g_strdup(g_get_home_dir());
        }
        target = allocated;
        break;
    }
    default:
        target = "/";
        break;
    }
    (void)stack;
    load_directory(self, target, TRUE);
    g_free(allocated);
}

static void on_hidden_toggled(GtkCheckButton *button, gpointer user_data) {
    (void)button;
    FileChooser *self = user_data;
    if (self->current_dir != NULL) {
        load_directory(self, self->current_dir, TRUE);
    }
}

static void on_name_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    FileChooser *self = user_data;
    clear_overwrite(self);
    if (self->error_label != NULL) {
        const char *text = gtk_label_get_text(GTK_LABEL(self->error_label));
        if (text != NULL && strstr(text, "File exists") != NULL) {
            set_error(self, NULL);
        }
    }
}

static gboolean on_chooser_key(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    FileChooser *self = user_data;
    if (keyval == GDK_KEY_Escape) {
        if (self->popover != NULL &&
            gtk_widget_get_visible(self->popover)) {
            gtk_popover_popdown(GTK_POPOVER(self->popover));
            return TRUE;
        }
        if (self->new_folder_box != NULL &&
            gtk_widget_get_visible(self->new_folder_box)) {
            hide_new_folder_prompt(self);
            set_error(self, NULL);
            return TRUE;
        }
        finish_chooser(self, NULL);
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *toolbar_button(const char *label, const char *tooltip) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "rh-find-button");
    if (tooltip != NULL) {
        gtk_widget_set_tooltip_text(button, tooltip);
    }
    return button;
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    FileChooser *self = user_data;
    self->window = NULL;
    if (self->callback != NULL) {
        RhFileChooserCallback callback = self->callback;
        gpointer data = self->user_data;
        self->callback = NULL;
        callback(NULL, data);
    }
    g_free(self->current_dir);
    g_free(self->base_accept_label);
    g_free(self->overwrite_path);
    g_free(self);
}

void rh_file_chooser_present(GtkWindow *parent,
                             const RhFileChooserOptions *options,
                             RhFileChooserCallback callback,
                             gpointer user_data) {
    RhFileChooserOptions opts = {0};
    if (options != NULL) {
        opts = *options;
    }
    const char *title = opts.title != NULL ? opts.title
        : opts.mode == RH_FILE_CHOOSER_FOLDER ? "Choose Folder"
        : opts.mode == RH_FILE_CHOOSER_OPEN_FILE ? "Open File" : "Save File As";
    const char *base_label = opts.accept_label != NULL ? opts.accept_label
        : opts.mode == RH_FILE_CHOOSER_FOLDER ? "Select"
        : opts.mode == RH_FILE_CHOOSER_OPEN_FILE ? "Open" : "Save";

    FileChooser *self = g_new0(FileChooser, 1);
    self->mode = opts.mode;
    self->callback = callback;
    self->user_data = user_data;
    self->base_accept_label = g_strdup(base_label);

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, title);
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 680, 500);
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }

    GtkWidget *header = gtk_header_bar_new();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), self);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), cancel);
    self->accept_button = gtk_button_new_with_label(base_label);
    gtk_widget_add_css_class(self->accept_button, "suggested-action");
    g_signal_connect(self->accept_button, "clicked",
                     G_CALLBACK(on_accept_clicked), self);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), self->accept_button);
    gtk_window_set_titlebar(self->window, header);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 10);
    gtk_widget_set_margin_bottom(root, 10);
    gtk_widget_set_margin_start(root, 10);
    gtk_widget_set_margin_end(root, 10);

    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *up = gtk_button_new_with_label("↑");
    gtk_widget_add_css_class(up, "rh-find-button");
    gtk_widget_set_tooltip_text(up, "Parent folder");
    g_signal_connect(up, "clicked", G_CALLBACK(on_up_clicked), self);
    gtk_box_append(GTK_BOX(nav), up);
    const char *place_labels[] = {"Home", "Workspace", "Root"};
    for (int i = 0; i < 3; i++) {
        GtkWidget *place = toolbar_button(place_labels[i],
                                          "Jump to this folder");
        g_object_set_data(G_OBJECT(place), "rh-place", GINT_TO_POINTER(i));
        g_signal_connect(place, "clicked", G_CALLBACK(on_places_clicked),
                         self);
        gtk_box_append(GTK_BOX(nav), place);
    }
    self->location_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(self->location_entry), TRUE);
    gtk_entry_set_placeholder_text(self->location_entry, "Folder path");
    g_signal_connect(self->location_entry, "activate",
                     G_CALLBACK(on_location_activate), self);
    gtk_box_append(GTK_BOX(nav), GTK_WIDGET(self->location_entry));
    GtkWidget *go = toolbar_button("Go", "Open the typed folder");
    g_signal_connect_swapped(go, "clicked",
                             G_CALLBACK(navigate_from_location), self);
    gtk_box_append(GTK_BOX(nav), go);
    gtk_box_append(GTK_BOX(root), nav);

    if (self->mode != RH_FILE_CHOOSER_FOLDER) {
        self->name_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *name_label = gtk_label_new("Name");
        gtk_label_set_xalign(GTK_LABEL(name_label), 0.0f);
        self->name_entry = GTK_ENTRY(gtk_entry_new());
        gtk_widget_set_hexpand(GTK_WIDGET(self->name_entry), TRUE);
        gtk_entry_set_placeholder_text(self->name_entry,
                                       self->mode == RH_FILE_CHOOSER_OPEN_FILE
                                           ? "File name"
                                           : "New file name");
        if (opts.initial_name != NULL) {
            gtk_editable_set_text(GTK_EDITABLE(self->name_entry),
                                  opts.initial_name);
        }
        g_signal_connect(self->name_entry, "changed",
                         G_CALLBACK(on_name_changed), self);
        g_signal_connect(self->name_entry, "activate",
                         G_CALLBACK(on_accept_clicked), self);
        gtk_box_append(GTK_BOX(self->name_box), name_label);
        gtk_box_append(GTK_BOX(self->name_box), GTK_WIDGET(self->name_entry));
        gtk_box_append(GTK_BOX(root), self->name_box);
    }

    /* Inline "New Folder" prompt toggled from the right-click menu or the
     * footer button; typing a name and pressing Enter creates the folder in
     * the folder currently being browsed. */
    self->new_folder_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(self->new_folder_box, "rh-new-folder-row");
    GtkWidget *new_folder_label = gtk_label_new("New folder");
    gtk_label_set_xalign(GTK_LABEL(new_folder_label), 0.0f);
    self->new_folder_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(self->new_folder_entry), TRUE);
    gtk_entry_set_placeholder_text(self->new_folder_entry, "Folder name");
    g_signal_connect(self->new_folder_entry, "activate",
                     G_CALLBACK(on_new_folder_create), self);
    GtkWidget *new_folder_create = gtk_button_new_with_label("Create");
    gtk_widget_add_css_class(new_folder_create, "suggested-action");
    g_signal_connect(new_folder_create, "clicked",
                     G_CALLBACK(on_new_folder_create), self);
    GtkWidget *new_folder_cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(new_folder_cancel, "clicked",
                     G_CALLBACK(on_new_folder_cancelled), self);
    gtk_box_append(GTK_BOX(self->new_folder_box), new_folder_label);
    gtk_box_append(GTK_BOX(self->new_folder_box),
                   GTK_WIDGET(self->new_folder_entry));
    gtk_box_append(GTK_BOX(self->new_folder_box), new_folder_create);
    gtk_box_append(GTK_BOX(self->new_folder_box), new_folder_cancel);
    gtk_widget_set_visible(self->new_folder_box, FALSE);
    gtk_box_append(GTK_BOX(root), self->new_folder_box);

    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(self->list),
                                              FALSE);
    gtk_widget_add_css_class(self->list, "rh-dialog-list");
    g_signal_connect(self->list, "row-activated",
                     G_CALLBACK(on_row_activated), self);
    g_signal_connect(self->list, "row-selected",
                     G_CALLBACK(on_row_selected), self);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->list);
    self->list_overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(self->list_overlay), scroll);
    gtk_widget_set_vexpand(self->list_overlay, TRUE);
    gtk_widget_set_hexpand(self->list_overlay, TRUE);
    gtk_box_append(GTK_BOX(root), self->list_overlay);

    self->popover = gtk_popover_new();
    gtk_widget_add_css_class(self->popover, "rh-context-popover");
    GtkWidget *menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(menu, 6);
    gtk_widget_set_margin_bottom(menu, 6);
    gtk_widget_set_margin_start(menu, 6);
    gtk_widget_set_margin_end(menu, 6);
    GtkWidget *new_folder_item = gtk_button_new_with_label(
        "New Folder\xE2\x80\xA6");
    gtk_widget_add_css_class(new_folder_item, "flat");
    gtk_widget_add_css_class(new_folder_item, "rh-context-item");
    gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(
                             GTK_BUTTON(new_folder_item))), 0.0f);
    g_signal_connect(new_folder_item, "clicked",
                     G_CALLBACK(on_new_folder_menu_clicked), self);
    gtk_box_append(GTK_BOX(menu), new_folder_item);
    gtk_popover_set_child(GTK_POPOVER(self->popover), menu);
    gtk_widget_set_parent(self->popover, self->list_overlay);
    GtkGesture *right_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right_click),
                                  GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(
        GTK_EVENT_CONTROLLER(right_click), GTK_PHASE_CAPTURE);
    g_signal_connect(right_click, "pressed", G_CALLBACK(on_list_right_click),
                     self);
    gtk_widget_add_controller(self->list_overlay,
                             GTK_EVENT_CONTROLLER(right_click));

    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    self->hidden_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(
        "Show hidden"));
    g_signal_connect(self->hidden_check, "toggled",
                     G_CALLBACK(on_hidden_toggled), self);
    gtk_box_append(GTK_BOX(footer), GTK_WIDGET(self->hidden_check));
    GtkWidget *new_folder_button = gtk_button_new_with_label(
        "New Folder\xE2\x80\xA6");
    gtk_widget_add_css_class(new_folder_button, "rh-find-button");
    g_signal_connect(new_folder_button, "clicked",
                     G_CALLBACK(on_new_folder_button_clicked), self);
    gtk_box_append(GTK_BOX(footer), new_folder_button);
    self->error_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(self->error_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->error_label),
                            PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(self->error_label, TRUE);
    gtk_widget_add_css_class(self->error_label, "rh-dialog-error");
    gtk_box_append(GTK_BOX(footer), self->error_label);
    gtk_box_append(GTK_BOX(root), footer);

    gtk_window_set_child(self->window, root);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_chooser_key), self);
    gtk_widget_add_controller(GTK_WIDGET(self->window), keys);
    g_signal_connect(self->window, "destroy", G_CALLBACK(on_window_destroy),
                     self);
    const char *initial = opts.initial_folder;
    if (initial == NULL || !g_file_test(initial, G_FILE_TEST_IS_DIR)) {
        char *fallback = NULL;
        if (initial == NULL) {
            if (!rh_ensure_default_workspace_dir(&fallback, NULL) ||
                fallback == NULL) {
                g_clear_pointer(&fallback, g_free);
                fallback = g_strdup(g_get_home_dir());
            }
        } else {
            fallback = g_strdup(g_get_home_dir());
        }
        gboolean loaded = load_directory(self, fallback, FALSE);
        g_free(fallback);
        if (!loaded) {
            load_directory(self, "/", TRUE);
        }
    } else {
        load_directory(self, initial, TRUE);
    }
    gtk_window_present(self->window);
    if (self->name_entry != NULL) {
        gtk_widget_grab_focus(GTK_WIDGET(self->name_entry));
    }
}
