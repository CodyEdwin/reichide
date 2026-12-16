/*
 * reichide/ui/new_project_dialog.h — New Project wizard.
 *
 * Responsibility: collect project name, parent location, template kind,
 * Java package and main class, validate them through core/project and create
 * the project directory atomically. Uses the portal-free ui/file_chooser for
 * the location picker.
 *
 * Ownership: present() creates a self-contained modal window. @on_created is
 * invoked exactly once after a successful creation (after the dialog is
 * destroyed); project_dir/location are borrowed for the callback only.
 */
#ifndef REICHIDE_UI_NEW_PROJECT_DIALOG_H
#define REICHIDE_UI_NEW_PROJECT_DIALOG_H

#include <gtk/gtk.h>

typedef void (*RhNewProjectCreatedFunc)(const char *project_dir,
                                        const char *location,
                                        gpointer user_data);

/* @default_location is the initial parent folder; NULL/empty falls back to
 * ~/projects when present, else $HOME. */
void rh_new_project_dialog_present(GtkWindow *parent,
                                   const char *default_location,
                                   RhNewProjectCreatedFunc on_created,
                                   gpointer user_data);

#endif /* REICHIDE_UI_NEW_PROJECT_DIALOG_H */
