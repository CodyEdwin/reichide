/*
 * reichide/ui/java_runs_dialog.h — manager for saved Java run configurations.
 *
 * Responsibility: modal editor over a private clone of RhJavaRuns where the
 * user creates, edits and deletes named Java launches (main class, program
 * arguments, VM arguments, working directory, environment variables). Changes
 * apply only on Apply; core/java_runs validation errors appear inline.
 */
#ifndef REICHIDE_UI_JAVA_RUNS_DIALOG_H
#define REICHIDE_UI_JAVA_RUNS_DIALOG_H

#include <gtk/gtk.h>

#include "reichide/core/java_runs.h"

typedef void (*RhJavaRunsSavedFunc)(const RhJavaRuns *runs,
                                    gpointer user_data);

void rh_java_runs_dialog_present(GtkWindow *parent, const RhJavaRuns *runs,
                                 RhJavaRunsSavedFunc on_saved,
                                 gpointer user_data);

#endif /* REICHIDE_UI_JAVA_RUNS_DIALOG_H */
