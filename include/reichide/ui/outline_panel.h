/*
 * reichide/ui/outline_panel.h — sidebar structure/outline view.
 *
 * Responsibility: show the Java source outline (types, methods, fields) of
 * the active editor using core/javasource, with fuzzy filtering and optional
 * alphabetical sorting. Activating a row delegates navigation to the app.
 */
#ifndef REICHIDE_UI_OUTLINE_PANEL_H
#define REICHIDE_UI_OUTLINE_PANEL_H

#include <gtk/gtk.h>

#include "reichide/core/javasource.h"
#include "reichide/ui/editor.h"

typedef struct _RhOutlinePanel RhOutlinePanel;
typedef void (*RhOutlineOpenFunc)(const char *path, int line, int character,
                                  gpointer user_data);

RhOutlinePanel *rh_outline_panel_new(RhOutlineOpenFunc open_cb,
                                     gpointer user_data);
void rh_outline_panel_free(RhOutlinePanel *self);
GtkWidget *rh_outline_panel_get_widget(RhOutlinePanel *self);
void rh_outline_panel_set_editor(RhOutlinePanel *self, RhEditor *editor);
void rh_outline_panel_refresh(RhOutlinePanel *self);
void rh_outline_panel_set_cursor_line(RhOutlinePanel *self, int line1);

#endif /* REICHIDE_UI_OUTLINE_PANEL_H */
