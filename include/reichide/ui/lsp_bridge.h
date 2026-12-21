/*
 * reichide/ui/lsp_bridge.h — glue between editors and the Java engine's jdtls.
 *
 * Responsibility: manage LSP document lifecycle for open Java editors, decode
 * semantic tokens and diagnostics into RhEditor tags, and expose language
 * feature requests (hover, definition, formatting, completion, references,
 * rename, code actions) to the application. The bridge does not depend on
 * app internals: results are reported through callbacks and editor APIs.
 *
 * Threading: all functions and callbacks run on the GTK main loop. Pending
 * request contexts are tracked so stopping/freeing the bridge cannot deliver
 * callbacks into freed editors.
 */
#ifndef REICHIDE_UI_LSP_BRIDGE_H
#define REICHIDE_UI_LSP_BRIDGE_H

#include <glib.h>
#include <json-glib/json-glib.h>

#include "reichide/core/settings.h"
#include "reichide/engine/engine.h"
#include "reichide/ui/editor.h"

typedef struct _RhLspBridge RhLspBridge;

/* Status changes (starting/ready/error) shown in the app status bar. */
typedef void (*RhLspStatusFunc)(const char *message, gboolean ready,
                                gpointer user_data);
/* Human-readable lines for the Output panel. */
typedef void (*RhLspLogFunc)(const char *message, gpointer user_data);
/* Hover text result (plain/markdown-ish text); @anchor_offset is the 0-based
 * character offset the request was made at (for popup placement). */
typedef void (*RhLspHoverFunc)(RhEditor *editor, const char *text,
                               int anchor_offset, gpointer user_data);
/* Signature-help formatted text; NULL/empty means hide the hint popup. */
typedef void (*RhLspSignatureFunc)(RhEditor *editor, const char *text,
                                   int anchor_offset, gpointer user_data);
/* Definition/reference targets: list of file paths + line/character. */
typedef void (*RhLspLocationsFunc)(RhEditor *source, JsonNode *locations,
                                   gpointer user_data);
/* Raw completion result (CompletionList or CompletionItem[]); the UI picks
 * an item and calls rh_lsp_bridge_apply_completion(). @request_offset is the
 * cursor offset when the request was issued (for stale-result checks). */
typedef void (*RhLspCompletionFunc)(RhEditor *editor, JsonNode *result,
                                    int request_offset, gpointer user_data);
/* Document/workspace symbol results (SymbolInformation[] / DocumentSymbol[]). */
typedef void (*RhLspSymbolsFunc)(RhEditor *source, JsonNode *result,
                                 gboolean workspace, gpointer user_data);
/* Code-action results (Command | CodeAction array). */
typedef void (*RhLspCodeActionsFunc)(RhEditor *editor, JsonNode *result,
                                     gpointer user_data);
/* Latest diagnostics array for @uri (borrowed during the call), including
 * empty arrays. Calling with uri == NULL (or diagnostics == NULL) means the
 * server stopped / all problems should be cleared. */
typedef void (*RhLspDiagnosticsFunc)(const char *uri, JsonNode *diagnostics,
                                     gpointer user_data);
/* Completion item documentation resolved lazily (Pango markup). */
typedef void (*RhLspCompletionResolvedFunc)(RhEditor *editor,
                                            const char *label,
                                            const char *markup,
                                            gpointer user_data);
/* Raw LSP result callbacks for editor visual features. */
typedef void (*RhLspRawResultFunc)(RhEditor *editor, JsonNode *result,
                                   gpointer user_data);
/* Peek definition/references; @result is Location/Location[]. */
typedef void (*RhLspPeekFunc)(RhEditor *editor, JsonNode *result,
                              gboolean references, gpointer user_data);
/* Called after a server-triggered edit was applied to @editor; @source is
 * "format" for formatting/rangeFormatting or "command" for executeCommand. */
typedef void (*RhLspDocumentEditFunc)(RhEditor *editor, const char *source,
                                      gpointer user_data);
/* Hover result range (character offsets) for highlighting. */
typedef void (*RhLspHoverRangeFunc)(RhEditor *editor, int start_char,
                                    int end_char, gpointer user_data);
/* Resolved CodeAction from codeAction/resolve. */
typedef void (*RhLspCodeActionResolvedFunc)(RhEditor *editor, JsonNode *action,
                                            gpointer user_data);
/* Server-issued workspace/executeClientCommand payload. */
typedef void (*RhLspClientCommandFunc)(JsonNode *params, gpointer user_data);
/* Server progress ($/progress): @kind is begin/report/end, @percentage is -1
 * when absent. Strings may be empty and are borrowed for the call. */
typedef void (*RhLspProgressFunc)(const char *token, const char *kind,
                                  const char *title, const char *message,
                                  int percentage, gpointer user_data);
/* Actionable server notification (language/actionableNotification). */
typedef void (*RhLspActionableFunc)(const char *type, const char *message,
                                    gpointer user_data);
/* Called immediately before/after a WorkspaceEdit is applied (for snapshots/
 * undo and audit logging). @edit is borrowed for the call. */
typedef void (*RhLspWorkspaceEditFunc)(JsonNode *edit, gpointer user_data);

