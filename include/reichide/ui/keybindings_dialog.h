/*
 * reichide/ui/keybindings_dialog.h — keyboard shortcut editor dialog.
 */
#ifndef REICHIDE_UI_KEYBINDINGS_DIALOG_H
#define REICHIDE_UI_KEYBINDINGS_DIALOG_H

#include <gtk/gtk.h>
#include "reichide/core/keymap.h"

typedef void (*RhKeybindingsSavedFunc)(const RhKeymap *saved,
                                       gpointer user_data);

void rh_keybindings_dialog_present(GtkWindow *parent, const RhKeymap *keymap,
                                   RhKeybindingsSavedFunc on_saved,
                                   gpointer user_data);

#endif /* REICHIDE_UI_KEYBINDINGS_DIALOG_H */
