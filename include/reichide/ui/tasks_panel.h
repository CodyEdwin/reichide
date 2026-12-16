/*
 * reichide/ui/tasks_panel.h — TODO/FIXME task markers sidebar view.
 */
#ifndef REICHIDE_UI_TASKS_PANEL_H
#define REICHIDE_UI_TASKS_PANEL_H

#include <gtk/gtk.h>

#include "reichide/core/tasks.h"

typedef struct _RhTasksPanel RhTasksPanel;
typedef void (*RhTasksOpenFunc)(const char *path, int line, int character,
                                gpointer user_data);
typedef void (*RhTasksRefreshFunc)(gpointer user_data);

RhTasksPanel *rh_tasks_panel_new(RhTasksOpenFunc open_cb,
                                 RhTasksRefreshFunc refresh_cb,
                                 gpointer user_data);
void rh_tasks_panel_free(RhTasksPanel *self);
GtkWidget *rh_tasks_panel_get_widget(RhTasksPanel *self);
/* Replaces the displayed markers; takes ownership of @markers (may be NULL). */
void rh_tasks_panel_set_markers(RhTasksPanel *self, GPtrArray *markers);
void rh_tasks_panel_set_root(RhTasksPanel *self, const char *root);

#endif /* REICHIDE_UI_TASKS_PANEL_H */
