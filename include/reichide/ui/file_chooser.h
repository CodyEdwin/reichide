/*
 * reichide/ui/file_chooser.h — portal-free modal file/folder chooser.
 *
 * Responsibility: browse local directories and pick a folder, an existing
 * file, or a save path without depending on xdg-desktop-portal (whose
 * FileChooser interface may be absent in minimalist desktops). Includes path
 * entry navigation, Home/Workspace/Root shortcuts, hidden-file toggle,
 * filename entry for file/save modes, right-click / button New Folder (inline
 * validated creation in the folder being browsed), and an explicit two-step
 * Replace confirmation when overwriting an existing save target.
 *
 * Ownership: present() creates a self-contained modal window. @callback is
 * invoked exactly once with a newly allocated absolute path (free with
 * g_free()) on Accept/Replace, or NULL on Cancel/Escape/window close. The
 * chooser frees itself before invoking an Accept callback; user_data must
 * stay valid until the callback runs.
 */
#ifndef REICHIDE_UI_FILE_CHOOSER_H
#define REICHIDE_UI_FILE_CHOOSER_H

#include <gtk/gtk.h>

typedef enum {
    RH_FILE_CHOOSER_FOLDER = 0,
    RH_FILE_CHOOSER_OPEN_FILE,
    RH_FILE_CHOOSER_SAVE_FILE
} RhFileChooserMode;

typedef void (*RhFileChooserCallback)(const char *path, gpointer user_data);

typedef struct {
    const char *title;
    const char *accept_label;   /* default Select / Open / Save */
    RhFileChooserMode mode;
    const char *initial_folder; /* optional; falls back to $HOME */
    const char *initial_name;   /* optional filename for open/save modes */
} RhFileChooserOptions;

void rh_file_chooser_present(GtkWindow *parent,
                             const RhFileChooserOptions *options,
                             RhFileChooserCallback callback,
                             gpointer user_data);

#endif /* REICHIDE_UI_FILE_CHOOSER_H */
