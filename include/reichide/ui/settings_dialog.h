/*
 * reichide/ui/settings_dialog.h — modal preferences editor.
 *
 * Responsibility: present every persisted RhSettings field grouped into
 * pages (General, Editor, Gradle, Agent, Language Server), edit a private
 * clone, atomically save on Apply, and report the new settings back to the
 * application through a callback. Cancel destroys the draft without touching
 * the live settings or disk. The Gradle/JVM paths can be filled from
 * asynchronously discovered installation choices (SetGradleChoices /
 * SetJdkChoices) while still accepting custom typed/browsed paths.
 *
 * Ownership: rh_settings_dialog_present() creates a dialog owned by its
 * window; the returned pointer is valid until the window is destroyed, at
 * which point on_closed is invoked before the state is freed. Choice arrays
 * passed to set_* are borrowed for the duration of the call (strings copied).
 */
#ifndef REICHIDE_UI_SETTINGS_DIALOG_H
#define REICHIDE_UI_SETTINGS_DIALOG_H

#include <gtk/gtk.h>

#include "reichide/core/settings.h"

typedef struct _RhSettingsDialog RhSettingsDialog;

/* Called after a successful save with the new settings (borrowed; clone it
 * if you need to keep it after the callback returns). */
typedef void (*RhSettingsAppliedFunc)(const RhSettings *settings,
                                      gpointer user_data);

/* Called when the settings window is being destroyed (Cancel, Apply, close);
 * the dialog pointer must not be used afterwards. */
typedef void (*RhSettingsDialogClosedFunc)(gpointer user_data);

typedef struct {
    const char *home;    /* canonical installation directory */
    const char *version; /* detected Gradle version */
    const char *source;  /* GRADLE_HOME, PATH, wrapper, settings */
} RhSettingsGradleChoice;

typedef struct {
    const char *home;
    const char *version;
    int major;
    gboolean has_compiler;
    gboolean temurin;
    gboolean recommended; /* engine's recommended Gradle/project JDK */
} RhSettingsJdkChoice;

/* Show the settings window transient for @parent and return its handle.
 * on_closed may be NULL. */
RhSettingsDialog *rh_settings_dialog_present(
    GtkWindow *parent, const RhSettings *current,
    RhSettingsAppliedFunc on_applied, gpointer user_data,
    RhSettingsDialogClosedFunc on_closed, gpointer closed_data);

/* Replace the detected Gradle/JDK dropdown choices; the currently typed path
 * is preserved and shown as a custom entry if it does not match a choice. */
void rh_settings_dialog_set_gradle_choices(RhSettingsDialog *dialog,
                                           const RhSettingsGradleChoice *choices,
                                           guint count);
void rh_settings_dialog_set_jdk_choices(RhSettingsDialog *dialog,
                                        const RhSettingsJdkChoice *choices,
                                        guint count);

/* Update the discovery status line (e.g. progress or failure message). */
void rh_settings_dialog_set_discovery_status(RhSettingsDialog *dialog,
                                             const char *text);

#endif /* REICHIDE_UI_SETTINGS_DIALOG_H */
