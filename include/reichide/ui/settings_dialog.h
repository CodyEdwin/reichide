/*
 * reichide/ui/settings_dialog.h — modal preferences editor.
 *
 * Responsibility: present every persisted RhSettings field grouped into
 * pages (General, Editor, Gradle, Agent, Language Server), edit a private
 * clone, atomically save on Apply, and report the new settings back to the
 * application through a callback. Cancel destroys the draft without touching
 * the live settings or disk.
 */
#ifndef REICHIDE_UI_SETTINGS_DIALOG_H
#define REICHIDE_UI_SETTINGS_DIALOG_H

#include <gtk/gtk.h>

#include "reichide/core/settings.h"

/* Called after a successful save with the new settings (borrowed; clone it
 * if you need to keep it after the callback returns). */
typedef void (*RhSettingsAppliedFunc)(const RhSettings *settings,
                                      gpointer user_data);

/* Show the settings window transient for @parent. If a dialog is already
 * open the caller is responsible for not opening another; this function
 * creates a fresh window each call. */
void rh_settings_dialog_present(GtkWindow *parent, const RhSettings *current,
                                RhSettingsAppliedFunc on_applied,
                                gpointer user_data);

#endif /* REICHIDE_UI_SETTINGS_DIALOG_H */
