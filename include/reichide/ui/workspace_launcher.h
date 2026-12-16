/*
 * reichide/ui/workspace_launcher.h — startup / switch-workspace chooser.
 *
 * Responsibility: present workspace actions before opening a folder: reopen
 * the most recent workspace, open an existing workspace folder, start the
 * New Project wizard, or open an existing project folder. All folder choices
 * use the portal-free ui/file_chooser; the launcher itself never touches the
 * filesystem beyond checking whether the recent workspace still exists.
 *
 * Ownership: present() creates a self-contained modal window. Callbacks run
 * after the launcher window has been destroyed; paths are borrowed for the
 * callback only. At most one callback is invoked per presentation (unless the
 * user cancels/closes, which invokes none).
 */
#ifndef REICHIDE_UI_WORKSPACE_LAUNCHER_H
#define REICHIDE_UI_WORKSPACE_LAUNCHER_H

#include <gtk/gtk.h>

typedef struct {
    void (*open_workspace)(const char *folder, gpointer user_data);
    void (*new_project)(const char *initial_location, gpointer user_data);
    void (*open_project)(const char *folder, gpointer user_data);
} RhWorkspaceLauncherCallbacks;

/* @recent_workspace may be NULL/empty or a path that no longer exists; a
 * "Reopen" row is shown only when it is an existing directory. */
void rh_workspace_launcher_present(GtkWindow *parent,
                                   const char *recent_workspace,
                                   const RhWorkspaceLauncherCallbacks *callbacks,
                                   gpointer user_data);

#endif /* REICHIDE_UI_WORKSPACE_LAUNCHER_H */
