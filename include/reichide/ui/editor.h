/*
 * reichide/ui/editor.h — tabbed text editor widget (GtkTextView + gutter).
 *
 * Responsibility: one open document view. Owns the GtkTextView buffer, line
 * number gutter, syntax tags for Java, dirty flag and file load/save. The
 * application embeds rh_editor_get_widget() in a notebook page and subscribes
 * to changed/cursor callbacks for tab titles and status bar updates.
 *
 * The editor copies the numeric/boolean editor settings it needs when
 * rh_editor_apply_settings() is called, so it never keeps a dangling pointer
 * into the application's settings object.
 */
#ifndef REICHIDE_UI_EDITOR_H
#define REICHIDE_UI_EDITOR_H

#include <glib.h>
#include <gtk/gtk.h>

#include "reichide/core/settings.h"

typedef struct _RhEditor RhEditor;

/* Called when dirty state or content changes (on the main thread). */
typedef void (*RhEditorChangedFunc)(RhEditor *editor, gpointer user_data);
/* Called when the cursor line/column changes (1-based line, 1-based column). */
typedef void (*RhEditorCursorFunc)(RhEditor *editor, int line, int column,
                                   gpointer user_data);

/* Create an empty untitled editor. */
RhEditor *rh_editor_new(const RhSettings *settings);
void rh_editor_free(RhEditor *self);

/* The top-level widget (GtkBox) to put into a notebook page. */
GtkWidget *rh_editor_get_widget(RhEditor *self);

/* Load @path into the buffer; on failure returns FALSE with @error and leaves
 * the previous document intact. */
gboolean rh_editor_load_file(RhEditor *self, const char *path, GError **error);
/* Save the current buffer to its path (see rh_editor_set_path). */
gboolean rh_editor_save(RhEditor *self, GError **error);

const char *rh_editor_get_path(const RhEditor *self);
void rh_editor_set_path(RhEditor *self, const char *path);
const char *rh_editor_get_title(const RhEditor *self); /* basename or Untitled */
gboolean rh_editor_is_dirty(const RhEditor *self);
void rh_editor_mark_clean(RhEditor *self);

/* Apply live editor preferences (tab width, wrap, gutter, indentation...). */
void rh_editor_apply_settings(RhEditor *self, const RhSettings *settings);

/* Editing actions used by application menu/shortcuts. */
void rh_editor_undo(RhEditor *self);
void rh_editor_redo(RhEditor *self);
void rh_editor_focus(RhEditor *self);

/* Subscribe to dirty changes / cursor movement. Only one subscriber per
 * callback kind; pass NULL to clear. */
void rh_editor_set_changed_callback(RhEditor *self, RhEditorChangedFunc cb,
                                    gpointer user_data);
void rh_editor_set_cursor_callback(RhEditor *self, RhEditorCursorFunc cb,
                                   gpointer user_data);
void rh_editor_get_cursor(const RhEditor *self, int *line, int *column);

#endif /* REICHIDE_UI_EDITOR_H */
