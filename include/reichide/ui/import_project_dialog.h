/*
 * reichide/ui/import_project_dialog.h — Import Project wizard.
 *
 * Responsibility: pick an existing project folder and copy it into the
 * current workspace under a validated folder name using core/project's
 * symlink-safe recursive import. Uses the portal-free ui/file_chooser for the
 * source folder picker.
 *
 * Ownership: present() creates a self-contained modal window. @on_imported is
 * invoked exactly once after a successful copy (after the dialog is
 * destroyed); @project_dir is borrowed for the callback only.
 */
#ifndef REICHIDE_UI_IMPORT_PROJECT_DIALOG_H
#define REICHIDE_UI_IMPORT_PROJECT_DIALOG_H

#include <gtk/gtk.h>

typedef void (*RhImportProjectFunc)(const char *project_dir,
                                    gpointer user_data);

/* @workspace must be the canonical workspace root; if NULL the dialog shows
 * an explanatory error and cannot import. */
void rh_import_project_dialog_present(GtkWindow *parent, const char *workspace,
                                      RhImportProjectFunc on_imported,
                                      gpointer user_data);

#endif /* REICHIDE_UI_IMPORT_PROJECT_DIALOG_H */
