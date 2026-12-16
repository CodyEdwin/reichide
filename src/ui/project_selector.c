/*
 * reichide/ui/project_selector.c — active project picker implementation.
 */
#include "reichide/ui/project_selector.h"

#include <string.h>

struct _RhProjectSelector {
    GtkWidget *root;
    GtkDropDown *dropdown;
    GPtrArray *paths; /* canonical char* copied from RhProjectList */
    RhProjectSelectorChangedFunc on_changed;
    gpointer user_data;
    gboolean updating;
};

static void on_selected_changed(GObject *object, GParamSpec *pspec,
                                gpointer user_data) {
    (void)object;
    (void)pspec;
    RhProjectSelector *self = user_data;
    if (self->updating || self->on_changed == NULL) {
        return;
    }
    guint selected = gtk_drop_down_get_selected(self->dropdown);
    if (selected == GTK_INVALID_LIST_POSITION ||
        selected >= self->paths->len) {
        return;
    }
    self->on_changed(g_ptr_array_index(self->paths, selected),
                     self->user_data);
}

RhProjectSelector *rh_project_selector_new(
    RhProjectSelectorChangedFunc on_changed, gpointer user_data) {
    RhProjectSelector *self = g_new0(RhProjectSelector, 1);
    self->paths = g_ptr_array_new_with_free_func(g_free);
    self->on_changed = on_changed;
    self->user_data = user_data;

    self->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(self->root, "rh-project-selector");
    gtk_widget_set_margin_top(self->root, 5);
    gtk_widget_set_margin_bottom(self->root, 5);
    gtk_widget_set_margin_start(self->root, 8);
    gtk_widget_set_margin_end(self->root, 8);

    GtkWidget *label = gtk_label_new("Project");
    gtk_widget_add_css_class(label, "dim-label");
    gtk_box_append(GTK_BOX(self->root), label);

    self->dropdown = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    gtk_widget_set_hexpand(GTK_WIDGET(self->dropdown), TRUE);
    g_signal_connect(self->dropdown, "notify::selected",
                     G_CALLBACK(on_selected_changed), self);
    gtk_box_append(GTK_BOX(self->root), GTK_WIDGET(self->dropdown));

    GtkStringList *empty = gtk_string_list_new(NULL);
    gtk_string_list_append(empty, "No project");
    gtk_drop_down_set_model(self->dropdown, G_LIST_MODEL(empty));
    g_object_unref(empty);
    gtk_widget_set_sensitive(GTK_WIDGET(self->dropdown), FALSE);
    return self;
}

void rh_project_selector_free(RhProjectSelector *self) {
    if (self == NULL) {
        return;
    }
    g_ptr_array_unref(self->paths);
    g_free(self);
}

GtkWidget *rh_project_selector_get_widget(RhProjectSelector *self) {
    return self != NULL ? self->root : NULL;
}

void rh_project_selector_set_projects(RhProjectSelector *self,
                                      const RhProjectList *projects) {
    if (self == NULL || self->dropdown == NULL) {
        return;
    }
    self->updating = TRUE;
    g_ptr_array_set_size(self->paths, 0);
    GtkStringList *model = gtk_string_list_new(NULL);
    guint count = projects != NULL ? rh_projects_count(projects) : 0;
    for (guint i = 0; i < count; i++) {
        const char *path = rh_projects_get_path(projects, i);
        const char *name = rh_projects_get_name(projects, i);
        if (path == NULL) {
            continue;
        }
        g_ptr_array_add(self->paths, g_strdup(path));
        gtk_string_list_append(model, name != NULL ? name : path);
    }
    gboolean has_projects = self->paths->len > 0;
    if (!has_projects) {
        gtk_string_list_append(model, "No project");
    }
    gtk_drop_down_set_model(self->dropdown, G_LIST_MODEL(model));
    g_object_unref(model);
    gtk_drop_down_set_selected(self->dropdown, 0);
    gtk_widget_set_sensitive(GTK_WIDGET(self->dropdown), has_projects);
    gtk_widget_set_visible(GTK_WIDGET(self->dropdown), TRUE);
    self->updating = FALSE;
}

void rh_project_selector_set_active(RhProjectSelector *self,
                                    const char *path) {
    if (self == NULL || self->dropdown == NULL) {
        return;
    }
    guint target = 0;
    if (path != NULL) {
        for (guint i = 0; i < self->paths->len; i++) {
            if (g_strcmp0(g_ptr_array_index(self->paths, i), path) == 0) {
                target = i;
                break;
            }
        }
    }
    self->updating = TRUE;
    if (self->paths->len > 0 &&
        gtk_drop_down_get_selected(self->dropdown) != target) {
        gtk_drop_down_set_selected(self->dropdown, target);
    }
    self->updating = FALSE;
}
