/*
 * reichide/ui/find_replace.h — in-editor Find and Replace popover.
 *
 * Responsibility: own the Ctrl+F / Ctrl+H popover attached to an RhEditor:
 * search entry, replace row, previous/next, match count, case-sensitive and
 * regex toggles, Replace, Replace All and Escape/close handling. Matching is
 * implemented by core/search's RhTextPattern over the editor's UTF-8 buffer;
 * edits go through the editor's undoable replace/select APIs so LSP
 * didChange and dirty tracking fire normally.
 *
 * Lifetime: the popover is parented to the editor widget and destroyed with
 * it; the module stores no global state. Calling present again reuses the
 * existing popover, optionally reveals the replace row, prefills a selected
 * single-line query and focuses the search entry.
 */
#ifndef REICHIDE_UI_FIND_REPLACE_H
#define REICHIDE_UI_FIND_REPLACE_H

#include <glib.h>

#include "reichide/ui/editor.h"

/* Show the popover for @editor. NULL-safe. */
void rh_find_replace_present(RhEditor *editor, gboolean show_replace);

#endif /* REICHIDE_UI_FIND_REPLACE_H */
