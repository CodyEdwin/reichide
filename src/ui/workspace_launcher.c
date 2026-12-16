/*
 * reichide/ui/workspace_launcher.c — workspace chooser implementation.
 */
#include "reichide/ui/workspace_launcher.h"

#include "reichide/core/util.h"
#include "reichide/ui/file_chooser.h"

#include <string.h>

typedef struct {
    gint refs;
    GtkWindow *window;
    RhWorkspaceLauncherCallbacks callbacks;
    gpointer user_data;
    char *recent;
} Launcher;

static Launcher *launcher_ref(Launcher *self) {
    self->refs++;
    return self;
}

static void launcher_unref(Launcher *self) {
    if (self == NULL) {
        return;
    }
    self->refs--;
    if (self->refs == 0) {
        g_free(self->recent);
        g_free(self);
    }
}

static void finish_workspace(Launcher *self, const char *path) {
    if (self == NULL || self->window == NULL || path == NULL) {
        return;
    }
    RhWorkspaceLauncherCallbacks cb = self->callbacks;
    gpointer data = self->user_data;
    char *copy = g_strdup(path);
    gtk_window_destroy(self->window);
    if (cb.open_workspace != NULL) {
        cb.open_workspace(copy, data);
    }
    g_free(copy);
}

static void finish_project(Launcher *self, const char *path) {
    if (self == NULL || self->window == NULL || path == NULL) {
        return;
    }
    RhWorkspaceLauncherCallbacks cb = self->callbacks;
    gpointer data = self->user_data;
    char *copy = g_strdup(path);
    gtk_window_destroy(self->window);
    if (cb.open_project != NULL) {
        cb.open_project(copy, data);
    }
    g_free(copy);
}

static void on_workspace_chosen(const char *path, gpointer user_data) {
    Launcher *self = user_data;
    if (path != NULL) {
        finish_workspace(self, path);
    }
    launcher_unref(self);
}

static void on_project_chosen(const char *path, gpointer user_data) {
    Launcher *self = user_data;
    if (path != NULL) {
        finish_project(self, path);
    }
    launcher_unref(self);
}

static void on_open_workspace_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    Launcher *self = user_data;
    if (self->window == NULL) {
        return;
    }
    const char *initial = self->recent;
    char *fallback = NULL;
    if (initial == NULL || initial[0] == '\0' ||
        !g_file_test(initial, G_FILE_TEST_IS_DIR)) {
        fallback = rh_default_projects_dir();
        initial = fallback;
    }
    RhFileChooserOptions opts = {
        .title = "Open Workspace",
        .accept_label = "Open Workspace",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_workspace_chosen,
                            launcher_ref(self));
    g_free(fallback);
}

static void on_open_project_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    Launcher *self = user_data;
    if (self->window == NULL) {
        return;
    }
    const char *initial = self->recent;
    char *fallback = NULL;
    if (initial == NULL || initial[0] == '\0' ||
        !g_file_test(initial, G_FILE_TEST_IS_DIR)) {
        fallback = rh_default_projects_dir();
        initial = fallback;
    }
    RhFileChooserOptions opts = {
        .title = "Open Project",
        .accept_label = "Open Project",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_project_chosen,
                            launcher_ref(self));
    g_free(fallback);
}

static void on_new_project_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    Launcher *self = user_data;
    if (self->window == NULL) {
        return;
    }
    RhWorkspaceLauncherCallbacks cb = self->callbacks;
    gpointer data = self->user_data;
    char *initial = NULL;
    if (self->recent != NULL && g_file_test(self->recent,
                                            G_FILE_TEST_IS_DIR)) {
        initial = g_strdup(self->recent);
    } else {
        initial = rh_default_projects_dir();
    }
    gtk_window_destroy(self->window);
    if (cb.new_project != NULL) {
        cb.new_project(initial, data);
    }
    g_free(initial);
}

static void on_recent_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    Launcher *self = user_data;
    if (self->recent != NULL) {
        finish_workspace(self, self->recent);
    }
}

static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    Launcher *self = user_data;
    if (keyval == GDK_KEY_Escape && self->window != NULL) {
        gtk_window_destroy(self->window);
        return TRUE;
    }
    return FALSE;
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    Launcher *self = user_data;
    self->window = NULL;
    launcher_unref(self);
}

