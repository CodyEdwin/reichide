/*
 * reichide/ui/run_configs_dialog.h — manager for saved Gradle run configs.
 *
 * Responsibility: modal editor over a private clone of RhRunConfigs where the
 * user can create, edit and delete named task/argument configurations. The
 * list is only applied on Apply (Cancel discards edits); validation errors
 * come from core/run_configs and are shown inline.
 *
 * Ownership: the dialog is self-contained and freed when its window is
 * destroyed. @configs is borrowed for cloning at present time; on_saved
 * receives a borrowed clone that stays valid only for the callback (clone it
 * if you need to keep it).
 */
#ifndef REICHIDE_UI_RUN_CONFIGS_DIALOG_H
#define REICHIDE_UI_RUN_CONFIGS_DIALOG_H

#include <gtk/gtk.h>

#include "reichide/core/run_configs.h"

typedef void (*RhRunConfigsSavedFunc)(const RhRunConfigs *configs,
                                      gpointer user_data);

void rh_run_configs_dialog_present(GtkWindow *parent,
                                   const RhRunConfigs *configs,
                                   RhRunConfigsSavedFunc on_saved,
                                   gpointer user_data);

#endif /* REICHIDE_UI_RUN_CONFIGS_DIALOG_H */
