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
    int index;               /* returned verbatim via accept callback */
} RhCompletionEntry;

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
void rh_editor_hide_popup(RhEditor *self);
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

/* ---- line editing actions (implemented via core/textedit) ------------ */
void rh_editor_toggle_comment(RhEditor *self);
void rh_editor_duplicate(RhEditor *self);
void rh_editor_move_lines(RhEditor *self, int direction); /* -1 up, +1 down */
void rh_editor_indent_lines(RhEditor *self, gboolean outdent);

#endif /* REICHIDE_UI_EDITOR_H */
