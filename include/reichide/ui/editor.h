/*
 * reichide/ui/editor.h — tabbed text editor widget (GtkTextView + gutter).
 *
 * Responsibility: one open document view. Owns the GtkTextView buffer, line
 * number gutter, syntax tags for Java, dirty flag and file load/save. The
 * application embeds rh_editor_get_widget() in a notebook page and subscribes
 * to changed/cursor callbacks for tab titles and status bar updates.
 *
 * The editor copies the numeric/boolean editor settings it needs when
 * rh_editor_apply_settings() is called, so it never keeps a dangling pointer
 * into the application's settings object.
 */
#ifndef REICHIDE_UI_EDITOR_H
#define REICHIDE_UI_EDITOR_H

#include <glib.h>
#include <gtk/gtk.h>

#include "reichide/core/settings.h"

typedef struct _RhEditor RhEditor;

/* Called when dirty state or content changes (on the main thread). */
typedef void (*RhEditorChangedFunc)(RhEditor *editor, gpointer user_data);
/* Called when the cursor line/column changes (1-based line, 1-based column). */
typedef void (*RhEditorCursorFunc)(RhEditor *editor, int line, int column,
                                   gpointer user_data);
/* Called after a user-originated buffer edit (not load/programmatic edits). */
typedef void (*RhEditorEditFunc)(RhEditor *editor, gpointer user_data);
/* Called after the pointer dwells over a word (mouse hover); @char_offset is
 * the 0-based character offset under the pointer. */
typedef void (*RhEditorHoverFunc)(RhEditor *editor, int char_offset,
                                  gpointer user_data);
/* Called when the user accepts an inline completion row. @index is the
 * caller-provided RhCompletionEntry.index. */
typedef void (*RhEditorCompletionAcceptFunc)(RhEditor *editor, int index,
                                             gpointer user_data);

/* One row offered to the inline completion popup. Strings are copied. */
typedef struct {
    const char *label;       /* primary completion text, e.g. "out : PrintStream" */
    const char *detail;      /* secondary detail (may be NULL) */
    const char *filter_text; /* text matched against typed prefix (may be NULL) */
    const char *commit_chars;/* characters that accept this item (may be NULL) */
    gboolean deprecated;     /* render with deprecation marker/style */
    int index;               /* returned verbatim via accept callback */
} RhCompletionEntry;

/* Called when the highlighted completion row changes (for lazy resolve). */
typedef void (*RhEditorCompletionSelectFunc)(RhEditor *editor, int index,
                                             gpointer user_data);

/* Create an empty untitled editor. */
RhEditor *rh_editor_new(const RhSettings *settings);
void rh_editor_free(RhEditor *self);

/* The top-level widget (GtkBox) to put into a notebook page. */
GtkWidget *rh_editor_get_widget(RhEditor *self);

/* Load @path into the buffer; on failure returns FALSE with @error and leaves
 * the previous document intact. */
gboolean rh_editor_load_file(RhEditor *self, const char *path, GError **error);
/* Save the current buffer to its path (see rh_editor_set_path). */
gboolean rh_editor_save(RhEditor *self, GError **error);

const char *rh_editor_get_path(const RhEditor *self);
void rh_editor_set_path(RhEditor *self, const char *path);
const char *rh_editor_get_title(const RhEditor *self); /* basename or Untitled */
gboolean rh_editor_is_dirty(const RhEditor *self);
void rh_editor_mark_clean(RhEditor *self);

/* Apply live editor preferences (tab width, wrap, gutter, indentation...). */
void rh_editor_apply_settings(RhEditor *self, const RhSettings *settings);

/* Editing actions used by application menu/shortcuts. */
void rh_editor_undo(RhEditor *self);
void rh_editor_redo(RhEditor *self);
void rh_editor_focus(RhEditor *self);
/* Multi-cursor helpers: Alt+Click already adds cursors; these add a cursor
 * one line above/below every active cursor at the same column (column
 * selection) and clear extra cursors explicitly. */
void rh_editor_add_cursor_above(RhEditor *self);
void rh_editor_add_cursor_below(RhEditor *self);
void rh_editor_clear_extra_cursors(RhEditor *self);

/* Subscribe to dirty changes / cursor movement. Only one subscriber per
 * callback kind; pass NULL to clear. */
void rh_editor_set_changed_callback(RhEditor *self, RhEditorChangedFunc cb,
                                    gpointer user_data);
void rh_editor_set_edit_callback(RhEditor *self, RhEditorEditFunc cb,
                                 gpointer user_data);
void rh_editor_set_cursor_callback(RhEditor *self, RhEditorCursorFunc cb,
                                   gpointer user_data);
void rh_editor_set_hover_callback(RhEditor *self, RhEditorHoverFunc cb,
                                  gpointer user_data);