/* One document changed by a WorkspaceEdit preview; strings are owned by the
 * preview file and freed with rh_edit_preview_file_free(). */
typedef struct {
    char *uri;
    char *path;
    char *before;
    char *after;
    int added;
    int removed;
} RhEditPreviewFile;

void rh_edit_preview_file_free(gpointer data);

typedef struct {
    RhLspStatusFunc status;
    RhLspLogFunc log;
    RhLspHoverFunc hover;
    RhLspSignatureFunc signature;
    RhLspLocationsFunc locations;
    RhLspCompletionFunc completion;
    RhLspCompletionResolvedFunc completion_resolved;
    RhLspSymbolsFunc symbols;
    RhLspCodeActionsFunc code_actions;
    RhLspDiagnosticsFunc diagnostics;
    RhLspRawResultFunc inlay_hints;
    RhLspRawResultFunc code_lens;
    RhLspRawResultFunc code_lens_resolved;
    RhLspRawResultFunc folding_ranges;
    RhLspRawResultFunc linked_editing;
    RhLspPeekFunc peek;
    RhLspDocumentEditFunc edit_applied;
    RhLspHoverRangeFunc hover_range;
    RhLspCodeActionResolvedFunc code_action_resolved;
    RhLspClientCommandFunc client_command;
    RhLspProgressFunc progress;
    RhLspActionableFunc actionable;
    RhLspWorkspaceEditFunc workspace_edit_before;
    RhLspWorkspaceEditFunc workspace_edit_after;
} RhLspCallbacks;

RhLspBridge *rh_lsp_bridge_new(RhEngine *engine, const RhLspCallbacks *callbacks,
                               gpointer user_data);
void rh_lsp_bridge_free(RhLspBridge *self);

/* Start jdtls for @workspace (through engine lsp.start). Stops any previous
 * server first. Documents already registered are opened when ready. */
void rh_lsp_bridge_start(RhLspBridge *self, const char *workspace,
                         const RhSettings *settings);
void rh_lsp_bridge_restart(RhLspBridge *self, const char *workspace,
                           const RhSettings *settings);
void rh_lsp_bridge_stop(RhLspBridge *self);
gboolean rh_lsp_bridge_is_ready(const RhLspBridge *self);

