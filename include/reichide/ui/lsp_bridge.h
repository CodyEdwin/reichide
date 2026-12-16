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

typedef struct {
    RhLspStatusFunc status;
    RhLspLogFunc log;
    RhLspHoverFunc hover;
    RhLspSignatureFunc signature;
    RhLspLocationsFunc locations;
    RhLspCompletionFunc completion;
    RhLspSymbolsFunc symbols;
    RhLspCodeActionsFunc code_actions;
    RhLspDiagnosticsFunc diagnostics;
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
/* Shift+F12: find references; calls callbacks.locations with Location[]. */
void rh_lsp_bridge_references(RhLspBridge *self, RhEditor *editor);
/* Format the whole document by applying LSP TextEdits to the editor. */
void rh_lsp_bridge_format(RhLspBridge *self, RhEditor *editor);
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
/* Apply a Command/CodeAction object (edit and/or executeCommand). */
void rh_lsp_bridge_apply_code_action(RhLspBridge *self, RhEditor *editor,
                                     JsonNode *action);
/* Organize imports for the document via the JDT LS command. */
void rh_lsp_bridge_organize_imports(RhLspBridge *self, RhEditor *editor);
/* Document symbols for @editor or workspace symbols matching @query;
 * calls callbacks.symbols. Workspace symbols work even with no open doc. */
void rh_lsp_bridge_document_symbols(RhLspBridge *self, RhEditor *editor);
void rh_lsp_bridge_workspace_symbols(RhLspBridge *self, RhEditor *editor,
                                     const char *query);
/* Rename symbol; applies returned WorkspaceEdit to open editors / files. */
void rh_lsp_bridge_rename(RhLspBridge *self, RhEditor *editor,
                          const char *new_name);

#endif /* REICHIDE_UI_LSP_BRIDGE_H */
