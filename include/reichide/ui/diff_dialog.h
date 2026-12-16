/*
 * reichide/ui/diff_dialog.h — read-only unified diff viewer dialog.
 *
 * Responsibility: present a modal Compare editor window between two texts
 * (local history, refactoring preview, ...). Lines are rendered with
 * core/diff LCS colors and old/new line numbers; text is selectable/copyable.
 */
#ifndef REICHIDE_UI_DIFF_DIALOG_H
#define REICHIDE_UI_DIFF_DIALOG_H

#include <gtk/gtk.h>

void rh_diff_dialog_present(GtkWindow *parent, const char *title,
                            const char *left_label, const char *left_text,
                            const char *right_label, const char *right_text);

#endif /* REICHIDE_UI_DIFF_DIALOG_H */