/* Document lifecycle; safe to call before the server is ready. */
void rh_lsp_bridge_open_document(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_document_changed(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_document_saved(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_close_document(RhLspBridge *self, RhEditor *editor);

/* Engine event dispatcher: call for every engine event; lsp.* events are
 * consumed here, others ignored. */
void rh_lsp_bridge_handle_event(RhLspBridge *self, const char *event,
                                JsonNode *data);

/* ---- language features (all async; results via callbacks/editor) ----- */

/* Request hover at the current cursor or an explicit character offset;
 * calls callbacks.hover with text. */
void rh_lsp_bridge_hover(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_hover_at(RhLspBridge *self, RhEditor *editor,
                            int char_offset);
/* F12: go to definition; calls callbacks.locations with Location/Location[]. */
void rh_lsp_bridge_definition(RhLspBridge *self, RhEditor *editor);
/* Go to declaration / implementation / type definition at the cursor. */
void rh_lsp_bridge_declaration(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_implementation(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_type_definition(RhLspBridge *self, RhEditor *editor);
/* Shift+F12: find references; calls callbacks.locations with Location[]. */
void rh_lsp_bridge_references(RhLspBridge *self, RhEditor *editor);
/* Highlight occurrences of the symbol at the cursor via documentHighlight. */
void rh_lsp_bridge_document_highlights(RhLspBridge *self, RhEditor *editor);
/* Expand the current selection to the next enclosing selectionRange. */
void rh_lsp_bridge_selection_range(RhLspBridge *self, RhEditor *editor);
/* Format the whole document or current selection/line via rangeFormatting. */
void rh_lsp_bridge_format(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_format_range(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_format_range_offsets(RhLspBridge *self, RhEditor *editor,
                                        int start_char, int end_char);
void rh_lsp_bridge_format_on_type(RhLspBridge *self, RhEditor *editor,
                                  const char *ch);
/* Request completion at the cursor; calls callbacks.completion with the raw
 * result. Selecting an item calls rh_lsp_bridge_apply_completion().
 * complete_with_context passes LSP triggerKind (1 invoked, 2 trigger
 * character, 3 incomplete completions) and optional triggerCharacter. */
void rh_lsp_bridge_complete(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_complete_with_context(RhLspBridge *self, RhEditor *editor,
                                         int trigger_kind,
                                         const char *trigger_char);
/* Insert a chosen CompletionItem (textEdit/insertText + word prefix +
 * additionalTextEdits) into @editor. */
gboolean rh_lsp_bridge_apply_completion(RhLspBridge *self, RhEditor *editor,
                                        JsonNode *item);
/* Signature help at cursor; formatted text is shown via callbacks.hover. */
void rh_lsp_bridge_signature_help(RhLspBridge *self, RhEditor *editor);
/* Code actions available at the cursor; calls callbacks.code_actions. */
void rh_lsp_bridge_code_actions(RhLspBridge *self, RhEditor *editor);
/* Code actions for a specific diagnostic range (Problems quick fix). */
void rh_lsp_bridge_code_actions_for_diagnostic(RhLspBridge *self,
                                               RhEditor *editor,
                                               int start_line,
                                               int start_char, int end_line,
                                               int end_char,
                                               JsonNode *diagnostic);
/* Cancel a pending completion request (called on new request/stale). */
void rh_lsp_bridge_cancel_completion(RhLspBridge *self);
/* Filtered actions (`source`, `refactor`, `quickfix`...) for Java menus. */
void rh_lsp_bridge_code_actions_filtered(RhLspBridge *self, RhEditor *editor,
                                         const char *only_kind);
/* Notify jdtls of watched file create/change/delete (LSP FileChangeType
 * 1=created, 2=changed, 3=deleted). Safe when the server is not running. */
void rh_lsp_bridge_notify_file_changed(RhLspBridge *self, const char *path,
                                       int change_type);
/* Apply a Command/CodeAction object (edit and/or executeCommand). */
void rh_lsp_bridge_apply_code_action(RhLspBridge *self, RhEditor *editor,
                                     JsonNode *action);
/* Resolve a CodeAction lazily (codeAction/resolve) then deliver it via
 * callbacks.code_action_resolved. */
void rh_lsp_bridge_resolve_code_action(RhLspBridge *self, RhEditor *editor,
                                       JsonNode *action);
/* Organize imports for the document via the JDT LS command. */
void rh_lsp_bridge_organize_imports(RhLspBridge *self, RhEditor *editor);
/* Run JDT LS source.cleanUp for the document and apply the resulting edit;
 * always invokes callbacks.edit_applied(editor, "cleanup") when done. */
void rh_lsp_bridge_cleanup(RhLspBridge *self, RhEditor *editor);
/* Ask jdtls to import/reload workspace projects (java.project.import). */
void rh_lsp_bridge_import_projects(RhLspBridge *self);
/* Document symbols for @editor or workspace symbols matching @query;
 * calls callbacks.symbols. Workspace symbols work even with no open doc. */
void rh_lsp_bridge_document_symbols(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_workspace_symbols(RhLspBridge *self, RhEditor *editor,
                                     const char *query);
/* Rename symbol; applies returned WorkspaceEdit to open editors / files. */
void rh_lsp_bridge_rename(RhLspBridge *self, RhEditor *editor,
                          const char *new_name);

/* ---- extended language features ------------------------------------- */

/* Resolve documentation/detail lazily for a completion item. */
void rh_lsp_bridge_resolve_completion(RhLspBridge *self, RhEditor *editor,
                                      JsonNode *item);
/* Inlay hints, code lenses and folding ranges for the document. */
void rh_lsp_bridge_inlay_hints(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_code_lens(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_resolve_code_lens(RhLspBridge *self, RhEditor *editor,
                                     JsonNode *lens);
void rh_lsp_bridge_folding_ranges(RhLspBridge *self, RhEditor *editor);
/* Pull diagnostics (`textDocument/diagnostic`). */
void rh_lsp_bridge_pull_diagnostics(RhLspBridge *self, RhEditor *editor);
/* Call hierarchy incoming/outgoing at cursor; results via locations. */
void rh_lsp_bridge_call_hierarchy(RhLspBridge *self, RhEditor *editor,
                                  gboolean incoming);
/* Type hierarchy supertypes/subtypes at cursor; results via locations. */
void rh_lsp_bridge_type_hierarchy(RhLspBridge *self, RhEditor *editor,
                                  gboolean supertypes);
/* Peek definition or references at cursor; results via callbacks.peek. */
void rh_lsp_bridge_peek(RhLspBridge *self, RhEditor *editor,
                        gboolean references);
/* Execute an arbitrary workspace command through jdtls. */
void rh_lsp_bridge_execute_command(RhLspBridge *self, RhEditor *editor,
                                   const char *command,
                                   JsonNode *arguments);
/* Notify jdtls after a file/folder was renamed (runs willRenameFiles and
 * applies its WorkspaceEdit, then sends didRenameFiles). */
void rh_lsp_bridge_file_renamed(RhLspBridge *self, const char *old_path,
                                const char *new_path);
/* Push configured preferences to the running language server. */
void rh_lsp_bridge_configure(RhLspBridge *self, const RhSettings *settings);
/* Apply a standalone WorkspaceEdit JSON object (used by tests/peek actions). */
void rh_lsp_bridge_apply_workspace_edit(RhLspBridge *self, JsonNode *edit);
/* Compute before/after previews for a WorkspaceEdit without modifying any
 * document or file. Returns a GPtrArray of RhEditPreviewFile* (free with
 * g_ptr_array_unref); documents with no net change are omitted. */
GPtrArray *rh_lsp_bridge_preview_workspace_edit(RhLspBridge *self,
                                                JsonNode *edit);
/* Request linked editing ranges at cursor; results via linked_editing. */
void rh_lsp_bridge_linked_editing(RhLspBridge *self, RhEditor *editor);

#endif /* REICHIDE_UI_LSP_BRIDGE_H */
