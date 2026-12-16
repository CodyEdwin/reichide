/*
 * reichide/ui/quick_open.h — workspace file quick-open (Ctrl+P) dialog.
 *
 * Responsibility: present a modal fuzzy file picker for the current
 * workspace. The workspace is scanned on a GTask worker thread using
 * core/workspace rules (hidden/ignored directories skipped, symlinks and
 * binary-extension files omitted, file count capped) so the UI never blocks.
 * Files are filtered/ranked by core/fuzzy on the main thread as the user
 * types; choosing a row invokes @on_open with the absolute file path.
 *
 * Ownership/threading: state is reference counted; the scan worker owns only
 * shallow copies of the root path and returns a newly allocated outcome on
 * the main thread. The dialog can be closed before the scan completes.
 */
#ifndef REICHIDE_UI_QUICK_OPEN_H
#define REICHIDE_UI_QUICK_OPEN_H

#include <gtk/gtk.h>

typedef void (*RhQuickOpenFunc)(const char *path, gpointer user_data);

/* Open the quick-open dialog transiently over @parent for @workspace_root.
 * An empty/NULL root shows a hint instead of starting a scan. @on_open and
 * @user_data are borrowed and used only if the dialog is still alive. */
void rh_quick_open_present(GtkWindow *parent, const char *workspace_root,
                           RhQuickOpenFunc on_open, gpointer user_data);

#endif /* REICHIDE_UI_QUICK_OPEN_H */