void rh_editor_get_cursor(const RhEditor *self, int *line, int *column);
/* TRUE when @char_offset is still the word currently under the pointer. */
gboolean rh_editor_hover_active_at(const RhEditor *self, int char_offset);
/* TRUE while a replace_range() programmatic edit is being applied. */
gboolean rh_editor_is_programmatic_edit(const RhEditor *self);

/* ---- LSP integration hooks ------------------------------------------- */

/* Semantic token span in GtkTextBuffer character offsets; @type is a
 * server-legend token type name ("keyword", "method", "type", ...). The
 * editor copies/stores nothing: tags are applied immediately. */
typedef struct {
    int start_char;
    int end_char;
    const char *type;
} RhSemanticSpan;

void rh_editor_set_semantic_spans(RhEditor *self,
                                  const RhSemanticSpan *spans, guint n_spans);
void rh_editor_clear_semantic_spans(RhEditor *self);

/* Diagnostics drawn as squiggly underlines; severity matches LSP
 * (1 error, 2 warning, 3 info, 4 hint). */
void rh_editor_clear_lsp_diagnostics(RhEditor *self);
void rh_editor_add_lsp_diagnostic(RhEditor *self, int start_char,
                                  int end_char, int severity,
                                  const char *message);
/* Diagnostic with LSP tags bitmask (1 unnecessary, 2 deprecated) for fading
 * and strikethrough; also recorded for the gutter marker rail. */
void rh_editor_add_lsp_diagnostic_tagged(RhEditor *self, int start_char,
                                         int end_char, int severity,
                                         int tags, const char *message);

/* Convert between LSP (0-based line, UTF-16 character) and buffer character
 * offsets. offset_from_lsp returns -1 when line is out of range. */
int rh_editor_offset_from_lsp(const RhEditor *self, int line, int character);
void rh_editor_lsp_from_offset(const RhEditor *self, int offset, int *line,
                               int *character);

/* Text/document access used by the LSP bridge. rh_editor_get_text returns
 * newly allocated UTF-8 text (caller frees). */
char *rh_editor_get_text(const RhEditor *self, gsize *out_len);
int rh_editor_get_cursor_offset(const RhEditor *self);
void rh_editor_set_cursor_offset(RhEditor *self, int offset);
gboolean rh_editor_get_selection(const RhEditor *self, int *start_char,
                                 int *end_char);
/* Replace [start_char, end_char) with @text as one undoable edit. */
gboolean rh_editor_replace_range(RhEditor *self, int start_char, int end_char,
                                 const char *text);

/* Show a dismissible hover popover near the cursor or at @char_offset. */
void rh_editor_show_popup(RhEditor *self, const char *text);
void rh_editor_show_popup_at(RhEditor *self, int char_offset,
                             const char *text);
/* Show a diagnostic popover with Pango @markup and a "Quick Fix…" action
 * button (delivered via the hover action callback as QUICK_FIX). */
void rh_editor_show_quickfix_popup_at(RhEditor *self, int char_offset,
                                      const char *markup);
void rh_editor_hide_popup(RhEditor *self);
/* Highlight the LSP hover range; cleared automatically when popup hides or
 * when set with an invalid/empty range. */
void rh_editor_set_hover_range(RhEditor *self, int start_char, int end_char);
/* Parameter/signature hint popup anchored near @char_offset; stays visible
 * while typing arguments until Escape/Enter/')'/click. */
void rh_editor_show_signature_at(RhEditor *self, int char_offset,
                                 const char *text);
void rh_editor_hide_signature(RhEditor *self);

/* Inline LSP completion popup anchored under the cursor. The popup filters
 * rows against the identifier prefix before the cursor as the user types;
 * Up/Down/PageUp/PageDown choose, Enter/Tab accept, Escape closes, and
 * clicking a row accepts it. The text view keeps keyboard focus. */
void rh_editor_show_completions(RhEditor *self,
                                const RhCompletionEntry *entries, guint n_entries,
                                RhEditorCompletionAcceptFunc on_accept,
                                gpointer user_data);
void rh_editor_hide_completions(RhEditor *self);
gboolean rh_editor_completion_visible(const RhEditor *self);
void rh_editor_set_completion_select_callback(RhEditor *self,
                                              RhEditorCompletionSelectFunc cb,
                                              gpointer user_data);
/* Optional window-level overlay host so completion/hover/signature popups
 * can draw above sibling panels (bottom output/terminal/debug). NULL reverts
 * to the editor's own overlay. */
void rh_editor_set_overlay_host(RhEditor *self, GtkWidget *host);
/* Show resolved documentation in a footer inside the completion popup. */
void rh_editor_show_completion_doc(RhEditor *self, const char *markup);

