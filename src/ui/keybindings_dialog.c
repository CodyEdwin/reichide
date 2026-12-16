/*
 * reichide/ui/keybindings_dialog.c — editable keyboard shortcuts list.
 */
#include "reichide/ui/keybindings_dialog.h"

#include <string.h>

typedef struct {
    GtkWindow *window;
    RhKeymap *draft;
    RhKeybindingsSavedFunc on_saved;
    gpointer user_data;
    GtkLabel *error;
} KeymapDialog;

static void keymap_dialog_free(KeymapDialog *dlg) {
    if (dlg == NULL) {
        return;
    }
    rh_keymap_free(dlg->draft);
    g_free(dlg);
}

static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    keymap_dialog_free(user_data);
}

static void collect_entries(GtkWidget *root, RhKeymap *draft) {
    if (root == NULL) {
        return;
    }
    const char *action = g_object_get_data(G_OBJECT(root), "rh-key-action");
    if (action != NULL && GTK_IS_ENTRY(root)) {
        rh_keymap_set(draft, action,
                      gtk_editable_get_text(GTK_EDITABLE(root)));
    }
    for (GtkWidget *child = gtk_widget_get_first_child(root);
         child != NULL; child = gtk_widget_get_next_sibling(child)) {
        collect_entries(child, draft);
    }
}

static void reset_entries(GtkWidget *root, RhKeymap *draft) {
    if (root == NULL) {
        return;
    }
    const char *action = g_object_get_data(G_OBJECT(root), "rh-key-action");
    if (action != NULL && GTK_IS_ENTRY(root)) {
        const char *accel = rh_keymap_lookup(draft, action);
        gtk_editable_set_text(GTK_EDITABLE(root), accel != NULL ? accel : "");
    }
    for (GtkWidget *child = gtk_widget_get_first_child(root);
         child != NULL; child = gtk_widget_get_next_sibling(child)) {
        reset_entries(child, draft);
    }
}

static void on_save_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    KeymapDialog *dlg = user_data;
    collect_entries(dlg->window != NULL
                        ? gtk_window_get_child(dlg->window) : NULL,
                    dlg->draft);
    char *path = rh_keymap_default_path();
    GError *error = NULL;
    if (!rh_keymap_save(dlg->draft, path, &error)) {
        gtk_label_set_text(dlg->error,
            error != NULL ? error->message : "Could not save keybindings");
        g_clear_error(&error);
        g_free(path);
        return;
    }
    g_free(path);
    RhKeybindingsSavedFunc cb = dlg->on_saved;
    gpointer data = dlg->user_data;
    if (cb != NULL) {
        cb(dlg->draft, data);
    }
    gtk_window_destroy(dlg->window);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    KeymapDialog *dlg = user_data;
    gtk_window_destroy(dlg->window);
}

static void on_reset_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    KeymapDialog *dlg = user_data;
    rh_keymap_reset_defaults(dlg->draft);
    reset_entries(gtk_window_get_child(dlg->window), dlg->draft);
}

static char *action_display_name(const char *action) {
    const char *name = action;
    if (g_str_has_prefix(name, "app.")) {
        name += 4;
    }
    char **parts = g_strsplit(name, "-", -1);
    GString *out = g_string_new(NULL);
    for (guint i = 0; parts[i] != NULL; i++) {
        if (parts[i][0] == '\0') {
            continue;
        }
        if (out->len > 0) {
            g_string_append_c(out, ' ');
        }
        g_string_append_c(out, g_ascii_toupper(parts[i][0]));
        g_string_append(out, parts[i] + 1);
    }
    g_strfreev(parts);
    return g_string_free(out, FALSE);
}

void rh_keybindings_dialog_present(GtkWindow *parent, const RhKeymap *keymap,
                                   RhKeybindingsSavedFunc on_saved,
                                   gpointer user_data) {
    KeymapDialog *dlg = g_new0(KeymapDialog, 1);
    dlg->draft = keymap != NULL ? rh_keymap_clone(keymap) : rh_keymap_new();
    dlg->on_saved = on_saved;
    dlg->user_data = user_data;
    dlg->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dlg->window, "Keyboard Shortcuts");
    if (parent != NULL) {
        gtk_window_set_transient_for(dlg->window, parent);
    }
    gtk_window_set_modal(dlg->window, TRUE);
    gtk_window_set_default_size(dlg->window, 620, 580);
    g_signal_connect(dlg->window, "destroy", G_CALLBACK(on_window_destroy),
                     dlg);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 10);
    gtk_widget_set_margin_bottom(root, 10);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    GtkWidget *note = gtk_label_new(
        "GTK accelerator syntax, e.g. <Control><Shift>p or F12. "
        "Leave empty to disable an action. Press Save to apply.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(root), note);

    GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    for (guint i = 0; i < rh_keymap_count(dlg->draft); i++) {
        const char *action = NULL;
        const char *accel = NULL;
        if (!rh_keymap_get(dlg->draft, i, &action, &accel)) {
            continue;
        }
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        char *label_text = action_display_name(action);
        GtkWidget *label = gtk_label_new(label_text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(label, action);
        g_free(label_text);
        GtkWidget *entry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(entry), accel != NULL ? accel : "");
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "disabled");
        gtk_widget_set_size_request(entry, 220, -1);
        g_object_set_data_full(G_OBJECT(entry), "rh-key-action",
                               g_strdup(action), g_free);
        gtk_box_append(GTK_BOX(row), label);
        gtk_box_append(GTK_BOX(row), entry);
        gtk_box_append(GTK_BOX(list), row);
    }
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_box_append(GTK_BOX(root), scroll);

    dlg->error = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(dlg->error, 0.0f);
    gtk_widget_add_css_class(GTK_WIDGET(dlg->error), "rh-dialog-error");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(dlg->error));

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *reset = gtk_button_new_with_label("Reset Defaults");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_clicked), dlg);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), dlg);
    GtkWidget *save = gtk_button_new_with_label("Save");
    gtk_widget_add_css_class(save, "suggested-action");
    g_signal_connect(save, "clicked", G_CALLBACK(on_save_clicked), dlg);
    gtk_box_append(GTK_BOX(buttons), reset);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), save);
    gtk_box_append(GTK_BOX(root), buttons);
    gtk_window_set_child(dlg->window, root);
    gtk_window_present(dlg->window);
}
