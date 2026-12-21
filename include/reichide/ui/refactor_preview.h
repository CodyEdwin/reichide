/*
 * reichide/ui/refactor_preview.h — modal changed-files + diff preview dialog.
 *
 * Responsibility: show a WorkspaceEdit preview (list of changed files with
 * per-file diffs) and ask the user to Apply or Cancel. The dialog copies the
 * preview data; on Apply it invokes @on_apply, and always invokes @on_destroy
 * exactly once before freeing its own state so callers can release pending
 * edit copies after the dialog closes.
 */
#ifndef REICHIDE_UI_REFACTOR_PREVIEW_H
#define REICHIDE_UI_REFACTOR_PREVIEW_H

#include <gtk/gtk.h>

#include "reichide/ui/lsp_bridge.h"

typedef void (*RhRefactorPreviewApplyFunc)(gpointer user_data);
typedef void (*RhRefactorPreviewDestroyFunc)(gpointer user_data);

/* @files is a GPtrArray of RhEditPreviewFile* (borrowed only during the
 * call). @on_destroy may be NULL; @on_apply may be NULL. */
void rh_refactor_preview_present(GtkWindow *parent, const char *title,
                                 GPtrArray *files,
                                 RhRefactorPreviewApplyFunc on_apply,
                                 RhRefactorPreviewDestroyFunc on_destroy,
                                 gpointer user_data);

#endif /* REICHIDE_UI_REFACTOR_PREVIEW_H */
