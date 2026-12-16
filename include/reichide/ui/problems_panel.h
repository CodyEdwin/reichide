/*
 * reichide/ui/problems_panel.h — workspace diagnostics list.
 *
 * Responsibility: maintain the latest LSP diagnostics per document URI
 * (replacing a URI's set on every publishDiagnostics event), sort them by
 * file/line/column, and render a clickable list in the sidebar. Opening a
 * problem is delegated to a callback with the file path and 0-based LSP
 * line/UTF-16 character position; this module never touches editors.
 *
 * Lifetime: RhProblemsPanel is owned by the app and freed with
 * rh_problems_panel_free(). The widget tree is owned by the GTK parent once
 * inserted; destruction is handled safely (callbacks that arrive after widget
 * teardown become no-ops). Diagnostics JSON is copied into owned entries.
 */
#ifndef REICHIDE_UI_PROBLEMS_PANEL_H
#define REICHIDE_UI_PROBLEMS_PANEL_H

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef struct _RhProblemsPanel RhProblemsPanel;

typedef void (*RhProblemOpenFunc)(const char *path, int line, int character,
                                  gpointer user_data);
/* Quick Fix requested for a problem entry; @diagnostic is borrowed for the
 * duration of the call. */
typedef void (*RhProblemQuickFixFunc)(const char *path, int line, int character,
                                      JsonNode *diagnostic, gpointer user_data);

RhProblemsPanel *rh_problems_panel_new(RhProblemOpenFunc open_callback,
                                       gpointer user_data);
void rh_problems_panel_set_quickfix_callback(RhProblemsPanel *self,
                                             RhProblemQuickFixFunc cb,
                                             gpointer user_data);
void rh_problems_panel_free(RhProblemsPanel *self);
GtkWidget *rh_problems_panel_get_widget(RhProblemsPanel *self);

/* Shorten displayed paths against this workspace root (NULL resets). */
void rh_problems_panel_set_root(RhProblemsPanel *self, const char *root);

/* Replace diagnostics for @uri. @diagnostics is an LSP diagnostic array;
 * NULL/passing empty array removes this file's problems. Passing
 * @uri == NULL or @diagnostics == NULL with @uri == NULL clears everything. */
void rh_problems_panel_set_diagnostics(RhProblemsPanel *self, const char *uri,
                                       JsonNode *diagnostics);
void rh_problems_panel_clear(RhProblemsPanel *self);
guint rh_problems_panel_count(const RhProblemsPanel *self);

#endif /* REICHIDE_UI_PROBLEMS_PANEL_H */