/* Snippet template navigation: after applying a completion template, Tab
 * (and Shift+Tab) cycles through the placeholder stops in order and finally
 * places the caret at @exit_char after the snippet (e.g. after `);`). */
typedef struct {
    int start_char;
    int end_char;
} RhEditorSnippetStop;
void rh_editor_begin_snippet(RhEditor *self,
                             const RhEditorSnippetStop *stops, guint n_stops,
                             int exit_char);
void rh_editor_end_snippet(RhEditor *self);
gboolean rh_editor_snippet_active(const RhEditor *self);

/* Select [start_char, end_char) (clamped; reversed bounds accepted) and
 * scroll it into view. Returns FALSE for NULL/invalid editor. */
gboolean rh_editor_select_range(RhEditor *self, int start_char, int end_char);
/* Number of lines in the buffer (a trailing newline counts as a last empty
 * line, matching line numbers in the gutter and rh_editor_get_cursor). */
int rh_editor_get_line_count(const RhEditor *self);
/* Newly allocated selected text (empty string when nothing is selected). */
char *rh_editor_get_selection_text(const RhEditor *self);

/* Hover popup actionable buttons (Go to Definition / Open Declaration). */
typedef enum {
    RH_EDITOR_HOVER_ACTION_DEFINITION = 1,
    RH_EDITOR_HOVER_ACTION_DECLARATION = 2,
    RH_EDITOR_HOVER_ACTION_QUICK_FIX = 3,
} RhEditorHoverAction;
typedef void (*RhEditorHoverActionFunc)(RhEditor *editor, int action,
                                        int char_offset, gpointer user_data);
void rh_editor_set_hover_action_callback(RhEditor *self,
                                         RhEditorHoverActionFunc cb,
                                         gpointer user_data);
/* Ctrl+Click on a word in the editor; receives the character offset under
 * the pointer. */
typedef void (*RhEditorCtrlClickFunc)(RhEditor *editor, int char_offset,
                                      gpointer user_data);
void rh_editor_set_ctrl_click_callback(RhEditor *self,
                                       RhEditorCtrlClickFunc cb,
                                       gpointer user_data);

/* Inlay hints displayed as dim overlay labels at character offsets. */
typedef struct {
    int char_offset;
    const char *label;
} RhEditorInlayHint;
void rh_editor_set_inlay_hints(RhEditor *self,
                               const RhEditorInlayHint *hints, guint n_hints);
void rh_editor_clear_inlay_hints(RhEditor *self);

/* Code lens overlay labels anchored at character offsets; clicking calls the
 * activation callback with the entry's caller-supplied index. */
typedef struct {
    int char_offset;
    const char *label;
} RhEditorCodeLens;
typedef void (*RhEditorLensActivateFunc)(RhEditor *editor, int index,
                                         gpointer user_data);
void rh_editor_set_code_lenses(RhEditor *self, const RhEditorCodeLens *lenses,
                               guint n_lenses,
                               RhEditorLensActivateFunc on_activate,
                               gpointer user_data);
void rh_editor_clear_code_lenses(RhEditor *self);

/* Folding ranges use 0-based inclusive line numbers. */
typedef struct {
    int start_line;
    int end_line;
    gboolean folded;
} RhEditorFoldRange;
void rh_editor_set_folding_ranges(RhEditor *self,
                                  const RhEditorFoldRange *ranges,
                                  guint n_ranges);
void rh_editor_toggle_fold_at_cursor(RhEditor *self);
void rh_editor_fold_all(RhEditor *self);
void rh_editor_unfold_all(RhEditor *self);
gboolean rh_editor_fold_at_line(RhEditor *self, int line0);

/* Breakpoint markers drawn in the gutter (0-based line numbers). */
void rh_editor_set_breakpoints(RhEditor *self, const int *lines0,
                               guint n_lines);

/* Occurrence highlighting from LSP documentHighlight (background spans). */
typedef struct {
    int start_char;
    int end_char;
} RhEditorHighlightSpan;
void rh_editor_set_highlight_spans(RhEditor *self,
                                   const RhEditorHighlightSpan *spans,
                                   guint n_spans);
void rh_editor_clear_highlight_spans(RhEditor *self);
/* Move the caret to the matching bracket (), [], {} near it. */
gboolean rh_editor_go_to_matching_bracket(RhEditor *self);

/* ---- line editing actions (implemented via core/textedit) ------------ */
void rh_editor_toggle_comment(RhEditor *self);
void rh_editor_duplicate(RhEditor *self);
void rh_editor_move_lines(RhEditor *self, int direction); /* -1 up, +1 down */
void rh_editor_indent_lines(RhEditor *self, gboolean outdent);

#endif /* REICHIDE_UI_EDITOR_H */
