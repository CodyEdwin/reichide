/*
 * reichide/ui/search_panel.h — project-wide search & replace sidebar panel.
 *
 * Responsibility: own the search/replace entries, option toggles and result
 * list, and run core/search scans/rewrites on a worker thread via GTask so the
 * GTK main loop never blocks on disk traversal. Results are presented as
 * clickable rows (borrowed until the next search/clear); Replace All asks for
 * confirmation, then atomically rewrites matching files and reports changed
 * paths so the app can reload clean open editors and notify jdtls.
 *
 * Threading/lifetime: all public functions and callbacks run on the GTK main
 * thread. In-flight tasks hold an internal reference to the panel; widget
 * teardown detaches widget pointers so late completions become safe no-ops.
 */
#ifndef REICHIDE_UI_SEARCH_PANEL_H
#define REICHIDE_UI_SEARCH_PANEL_H

#include <gtk/gtk.h>

typedef struct _RhSearchPanel RhSearchPanel;

typedef struct {
    /* User activated a result row; line/column are 1-based (Unicode column). */
    void (*open_match)(const char *path, int line, int column,
                       gpointer user_data);
    /* Called on the main thread before confirmation/Replace All. Returning
     * FALSE aborts (the app may explain, e.g. unsaved dirty tabs). */
    gboolean (*prepare_replace)(gpointer user_data);
    /* Called after a Replace All worker finishes when files changed.
     * @changed_paths is a borrowed GPtrArray of char* absolute paths. */
    void (*replace_finished)(GPtrArray *changed_paths, guint files_changed,
                             guint replacements, gpointer user_data);
} RhSearchPanelCallbacks;

RhSearchPanel *rh_search_panel_new(const RhSearchPanelCallbacks *callbacks,
                                   gpointer user_data);
void rh_search_panel_free(RhSearchPanel *self);
GtkWidget *rh_search_panel_get_widget(RhSearchPanel *self);

/* Set the workspace root to search; clears results and invalidates any
 * in-flight search. Passing the same root is a no-op. */
void rh_search_panel_set_workspace(RhSearchPanel *self, const char *root);
/* Focus the search entry (used when opening the panel from the menu). */
void rh_search_panel_focus(RhSearchPanel *self);

#endif /* REICHIDE_UI_SEARCH_PANEL_H */
