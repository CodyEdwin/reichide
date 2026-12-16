/*
 * reichide/ui/junit_results_dialog.h — JUnit failure browser + rerun action.
 */
#ifndef REICHIDE_UI_JUNIT_RESULTS_DIALOG_H
#define REICHIDE_UI_JUNIT_RESULTS_DIALOG_H

#include <gtk/gtk.h>
#include "reichide/core/junit_results.h"

/* Receives a borrowed GPtrArray of char* test filters (class.method). */
typedef void (*RhJunitRerunFunc)(GPtrArray *filters, gpointer user_data);

/* Takes ownership of @failures (may be NULL for zero failures). */
void rh_junit_results_dialog_present(GtkWindow *parent, const char *title,
                                     GPtrArray *failures,
                                     RhJunitRerunFunc rerun_cb,
                                     gpointer user_data);

#endif /* REICHIDE_UI_JUNIT_RESULTS_DIALOG_H */
