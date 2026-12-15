/*
 * reichide/ui/app.h — application controller and main window.
 *
 * Responsibility: own the application-wide state (settings, workspace tree,
 * open editor tabs, engine process) and wire GTK actions/menus/dialogs to the
 * focused editor and the headless engine. UI modules (editor, project tree,
 * settings dialog, theme) stay independent and communicate through callbacks.
 */
#ifndef REICHIDE_UI_APP_H
#define REICHIDE_UI_APP_H

#include <gtk/gtk.h>

typedef struct _RhApp RhApp;

/* Create the controller bound to @gtk_app (application actions are registered
 * in the startup handler). @smoke makes the window auto-quit after showing. */
RhApp *rh_app_new(GtkApplication *gtk_app, gboolean smoke);
void rh_app_free(RhApp *self);

/* Queue a folder or file path (CLI argument) to open when activated. */
void rh_app_add_initial_path(RhApp *self, const char *path);

/* GtkApplication signal handlers. */
void rh_app_startup(GApplication *application, gpointer user_data);
void rh_app_activate(GApplication *application, gpointer user_data);
void rh_app_shutdown(GApplication *application, gpointer user_data);

#endif /* REICHIDE_UI_APP_H */