static GtkWidget *make_action_row(const char *title, const char *detail,
                                  GCallback callback, gpointer user_data) {
    GtkWidget *button = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    GtkWidget *title_label = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(title_label), 0.0f);
    gtk_widget_set_hexpand(title_label, TRUE);
    GtkWidget *detail_label = gtk_label_new(detail);
    gtk_label_set_xalign(GTK_LABEL(detail_label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(detail_label), TRUE);
    gtk_widget_add_css_class(detail_label, "dim-label");
    gtk_box_append(GTK_BOX(box), title_label);
    gtk_box_append(GTK_BOX(box), detail_label);
    gtk_button_set_child(GTK_BUTTON(button), box);
    g_signal_connect(button, "clicked", callback, user_data);
    return button;
}

void rh_workspace_launcher_present(
    GtkWindow *parent, const char *recent_workspace,
    const RhWorkspaceLauncherCallbacks *callbacks, gpointer user_data) {
    Launcher *self = g_new0(Launcher, 1);
    self->refs = 1;
    if (callbacks != NULL) {
        self->callbacks = *callbacks;
    }
    self->user_data = user_data;
    if (recent_workspace != NULL && recent_workspace[0] != '\0') {
        self->recent = g_canonicalize_filename(recent_workspace, NULL);
    }

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "ReichIDE \xE2\x80\x94 Workspace");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 620, 480);
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }
    g_signal_connect(self->window, "destroy",
                     G_CALLBACK(on_window_destroy), self);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(root, 20);
    gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 22);
    gtk_widget_set_margin_end(root, 22);

    GtkWidget *title = gtk_label_new("Choose a workspace");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "rh-dialog-title");
    gtk_box_append(GTK_BOX(root), title);

    GtkWidget *subtitle = gtk_label_new(
        "A workspace groups related Java projects. Its project list and "
        "active project are stored in .reichide/projects.ini inside the "
        "workspace folder.");
    gtk_label_set_xalign(GTK_LABEL(subtitle), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(subtitle), TRUE);
    gtk_widget_add_css_class(subtitle, "dim-label");
    gtk_box_append(GTK_BOX(root), subtitle);

    if (self->recent != NULL &&
        g_file_test(self->recent, G_FILE_TEST_IS_DIR)) {
        GtkWidget *recent_label = gtk_label_new("Recent workspace");
        gtk_label_set_xalign(GTK_LABEL(recent_label), 0.0f);
        gtk_widget_add_css_class(recent_label, "dim-label");
        gtk_box_append(GTK_BOX(root), recent_label);
        char *title_text = g_strdup_printf(
            "Reopen %s", rh_path_basename(self->recent));
        GtkWidget *recent = make_action_row(
            title_text, self->recent,
            G_CALLBACK(on_recent_clicked), self);
        gtk_box_append(GTK_BOX(root), recent);
        g_free(title_text);
    }

    GtkWidget *open_workspace = make_action_row(
        "Open Workspace\xE2\x80\xA6",
        "Choose an existing folder as the workspace root",
        G_CALLBACK(on_open_workspace_clicked), self);
    gtk_box_append(GTK_BOX(root), open_workspace);
    GtkWidget *new_project = make_action_row(
        "New Project\xE2\x80\xA6",
        "Create a Gradle Java application/library or a plain Eclipse-style "
        "Java project",
        G_CALLBACK(on_new_project_clicked), self);
    gtk_box_append(GTK_BOX(root), new_project);
    GtkWidget *open_project = make_action_row(
        "Open Project\xE2\x80\xA6",
        "Open an existing project folder (Gradle, Eclipse or plain folder)",
        G_CALLBACK(on_open_project_clicked), self);
    gtk_box_append(GTK_BOX(root), open_project);

    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(spacer, TRUE);
    gtk_box_append(GTK_BOX(root), spacer);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             self->window);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(root), buttons);

    gtk_window_set_child(self->window, root);
    gtk_window_set_default_widget(self->window, open_workspace);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
    gtk_widget_add_controller(GTK_WIDGET(self->window), keys);
    gtk_window_present(self->window);
}
