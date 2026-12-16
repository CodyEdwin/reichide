/*
 * reichide/ui/project_selector.h — active-project dropdown for the sidebar.
 *
 * Responsibility: display the projects registered in the current workspace
 * and notify the app when the user chooses another active project. The
 * selector never touches the filesystem; it copies the borrowed paths/names
 * from an RhProjectList passed to set_projects().
 *
 * Ownership: create with rh_project_selector_new(); get_widget() returns the
 * GTK widget owned by the selector and later by its parent container. Free
 * the selector after its widget tree has been destroyed (app shutdown).
 */
#ifndef REICHIDE_UI_PROJECT_SELECTOR_H
#define REICHIDE_UI_PROJECT_SELECTOR_H

#include <gtk/gtk.h>

#include "reichide/core/projects.h"

typedef struct _RhProjectSelector RhProjectSelector;

/* Called with the canonical project path chosen in the dropdown (borrowed
 * for the callback only). Never called for programmatic updates. */
typedef void (*RhProjectSelectorChangedFunc)(const char *path,
                                             gpointer user_data);

RhProjectSelector *rh_project_selector_new(
    RhProjectSelectorChangedFunc on_changed, gpointer user_data);
void rh_project_selector_free(RhProjectSelector *self);
GtkWidget *rh_project_selector_get_widget(RhProjectSelector *self);

/* Replace the dropdown contents from @projects (NULL/empty shows a disabled
 * "No project" row). */
void rh_project_selector_set_projects(RhProjectSelector *self,
                                      const RhProjectList *projects);
/* Select @path without emitting on_changed; unknown/null falls back to the
 * first row. */
void rh_project_selector_set_active(RhProjectSelector *self,
                                    const char *path);

#endif /* REICHIDE_UI_PROJECT_SELECTOR_H */
