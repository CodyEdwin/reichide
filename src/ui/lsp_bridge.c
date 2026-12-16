/*
 * reichide/ui/lsp_bridge.c — LSP client glue for the C GTK editor.
 *
 * Design notes:
 *  - Every async request carries an LspCallCtx tracked in self->inflight so
 *    responses after an editor closes or the bridge stops are ignored safely.
 *  - Semantic tokens are requested after didOpen, after debounced didChange,
 *    after diagnostics and when jdtls reports ServiceReady; server token type
 *    indexes are mapped through the legend captured from initialize.
 *  - Diagnostics and edits convert LSP UTF-16 positions via the editor's
 *    rh_editor_offset_from_lsp() helper (tested in core/textpos.c).
 */
#include "reichide/ui/lsp_bridge.h"

#include "reichide/core/snippet.h"
#include "reichide/core/textpos.h"
#include "reichide/core/util.h"
#include "reichide/core/workspace.h"
#include "reichide/ui/editor.h"

#include <string.h>

#define CHANGE_DEBOUNCE_MS 220
#define SEMANTIC_DEBOUNCE_MS 180

typedef enum {
    CALL_START,
    CALL_STOP,
    CALL_OPEN,
    CALL_CHANGE,
    CALL_SEMANTIC,
    CALL_HOVER,
    CALL_DEFINITION,
    CALL_REFERENCES,
    CALL_FORMAT,
    CALL_COMPLETE,
    CALL_RENAME,
    CALL_CODE_ACTIONS,
    CALL_EXECUTE_COMMAND,
    CALL_DOC_SYMBOLS,
    CALL_WORKSPACE_SYMBOLS,
    CALL_SIGNATURE_HELP
} LspCallKind;

typedef struct {
    RhLspBridge *bridge;
    RhEditor *editor; /* pointer identity only; never dereferenced unless found in docs */
    LspCallKind kind;
    guint aux_id;
} LspCallCtx;

typedef struct {
    RhEditor *editor;
    char *path;
    char *uri;
    int version;
    gboolean opened;
    guint change_source;
    gboolean change_dirty;
    gboolean change_inflight;
    gboolean change_pending;
    guint semantic_source;
    gboolean semantic_inflight;
} LspDoc;

typedef struct {
    RhLspBridge *bridge;
    RhEditor *editor;
    JsonObject *wrapper; /* owned lsp.request params */
    LspCallKind kind;
    guint aux_id;
} DeferredRequest;

struct _RhLspBridge {
    RhEngine *engine;
    RhLspCallbacks callbacks;
    gpointer user_data;

    char *workspace;
    char *root_uri;
    gboolean started;
    gboolean starting;
    gboolean ready;
    RhSettings *settings_snapshot;

    char **legend_types;
    guint legend_count;

    GPtrArray *docs;      /* LspDoc* */
    GHashTable *inflight; /* LspCallCtx* keyed by itself */
    GList *deferred;      /* DeferredRequest*, behind an in-flight didChange */
};

/* ---- JSON helpers ---------------------------------------------------- */

static JsonNode *node_from_object(JsonObject *obj) {
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, obj);
    json_object_unref(obj);
    return node;
}

static char *node_to_uri(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    GError *error = NULL;
    char *uri = g_filename_to_uri(path, NULL, &error);
    if (uri == NULL) {
        g_clear_error(&error);
        return NULL;
    }
    return uri;
}

static void status_emit(RhLspBridge *self, const char *message, gboolean ready) {
    if (self->callbacks.status != NULL) {
        self->callbacks.status(message, ready, self->user_data);
    }
}

static void log_emit(RhLspBridge *self, const char *message) {
    if (self->callbacks.log != NULL && message != NULL) {
        self->callbacks.log(message, self->user_data);
    }
}

/* ---- inflight request contexts --------------------------------------- */

static LspCallCtx *ctx_new(RhLspBridge *self, RhEditor *editor,
                           LspCallKind kind) {
    LspCallCtx *ctx = g_new0(LspCallCtx, 1);
    ctx->bridge = self;
    ctx->editor = editor;
    ctx->kind = kind;
    g_hash_table_add(self->inflight, ctx);
    return ctx;
}

static void ctx_free(LspCallCtx *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->bridge != NULL) {
        g_hash_table_remove(ctx->bridge->inflight, ctx);
    }
    g_free(ctx);
}

/* ---- docs ------------------------------------------------------------- */

static LspDoc *find_doc(RhLspBridge *self, RhEditor *editor) {
    for (guint i = 0; i < self->docs->len; i++) {
        LspDoc *doc = g_ptr_array_index(self->docs, i);
        if (doc->editor == editor) {
            return doc;
        }
    }
    return NULL;
}

static void doc_free(LspDoc *doc) {
    if (doc == NULL) {
        return;
    }
    if (doc->change_source != 0) {
        g_source_remove(doc->change_source);
    }
    if (doc->semantic_source != 0) {
        g_source_remove(doc->semantic_source);
    }
    g_free(doc->path);
    g_free(doc->uri);
    g_free(doc);
}

static LspDoc *doc_for_editor(RhLspBridge *self, RhEditor *editor,
                              gboolean create) {
    LspDoc *doc = find_doc(self, editor);
    if (doc != NULL || !create) {
        return doc;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    char *uri = node_to_uri(canonical);
    if (uri == NULL) {
        g_free(canonical);
        return NULL;
    }
    doc = g_new0(LspDoc, 1);
    doc->editor = editor;
    doc->path = canonical;
    doc->uri = uri;
    doc->version = 1;
    g_ptr_array_add(self->docs, doc);
    return doc;
}

static gboolean uri_matches(const LspDoc *doc, const char *uri) {
    if (doc == NULL || uri == NULL) {
        return FALSE;
    }
    if (g_strcmp0(doc->uri, uri) == 0) {
        return TRUE;
    }
    GError *error = NULL;
    char *path = g_filename_from_uri(uri, NULL, &error);
    if (path == NULL) {
        g_clear_error(&error);
        return FALSE;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    gboolean same = g_strcmp0(canonical, doc->path) == 0;
    g_free(path);
    g_free(canonical);
    return same;
}

/* Forward declarations for functions used before their definitions. */
void rh_lsp_bridge_call_response(RhEngine *engine, gboolean ok,
                                 JsonNode *result,
                                 const char *error_message,
                                 gpointer user_data);
void rh_lsp_bridge_request_semantics(RhLspBridge *bridge, RhEditor *editor);
static void lsp_reset_local(RhLspBridge *self);
static void apply_workspace_edit(RhLspBridge *self, JsonNode *edit_node);
static void apply_editor_edits(RhEditor *editor, JsonNode *edits_node);
static gboolean lsp_range_to_offsets(RhEditor *editor, JsonNode *range_node,
                                     int *start_char, int *end_char);
static void flush_doc_change(RhLspBridge *self, LspDoc *doc);
static gboolean send_did_change_now(RhLspBridge *self, LspDoc *doc);
static void flush_deferred_requests(RhLspBridge *self, LspDoc *doc);
static void clear_deferred_requests(RhLspBridge *self);

/* ---- engine request helper ------------------------------------------- */

static guint64 send_request(RhLspBridge *self, const char *method,
                            JsonObject *params /* consumed */,
                            LspCallKind kind, RhEditor *editor,
                            guint aux_id) {
    if (self->engine == NULL || !rh_engine_is_running(self->engine)) {
        json_object_unref(params);
        return 0;
    }
    LspCallCtx *ctx = ctx_new(self, editor, kind);
    ctx->aux_id = aux_id;
    JsonNode *node = node_from_object(params);
    GError *error = NULL;
    guint64 id = 0;
    id = rh_engine_call(self->engine, method, node,
                        rh_lsp_bridge_call_response, ctx, &error);
    json_node_free(node);
    if (id == 0) {
        log_emit(self, error != NULL ? error->message : "engine call failed");
        g_clear_error(&error);
        ctx_free(ctx);
        return 0;
    }
    return id;
}

/* Public (non-static) so the engine callback symbol exists for extern use. */
void rh_lsp_bridge_call_response(RhEngine *engine, gboolean ok, JsonNode *result,
                                 const char *error_message, gpointer user_data) {
    (void)engine;
    LspCallCtx *ctx = user_data;
    if (ctx == NULL || ctx->bridge == NULL) {
        g_free(ctx);
        return;
    }
    RhLspBridge *self = ctx->bridge;
    RhEditor *editor = ctx->editor;
    LspCallKind kind = ctx->kind;
    /* Remove context from tracking before callback can free anything. */
    g_hash_table_steal(self->inflight, ctx);
    /* A tab may have been closed while its request was in flight; never
     * dereference an editor that is no longer registered in @docs. Workspace
     * symbols and executeCommand results are URI-addressed and do not need
     * the originating editor to stay open. */
    gboolean needs_doc = kind != CALL_START && kind != CALL_STOP &&
                         kind != CALL_WORKSPACE_SYMBOLS &&
                         kind != CALL_EXECUTE_COMMAND;
    if (needs_doc && (editor == NULL || find_doc(self, editor) == NULL)) {
        g_free(ctx);
        return;
    }

    switch (kind) {
    case CALL_START: {
        self->starting = FALSE;
        if (!ok) {
            self->ready = FALSE;
            status_emit(self, error_message != NULL ? error_message
                                                    : "jdtls start failed", FALSE);
            break;
        }
        self->ready = TRUE;
        /* Capture semantic token legend from server capabilities. */
        for (guint i = 0; i < self->legend_count; i++) {
            g_free(self->legend_types[i]);
        }
        g_free(self->legend_types);
        self->legend_types = NULL;
        self->legend_count = 0;
        if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
            JsonObject *obj = json_node_get_object(result);
            if (json_object_has_member(obj, "semantic_tokens_legend")) {
                JsonNode *legend = json_object_get_member(obj, "semantic_tokens_legend");
                if (JSON_NODE_HOLDS_OBJECT(legend)) {
                    JsonObject *lobj = json_node_get_object(legend);
                    if (json_object_has_member(lobj, "tokenTypes")) {
                        JsonNode *types = json_object_get_member(lobj, "tokenTypes");
                        if (JSON_NODE_HOLDS_ARRAY(types)) {
                            JsonArray *arr = json_node_get_array(types);
                            guint n = json_array_get_length(arr);
                            self->legend_types = g_new0(char *, n + 1);
                            for (guint i = 0; i < n; i++) {
                                const char *name = json_array_get_string_element(arr, i);
                                self->legend_types[i] = g_strdup(name != NULL ? name : "");
                                self->legend_count = i + 1;
                            }
                        }
                    }
                }
            }
        }
        /* Open documents registered while jdtls was starting/importing. */
        for (guint i = 0; i < self->docs->len; i++) {
            LspDoc *doc = g_ptr_array_index(self->docs, i);
            if (doc->opened) {
                continue;
            }
            char *text = rh_editor_get_text(doc->editor, NULL);
            JsonObject *params = json_object_new();
            json_object_set_string_member(params, "uri", doc->uri);
            json_object_set_string_member(params, "text", text);
            json_object_set_string_member(params, "languageId", "java");
            json_object_set_int_member(params, "version", doc->version);
            g_free(text);
            send_request(self, "lsp.didOpen", params, CALL_OPEN, doc->editor, 0);
            doc->opened = TRUE;
            doc->change_dirty = FALSE;
        }
        status_emit(self, "Java language server ready", TRUE);
        break;
    }
    case CALL_OPEN: {
        LspDoc *doc = find_doc(self, editor);
        if (ok && doc != NULL && self->ready) {
            /* Request highlight tokens once the document is known. */
            if (doc->semantic_source != 0) {
                g_source_remove(doc->semantic_source);
            }
            rh_lsp_bridge_request_semantics(self, editor);
        }
        break;
    }
    case CALL_CHANGE: {
        LspDoc *doc = find_doc(self, editor);
        if (doc != NULL) {
            doc->change_inflight = FALSE;
            if ((doc->change_pending || doc->change_dirty) &&
                self->ready && doc->opened) {
                if (doc->change_source != 0) {
                    g_source_remove(doc->change_source);
                    doc->change_source = 0;
                }
                doc->change_pending = FALSE;
                if (!send_did_change_now(self, doc)) {
                    flush_deferred_requests(self, doc);
                }
            } else {
                doc->change_pending = FALSE;
                flush_deferred_requests(self, doc);
            }
            if (ok) {
                rh_lsp_bridge_request_semantics(self, editor);
            }
        }
        break;
    }
    case CALL_SEMANTIC: {
        LspDoc *doc = find_doc(self, editor);
        if (doc != NULL) {
            doc->semantic_inflight = FALSE;
        }
        if (doc == NULL) {
            break;
        }
        if (!ok) {
            break; /* server may still be importing; next trigger retries */
        }
        if (result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
            break;
        }
        JsonObject *obj = json_node_get_object(result);
        if (!json_object_has_member(obj, "data")) {
            break;
        }
        JsonNode *data_node = json_object_get_member(obj, "data");
        if (!JSON_NODE_HOLDS_ARRAY(data_node)) {
            break;
        }
        JsonArray *data = json_node_get_array(data_node);
        guint len = json_array_get_length(data);
        GArray *spans = g_array_new(FALSE, FALSE, sizeof(RhSemanticSpan));
        int line = 0;
        int character = 0;
        for (guint i = 0; i + 4 < len; i += 5) {
            int delta_line = (int)json_array_get_int_element(data, i);
            int delta_start = (int)json_array_get_int_element(data, i + 1);
            int length = (int)json_array_get_int_element(data, i + 2);
            int token_type = (int)json_array_get_int_element(data, i + 3);
            if (delta_line > 0) {
                line += delta_line;
                character = delta_start;
            } else {
                character += delta_start;
            }
            if (length <= 0 || self->legend_types == NULL ||
                token_type < 0 || (guint)token_type >= self->legend_count) {
                continue;
            }
            int start = rh_editor_offset_from_lsp(doc->editor, line, character);
            int end = rh_editor_offset_from_lsp(doc->editor, line,
                                                character + length);
            if (start < 0 || end < 0 || end <= start) {
                continue;
            }
            RhSemanticSpan span = {
                .start_char = start,
                .end_char = end,
                .type = self->legend_types[token_type],
            };
            g_array_append_val(spans, span);
        }
        rh_editor_set_semantic_spans(
            doc->editor, (const RhSemanticSpan *)spans->data, spans->len);
        g_array_free(spans, TRUE);
        break;
    }
    case CALL_HOVER: {
        if (!ok || result == NULL) {
            break;
        }
        GString *text = g_string_new(NULL);
        if (JSON_NODE_HOLDS_OBJECT(result)) {
            JsonObject *obj = json_node_get_object(result);
            if (json_object_has_member(obj, "contents")) {
                JsonNode *contents = json_object_get_member(obj, "contents");
                if (JSON_NODE_HOLDS_VALUE(contents) &&
                    json_node_get_value_type(contents) == G_TYPE_STRING) {
                    g_string_append(text, json_node_get_string(contents));
                } else if (JSON_NODE_HOLDS_OBJECT(contents)) {
                    JsonObject *cobj = json_node_get_object(contents);
                    const char *val = json_object_get_string_member_with_default(
                        cobj, "value", "");
                    g_string_append(text, val);
                } else if (JSON_NODE_HOLDS_ARRAY(contents)) {
                    JsonArray *arr = json_node_get_array(contents);
                    guint n = json_array_get_length(arr);
                    for (guint i = 0; i < n; i++) {
                        JsonNode *item = json_array_get_element(arr, i);
                        if (JSON_NODE_HOLDS_VALUE(item) &&
                            json_node_get_value_type(item) == G_TYPE_STRING) {
                            g_string_append(text, json_node_get_string(item));
                        } else if (JSON_NODE_HOLDS_OBJECT(item)) {
                            JsonObject *iobj = json_node_get_object(item);
                            const char *val = json_object_get_string_member_with_default(
                                iobj, "value", "");
                            g_string_append(text, val);
                        }
                        if (i + 1 < n) {
                            g_string_append(text, "\n\n");
                        }
                    }
                }
            }
        }
        if (editor != NULL && text->len > 0 && self->callbacks.hover != NULL) {
            self->callbacks.hover(editor, text->str, (int)ctx->aux_id,
                                  self->user_data);
        }
        g_string_free(text, TRUE);
        break;
    }
    case CALL_DEFINITION:
    case CALL_REFERENCES: {
        if (ok && self->callbacks.locations != NULL && editor != NULL) {
            self->callbacks.locations(editor, ok ? result : NULL, self->user_data);
        }
        break;
    }
    case CALL_FORMAT: {
        if (ok && result != NULL && JSON_NODE_HOLDS_ARRAY(result) &&
            editor != NULL) {
            apply_editor_edits(editor, result);
        }
        break;
    }
    case CALL_COMPLETE: {
        if (editor != NULL && self->callbacks.completion != NULL) {
            self->callbacks.completion(editor, ok ? result : NULL,
                                       (int)ctx->aux_id, self->user_data);
        }
        break;
    }
    case CALL_RENAME: {
        if (ok && result != NULL) {
            apply_workspace_edit(self, result);
        }
        break;
    }
    case CALL_CODE_ACTIONS: {
        if (editor != NULL && self->callbacks.code_actions != NULL) {
            self->callbacks.code_actions(editor, ok ? result : NULL,
                                         self->user_data);
        }
        break;
    }
    case CALL_EXECUTE_COMMAND: {
        if (!ok) {
            GString *line = g_string_new("[jdtls] command failed: ");
            g_string_append(line, error_message != NULL ? error_message
                                                        : "unknown error");
            log_emit(self, line->str);
            g_string_free(line, TRUE);
        } else if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
            apply_workspace_edit(self, result);
        }
        break;
    }
    case CALL_DOC_SYMBOLS:
    case CALL_WORKSPACE_SYMBOLS: {
        if (self->callbacks.symbols != NULL) {
            self->callbacks.symbols(editor, ok ? result : NULL,
                                    kind == CALL_WORKSPACE_SYMBOLS,
                                    self->user_data);
        }
        break;
    }
    case CALL_SIGNATURE_HELP: {
        if (editor == NULL) {
            break;
        }
        if (!ok || result == NULL || !JSON_NODE_HOLDS_OBJECT(result) ||
            (self->callbacks.signature == NULL &&
             self->callbacks.hover == NULL)) {
            if (self->callbacks.signature != NULL) {
                self->callbacks.signature(editor, NULL, (int)ctx->aux_id,
                                          self->user_data);
            }
            break;
        }
        JsonObject *obj = json_node_get_object(result);
        if (!json_object_has_member(obj, "signatures")) {
            if (self->callbacks.signature != NULL) {
                self->callbacks.signature(editor, NULL, (int)ctx->aux_id,
                                          self->user_data);
            }
            break;
        }
        JsonNode *sigs_node = json_object_get_member(obj, "signatures");
        if (!JSON_NODE_HOLDS_ARRAY(sigs_node)) {
            if (self->callbacks.signature != NULL) {
                self->callbacks.signature(editor, NULL, (int)ctx->aux_id,
                                          self->user_data);
            }
            break;
        }
        JsonArray *sigs = json_node_get_array(sigs_node);
        int active_sig = (int)json_object_get_int_member_with_default(
            obj, "activeSignature", 0);
        int active_param = (int)json_object_get_int_member_with_default(
            obj, "activeParameter", -1);
        GString *text = g_string_new(NULL);
        guint n = json_array_get_length(sigs);
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(sigs, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *sig = json_node_get_object(node);
            const char *label = json_object_get_string_member_with_default(
                sig, "label", "");
            if (label[0] == '\0') {
                continue;
            }
            if (text->len > 0) {
                g_string_append_c(text, '\n');
            }
            g_string_append_printf(text, "%s%s",
                                   (int)i == active_sig ? "▸ " : "  ", label);
            if ((int)i == active_sig && active_param >= 0 &&
                json_object_has_member(sig, "parameters")) {
                JsonNode *params_node = json_object_get_member(sig, "parameters");
                if (JSON_NODE_HOLDS_ARRAY(params_node)) {
                    JsonArray *params = json_node_get_array(params_node);
                    if ((guint)active_param < json_array_get_length(params)) {
                        JsonNode *pnode = json_array_get_element(
                            params, (guint)active_param);
                        if (pnode != NULL && JSON_NODE_HOLDS_OBJECT(pnode)) {
                            const char *plabel =
                                json_object_get_string_member_with_default(
                                    json_node_get_object(pnode), "label", "");
                            if (plabel[0] != '\0') {
                                g_string_append_printf(text, "\n    parameter: %s",
                                                       plabel);
                            }
                        }
                    }
                }
            }
        }
        if (self->callbacks.signature != NULL) {
            self->callbacks.signature(editor,
                                      text->len > 0 ? text->str : NULL,
                                      (int)ctx->aux_id, self->user_data);
        } else if (text->len > 0) {
            self->callbacks.hover(editor, text->str, (int)ctx->aux_id,
                                  self->user_data);
        }
        g_string_free(text, TRUE);
        break;
    }
    case CALL_STOP:
    default:
        break;
    }
    g_hash_table_remove(self->inflight, ctx);
    g_free(ctx);
}


/* ---- workspace edits / text edit application ------------------------- */

typedef struct {
    int start;
    int end;
    char *text;
} EditorEditSpan;

typedef struct {
    gsize start;
    gsize end;
    char *text;
} FileEditSpan;

static int compare_editor_spans_desc(gconstpointer a, gconstpointer b) {
    const EditorEditSpan *left = a;
    const EditorEditSpan *right = b;
    if (left->start != right->start) {
        return right->start - left->start;
    }
    return right->end - left->end;
}

static int compare_file_spans_desc(gconstpointer a, gconstpointer b) {
    const FileEditSpan *left = a;
    const FileEditSpan *right = b;
    if (left->start != right->start) {
        return left->start < right->start ? 1 : -1;
    }
    return left->end < right->end ? 1 : -1;
}

static gboolean lsp_range_to_offsets(RhEditor *editor, JsonNode *range_node,
                                     int *start_char, int *end_char) {
    if (editor == NULL || range_node == NULL ||
        !JSON_NODE_HOLDS_OBJECT(range_node)) {
        return FALSE;
    }
    JsonObject *range = json_node_get_object(range_node);
    if (!json_object_has_member(range, "start") ||
        !json_object_has_member(range, "end")) {
        return FALSE;
    }
    JsonNode *start_node = json_object_get_member(range, "start");
    JsonNode *end_node = json_object_get_member(range, "end");
    if (start_node == NULL || end_node == NULL ||
        !JSON_NODE_HOLDS_OBJECT(start_node) ||
        !JSON_NODE_HOLDS_OBJECT(end_node)) {
        return FALSE;
    }
    JsonObject *start_obj = json_node_get_object(start_node);
    JsonObject *end_obj = json_node_get_object(end_node);
    int start = rh_editor_offset_from_lsp(editor,
        (int)json_object_get_int_member_with_default(start_obj, "line", 0),
        (int)json_object_get_int_member_with_default(start_obj, "character", 0));
    int end = rh_editor_offset_from_lsp(editor,
        (int)json_object_get_int_member_with_default(end_obj, "line", 0),
        (int)json_object_get_int_member_with_default(end_obj, "character", 0));
    if (start < 0 || end < 0) {
        return FALSE;
    }
    if (start_char != NULL) {
        *start_char = start;
    }
    if (end_char != NULL) {
        *end_char = end;
    }
    return TRUE;
}

static void append_editor_edit_array(GArray *spans, RhEditor *editor,
                                     JsonNode *array_node) {
    if (spans == NULL || editor == NULL || array_node == NULL ||
        !JSON_NODE_HOLDS_ARRAY(array_node)) {
        return;
    }
    JsonArray *edits = json_node_get_array(array_node);
    guint n = json_array_get_length(edits);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(edits, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *edit = json_node_get_object(node);
        if (!json_object_has_member(edit, "range") ||
            !json_object_has_member(edit, "newText")) {
            continue;
        }
        EditorEditSpan span = {0};
        if (!lsp_range_to_offsets(editor, json_object_get_member(edit, "range"),
                                  &span.start, &span.end)) {
            continue;
        }
        span.text = g_strdup(json_object_get_string_member_with_default(
            edit, "newText", ""));
        g_array_append_val(spans, span);
    }
}

static void apply_editor_edits(RhEditor *editor, JsonNode *edits_node) {
    if (editor == NULL || edits_node == NULL) {
        return;
    }
    GArray *spans = g_array_new(FALSE, FALSE, sizeof(EditorEditSpan));
    append_editor_edit_array(spans, editor, edits_node);
    if (spans->len == 0) {
        g_array_free(spans, TRUE);
        return;
    }
    g_array_sort(spans, compare_editor_spans_desc);
    for (guint i = 0; i < spans->len; i++) {
        EditorEditSpan *span = &g_array_index(spans, EditorEditSpan, i);
        rh_editor_replace_range(editor, span->start, span->end, span->text);
        g_free(span->text);
    }
    g_array_free(spans, TRUE);
}

/* Convert an LSP (line, UTF-16 character) position to a UTF-8 byte offset in
 * @text; used when applying workspace edits to files that are not open. */
static gsize lsp_byte_offset(const char *text, gsize len, int line,
                             int character) {
    if (text == NULL) {
        return 0;
    }
    gsize pos = 0;
    int current_line = 0;
    while (current_line < line) {
        if (pos >= len) {
            return len;
        }
        const char *nl = memchr(text + pos, '\n', len - pos);
        if (nl == NULL) {
            return len;
        }
        pos = (gsize)(nl - text) + 1;
        current_line++;
    }
    gsize line_end = pos;
    while (line_end < len && text[line_end] != '\n' && text[line_end] != '\r') {
        line_end++;
    }
    gsize units = character > 0 ? (gsize)character : 0;
    return pos + rh_utf8_bytes_for_utf16_prefix(text + pos, line_end - pos, units);
}

static gboolean apply_file_edits(RhLspBridge *self, const char *path,
                                 JsonNode *edits_node) {
    char *content = NULL;
    gsize len = 0;
    GError *error = NULL;
    if (!rh_read_file(path, &content, &len, &error)) {
        GString *line = g_string_new("[jdtls] Cannot read ");
        g_string_append(line, path);
        g_string_append_printf(line, ": %s",
            error != NULL ? error->message : "unknown error");
        log_emit(self, line->str);
        g_string_free(line, TRUE);
        g_clear_error(&error);
        return FALSE;
    }
    GArray *spans = g_array_new(FALSE, FALSE, sizeof(FileEditSpan));
    if (edits_node != NULL && JSON_NODE_HOLDS_ARRAY(edits_node)) {
        JsonArray *edits = json_node_get_array(edits_node);
        guint n = json_array_get_length(edits);
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(edits, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *edit = json_node_get_object(node);
            if (!json_object_has_member(edit, "range") ||
                !json_object_has_member(edit, "newText")) {
                continue;
            }
            JsonNode *range_node = json_object_get_member(edit, "range");
            if (range_node == NULL || !JSON_NODE_HOLDS_OBJECT(range_node)) {
                continue;
            }
            JsonObject *range = json_node_get_object(range_node);
            if (!json_object_has_member(range, "start") ||
                !json_object_has_member(range, "end")) {
                continue;
            }
            JsonNode *start_node = json_object_get_member(range, "start");
            JsonNode *end_node = json_object_get_member(range, "end");
            if (start_node == NULL || end_node == NULL ||
                !JSON_NODE_HOLDS_OBJECT(start_node) ||
                !JSON_NODE_HOLDS_OBJECT(end_node)) {
                continue;
            }
            JsonObject *start_obj = json_node_get_object(start_node);
            JsonObject *end_obj = json_node_get_object(end_node);
            gsize start = lsp_byte_offset(content, len,
                (int)json_object_get_int_member_with_default(start_obj, "line", 0),
                (int)json_object_get_int_member_with_default(start_obj, "character", 0));
            gsize end = lsp_byte_offset(content, len,
                (int)json_object_get_int_member_with_default(end_obj, "line", 0),
                (int)json_object_get_int_member_with_default(end_obj, "character", 0));
            if (start > len || end > len || end < start) {
                continue;
            }
            FileEditSpan span = {
                .start = start,
                .end = end,
                .text = g_strdup(json_object_get_string_member_with_default(
                    edit, "newText", "")),
            };
            g_array_append_val(spans, span);
        }
    }
    g_array_sort(spans, compare_file_spans_desc);
    GString *updated = g_string_new_len(content, (gssize)len);
    for (guint i = 0; i < spans->len; i++) {
        FileEditSpan *span = &g_array_index(spans, FileEditSpan, i);
        g_string_erase(updated, (gssize)span->start,
                       (gssize)(span->end - span->start));
        g_string_insert(updated, (gssize)span->start, span->text);
        g_free(span->text);
    }
    g_array_free(spans, TRUE);
    g_free(content);
    gboolean ok = g_file_set_contents(path, updated->str,
                                      (gssize)updated->len, &error);
    if (!ok) {
        GString *line = g_string_new("[jdtls] Cannot write ");
        g_string_append(line, path);
        g_string_append_printf(line, ": %s",
            error != NULL ? error->message : "unknown error");
        log_emit(self, line->str);
        g_string_free(line, TRUE);
        g_clear_error(&error);
    }
    g_string_free(updated, TRUE);
    return ok;
}

static void apply_uri_edits(RhLspBridge *self, const char *uri,
                            JsonNode *edits_node) {
    if (uri == NULL || uri[0] == '\0' || edits_node == NULL) {
        return;
    }
    for (guint i = 0; i < self->docs->len; i++) {
        LspDoc *doc = g_ptr_array_index(self->docs, i);
        if (uri_matches(doc, uri)) {
            apply_editor_edits(doc->editor, edits_node);
            return;
        }
    }
    GError *error = NULL;
    char *path = g_filename_from_uri(uri, NULL, &error);
    if (path == NULL) {
        g_clear_error(&error);
        return;
    }
    apply_file_edits(self, path, edits_node);
    g_free(path);
}

static void apply_workspace_edit(RhLspBridge *self, JsonNode *edit_node) {
    if (self == NULL || edit_node == NULL ||
        !JSON_NODE_HOLDS_OBJECT(edit_node)) {
        return;
    }
    JsonObject *edit = json_node_get_object(edit_node);
    if (json_object_has_member(edit, "changes")) {
        JsonNode *changes_node = json_object_get_member(edit, "changes");
        if (changes_node != NULL && JSON_NODE_HOLDS_OBJECT(changes_node)) {
            JsonObject *changes = json_node_get_object(changes_node);
            GList *members = json_object_get_members(changes);
            for (GList *l = members; l != NULL; l = l->next) {
                const char *uri = l->data;
                JsonNode *edits = json_object_get_member(changes, uri);
                if (edits != NULL && JSON_NODE_HOLDS_ARRAY(edits)) {
                    apply_uri_edits(self, uri, edits);
                }
            }
            g_list_free(members);
        }
    }
    if (json_object_has_member(edit, "documentChanges")) {
        JsonNode *changes_node = json_object_get_member(edit, "documentChanges");
        if (changes_node != NULL && JSON_NODE_HOLDS_ARRAY(changes_node)) {
            JsonArray *changes = json_node_get_array(changes_node);
            guint n = json_array_get_length(changes);
            for (guint i = 0; i < n; i++) {
                JsonNode *node = json_array_get_element(changes, i);
                if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                    continue;
                }
                JsonObject *change = json_node_get_object(node);
                if (!json_object_has_member(change, "textDocument") ||
                    !json_object_has_member(change, "edits")) {
                    continue;
                }
                JsonNode *td_node = json_object_get_member(change, "textDocument");
                JsonNode *edits_node = json_object_get_member(change, "edits");
                if (td_node == NULL || !JSON_NODE_HOLDS_OBJECT(td_node) ||
                    edits_node == NULL || !JSON_NODE_HOLDS_ARRAY(edits_node)) {
                    continue;
                }
                JsonObject *td = json_node_get_object(td_node);
                const char *uri = json_object_get_string_member_with_default(
                    td, "uri", "");
                apply_uri_edits(self, uri, edits_node);
            }
        }
    }
}

/* ---- semantic token scheduling --------------------------------------- */

/* Actual semantic request implementation; scheduled from timer with doc. */
typedef struct {
    RhLspBridge *bridge;
    RhEditor *editor;
} SemanticTimer;

static gboolean semantic_fire(gpointer user_data) {
    SemanticTimer *st = user_data;
    RhLspBridge *self = st->bridge;
    LspDoc *doc = find_doc(self, st->editor);
    if (doc != NULL) {
        doc->semantic_source = 0;
        if (self->ready && doc->opened && !doc->semantic_inflight) {
            doc->semantic_inflight = TRUE;
            JsonObject *lsp_params = json_object_new();
            JsonObject *td = json_object_new();
            json_object_set_string_member(td, "uri", doc->uri);
            json_object_set_object_member(lsp_params, "textDocument", td);
            JsonObject *wrapper = json_object_new();
            json_object_set_string_member(wrapper, "method",
                                          "textDocument/semanticTokens/full");
            json_object_set_object_member(wrapper, "params", lsp_params);
            if (send_request(self, "lsp.request", wrapper, CALL_SEMANTIC,
                             st->editor, 0) == 0) {
                doc->semantic_inflight = FALSE;
            }
        }
    }
    g_free(st);
    return G_SOURCE_REMOVE;
}

void rh_lsp_bridge_request_semantics(RhLspBridge *self, RhEditor *editor) {
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL || !self->ready || !doc->opened) {
        return;
    }
    if (doc->semantic_source != 0) {
        g_source_remove(doc->semantic_source);
    }
    SemanticTimer *st = g_new0(SemanticTimer, 1);
    st->bridge = self;
    st->editor = editor;
    doc->semantic_source = g_timeout_add(SEMANTIC_DEBOUNCE_MS, semantic_fire, st);
}

/* ---- change debounce and ordered document requests ------------------- */

typedef struct {
    RhLspBridge *bridge;
    RhEditor *editor;
} ChangeTimer;

static void deferred_request_free(gpointer data) {
    DeferredRequest *req = data;
    if (req == NULL) {
        return;
    }
    if (req->wrapper != NULL) {
        json_object_unref(req->wrapper);
    }
    g_free(req);
}

static void clear_deferred_requests(RhLspBridge *self) {
    if (self->deferred != NULL) {
        g_list_free_full(self->deferred, deferred_request_free);
        self->deferred = NULL;
    }
}

static void flush_deferred_requests(RhLspBridge *self, LspDoc *doc) {
    if (self == NULL || doc == NULL || self->deferred == NULL) {
        return;
    }
    GList *remaining = NULL;
    GList *ready = NULL;
    for (GList *l = self->deferred; l != NULL; l = l->next) {
        DeferredRequest *req = l->data;
        if (req->editor == doc->editor) {
            ready = g_list_append(ready, req);
        } else {
            remaining = g_list_append(remaining, req);
        }
    }
    g_list_free(self->deferred);
    self->deferred = remaining;
    for (GList *l = ready; l != NULL; l = l->next) {
        DeferredRequest *req = l->data;
        send_request(self, "lsp.request", req->wrapper, req->kind,
                     req->editor, req->aux_id);
        req->wrapper = NULL;
        deferred_request_free(req);
    }
    g_list_free(ready);
}

static gboolean send_did_change_now(RhLspBridge *self, LspDoc *doc) {
    if (self == NULL || doc == NULL || !self->ready || !doc->opened) {
        return FALSE;
    }
    doc->version++;
    char *text = rh_editor_get_text(doc->editor, NULL);
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "uri", doc->uri);
    json_object_set_int_member(params, "version", doc->version);
    json_object_set_string_member(params, "text", text);
    g_free(text);
    doc->change_dirty = FALSE;
    doc->change_inflight = TRUE;
    if (send_request(self, "lsp.didChange", params, CALL_CHANGE,
                     doc->editor, 0) == 0) {
        doc->change_inflight = FALSE;
        doc->change_dirty = TRUE;
        return FALSE;
    }
    return TRUE;
}

/* Cancel any pending debounce and send the current buffer text immediately.
 * Any further document request waits behind the didChange response so jdtls
 * never computes completion/hover against a stale document snapshot. */
static void flush_doc_change(RhLspBridge *self, LspDoc *doc) {
    if (self == NULL || doc == NULL || !self->ready || !doc->opened) {
        return;
    }
    if (!doc->change_dirty && doc->change_source == 0 &&
        !doc->change_pending) {
        return;
    }
    if (doc->change_source != 0) {
        g_source_remove(doc->change_source);
        doc->change_source = 0;
    }
    if (doc->change_inflight) {
        doc->change_pending = TRUE;
        return;
    }
    send_did_change_now(self, doc);
}

static gboolean change_fire(gpointer user_data) {
    ChangeTimer *ct = user_data;
    RhLspBridge *self = ct->bridge;
    LspDoc *doc = find_doc(self, ct->editor);
    if (doc != NULL) {
        doc->change_source = 0;
        if (self->ready && doc->opened && doc->change_dirty) {
            if (doc->change_inflight) {
                doc->change_pending = TRUE;
            } else {
                send_did_change_now(self, doc);
            }
        }
    }
    g_free(ct);
    return G_SOURCE_REMOVE;
}

static guint64 send_doc_request(RhLspBridge *self, LspDoc *doc,
                                JsonObject *wrapper, LspCallKind kind,
                                RhEditor *editor, guint aux_id) {
    if (doc == NULL || wrapper == NULL) {
        if (wrapper != NULL) {
            json_object_unref(wrapper);
        }
        return 0;
    }
    flush_doc_change(self, doc);
    if (doc->change_inflight) {
        DeferredRequest *req = g_new0(DeferredRequest, 1);
        req->bridge = self;
        req->editor = editor;
        req->wrapper = wrapper;
        req->kind = kind;
        req->aux_id = aux_id;
        self->deferred = g_list_append(self->deferred, req);
        return 1;
    }
    return send_request(self, "lsp.request", wrapper, kind, editor, aux_id);
}

/* ---- public lifecycle ------------------------------------------------- */

RhLspBridge *rh_lsp_bridge_new(RhEngine *engine,
                               const RhLspCallbacks *callbacks,
                               gpointer user_data) {
    RhLspBridge *self = g_new0(RhLspBridge, 1);
    self->engine = engine;
    if (callbacks != NULL) {
        self->callbacks = *callbacks;
    }
    self->user_data = user_data;
    self->docs = g_ptr_array_new();
    self->inflight = g_hash_table_new(g_direct_hash, g_direct_equal);
    return self;
}

void rh_lsp_bridge_free(RhLspBridge *self) {
    if (self == NULL) {
        return;
    }
    /* Teardown is paired with engine shutdown: no need to issue an async
     * lsp.stop RPC whose callback would reference this freed bridge. The
     * engine's shutdown hook closes jdtls gracefully. */
    lsp_reset_local(self);
    clear_deferred_requests(self);
    for (guint i = 0; i < self->docs->len; i++) {
        doc_free(g_ptr_array_index(self->docs, i));
    }
    g_ptr_array_unref(self->docs);
    GHashTableIter iter;
    gpointer key = NULL;
    g_hash_table_iter_init(&iter, self->inflight);
    while (g_hash_table_iter_next(&iter, &key, NULL)) {
        g_free(key);
    }
    g_hash_table_destroy(self->inflight);
    for (guint i = 0; i < self->legend_count; i++) {
        g_free(self->legend_types[i]);
    }
    g_free(self->legend_types);
    if (self->settings_snapshot != NULL) {
        rh_settings_free(self->settings_snapshot);
    }
    g_free(self->workspace);
    g_free(self->root_uri);
    g_free(self);
}

static void lsp_start_internal(RhLspBridge *self, const char *workspace,
                               const RhSettings *settings, gboolean restart) {
    if (self == NULL || workspace == NULL) {
        return;
    }
    if (!restart && self->started &&
        g_strcmp0(self->workspace, workspace) == 0 &&
        (self->starting || self->ready)) {
        return;
    }
    /* Do not send lsp.stop here: lsp.start stops an old server under its own
     * lock, and concurrent RPC workers could otherwise reorder stop/start. */
    lsp_reset_local(self);
    g_free(self->workspace);
    self->workspace = g_strdup(workspace);
    g_free(self->root_uri);
    self->root_uri = node_to_uri(workspace);
    if (self->settings_snapshot != NULL) {
        rh_settings_free(self->settings_snapshot);
    }
    self->settings_snapshot = settings != NULL ? rh_settings_clone(settings)
                                               : rh_settings_new();
    self->started = TRUE;
    self->starting = TRUE;
    self->ready = FALSE;
    status_emit(self, "Java language server starting…", FALSE);

    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "workspace", workspace);
    if (restart) {
        json_object_set_boolean_member(params, "restart", TRUE);
    }
    const char *jdtls_path = rh_settings_get_jdtls_path(self->settings_snapshot);
    if (jdtls_path != NULL && jdtls_path[0] != '\0') {
        json_object_set_string_member(params, "jdtls_path", jdtls_path);
    }
    send_request(self, "lsp.start", params, CALL_START, NULL, 0);
}

void rh_lsp_bridge_start(RhLspBridge *self, const char *workspace,
                         const RhSettings *settings) {
    lsp_start_internal(self, workspace, settings, FALSE);
}

void rh_lsp_bridge_restart(RhLspBridge *self, const char *workspace,
                           const RhSettings *settings) {
    lsp_start_internal(self, workspace, settings, TRUE);
}

static void lsp_reset_local(RhLspBridge *self) {
    clear_deferred_requests(self);
    for (guint i = 0; i < self->docs->len; i++) {
        LspDoc *doc = g_ptr_array_index(self->docs, i);
        if (doc->change_source != 0) {
            g_source_remove(doc->change_source);
            doc->change_source = 0;
        }
        if (doc->semantic_source != 0) {
            g_source_remove(doc->semantic_source);
            doc->semantic_source = 0;
        }
        doc->opened = FALSE;
        doc->change_dirty = FALSE;
        doc->change_inflight = FALSE;
        doc->change_pending = FALSE;
        doc->semantic_inflight = FALSE;
    }
    self->started = FALSE;
    self->starting = FALSE;
    self->ready = FALSE;
}

void rh_lsp_bridge_stop(RhLspBridge *self) {
    if (self == NULL) {
        return;
    }
    if (self->started && self->engine != NULL &&
        rh_engine_is_running(self->engine)) {
        JsonObject *params = json_object_new();
        send_request(self, "lsp.stop", params, CALL_STOP, NULL, 0);
    }
    lsp_reset_local(self);
}

gboolean rh_lsp_bridge_is_ready(const RhLspBridge *self) {
    return self != NULL && self->ready;
}

void rh_lsp_bridge_open_document(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || !g_str_has_suffix(path, ".java")) {
        return;
    }
    LspDoc *doc = doc_for_editor(self, editor, TRUE);
    if (doc == NULL) {
        return;
    }
    doc->version = 1;
    if (self->ready && !doc->opened) {
        char *text = rh_editor_get_text(editor, NULL);
        JsonObject *params = json_object_new();
        json_object_set_string_member(params, "uri", doc->uri);
        json_object_set_string_member(params, "text", text);
        json_object_set_string_member(params, "languageId", "java");
        json_object_set_int_member(params, "version", doc->version);
        g_free(text);
        send_request(self, "lsp.didOpen", params, CALL_OPEN, editor, 0);
        doc->opened = TRUE;
        doc->change_dirty = FALSE;
    }
}

void rh_lsp_bridge_document_changed(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        rh_lsp_bridge_open_document(self, editor);
        doc = find_doc(self, editor);
    }
    if (doc == NULL || !self->ready || !doc->opened) {
        return;
    }
    if (doc->change_source != 0) {
        g_source_remove(doc->change_source);
    }
    doc->change_dirty = TRUE;
    ChangeTimer *ct = g_new0(ChangeTimer, 1);
    ct->bridge = self;
    ct->editor = editor;
    doc->change_source = g_timeout_add(CHANGE_DEBOUNCE_MS, change_fire, ct);
}

void rh_lsp_bridge_document_saved(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL || !self->ready || !doc->opened) {
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "uri", doc->uri);
    json_object_set_string_member(params, "text", text);
    g_free(text);
    /* No response action needed; still routed through request framing. */
    GError *error = NULL;
    JsonNode *node = node_from_object(params);
    if (rh_engine_call(self->engine, "lsp.didSave", node, NULL, NULL, &error) == 0) {
        log_emit(self, error != NULL ? error->message : "lsp.didSave failed");
    }
    g_clear_error(&error);
    json_node_free(node);
}

void rh_lsp_bridge_close_document(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        return;
    }
    if (doc->opened && self->ready) {
        JsonObject *params = json_object_new();
        json_object_set_string_member(params, "uri", doc->uri);
        GError *error = NULL;
        JsonNode *node = node_from_object(params);
        rh_engine_call(self->engine, "lsp.didClose", node, NULL, NULL, &error);
        g_clear_error(&error);
        json_node_free(node);
    }
    g_ptr_array_remove(self->docs, doc);
    doc_free(doc);
}

/* ---- events ----------------------------------------------------------- */

static void apply_diagnostics(RhLspBridge *self, JsonObject *obj) {
    const char *uri = json_object_get_string_member_with_default(obj, "uri", "");
    LspDoc *doc = NULL;
    for (guint i = 0; i < self->docs->len; i++) {
        LspDoc *d = g_ptr_array_index(self->docs, i);
        if (uri_matches(d, uri)) {
            doc = d;
            break;
        }
    }
    JsonNode *diags_node = NULL;
    if (json_object_has_member(obj, "diagnostics")) {
        diags_node = json_object_get_member(obj, "diagnostics");
    }
    /* The problems panel tracks every URI, including unopened files. */
    if (self->callbacks.diagnostics != NULL) {
        self->callbacks.diagnostics(uri, diags_node, self->user_data);
    }
    if (doc == NULL) {
        return;
    }
    rh_editor_clear_lsp_diagnostics(doc->editor);
    JsonArray *diags = NULL;
    if (diags_node != NULL && JSON_NODE_HOLDS_ARRAY(diags_node)) {
        diags = json_node_get_array(diags_node);
    }
    guint count = diags != NULL ? json_array_get_length(diags) : 0;
    for (guint i = 0; i < count; i++) {
        JsonNode *dn = json_array_get_element(diags, i);
        if (!JSON_NODE_HOLDS_OBJECT(dn)) {
            continue;
        }
        JsonObject *dobj = json_node_get_object(dn);
        int severity = json_object_get_int_member_with_default(dobj, "severity", 1);
        const char *message = json_object_get_string_member_with_default(
            dobj, "message", "");
        if (!json_object_has_member(dobj, "range")) {
            continue;
        }
        JsonNode *range_node = json_object_get_member(dobj, "range");
        if (!JSON_NODE_HOLDS_OBJECT(range_node)) {
            continue;
        }
        JsonObject *range = json_node_get_object(range_node);
        JsonObject *s = json_object_get_object_member(range, "start");
        JsonObject *e = json_object_get_object_member(range, "end");
        if (s == NULL || e == NULL) {
            continue;
        }
        int sl = json_object_get_int_member_with_default(s, "line", 0);
        int sc = json_object_get_int_member_with_default(s, "character", 0);
        int el = json_object_get_int_member_with_default(e, "line", 0);
        int ec = json_object_get_int_member_with_default(e, "character", 0);
        int start = rh_editor_offset_from_lsp(doc->editor, sl, sc);
        int end = rh_editor_offset_from_lsp(doc->editor, el, ec);
        if (start >= 0 && end >= 0) {
            rh_editor_add_lsp_diagnostic(doc->editor, start, end, severity,
                                         message);
        }
        if (message[0] != '\0') {
            const char *severity_name = "hint";
            if (severity == 1) {
                severity_name = "error";
            } else if (severity == 2) {
                severity_name = "warning";
            } else if (severity == 3) {
                severity_name = "info";
            }
            GString *detail = g_string_new("[jdtls] ");
            g_string_append(detail, rh_editor_get_title(doc->editor));
            g_string_append_printf(detail, ":%d:%d: %s: %s", sl + 1, sc + 1,
                                   severity_name, message);
            log_emit(self, detail->str);
            g_string_free(detail, TRUE);
        }
    }
    if (count > 0) {
        GString *line = g_string_new("[jdtls] ");
        g_string_append(line, rh_editor_get_title(doc->editor));
        g_string_append_printf(line, ": %u problem%s", count,
                               count == 1 ? "" : "s");
        log_emit(self, line->str);
        g_string_free(line, TRUE);
    }
    /* Diagnostics usually arrive when the project finishes building; refresh
     * semantic tokens now that the Java model is available. */
    rh_lsp_bridge_request_semantics(self, doc->editor);
}

void rh_lsp_bridge_handle_event(RhLspBridge *self, const char *event,
                                JsonNode *data) {
    if (self == NULL || event == NULL) {
        return;
    }
    if (g_strcmp0(event, "lsp.diagnostics") == 0 && data != NULL &&
        JSON_NODE_HOLDS_OBJECT(data)) {
        apply_diagnostics(self, json_node_get_object(data));
    } else if (g_strcmp0(event, "lsp.status") == 0 && data != NULL &&
               JSON_NODE_HOLDS_OBJECT(data)) {
        JsonObject *obj = json_node_get_object(data);
        const char *type = json_object_get_string_member_with_default(obj, "type", "");
        const char *message = json_object_get_string_member_with_default(obj, "message", "");
        if (g_strcmp0(type, "ServiceReady") == 0 ||
            g_strcmp0(message, "Ready") == 0) {
            for (guint i = 0; i < self->docs->len; i++) {
                LspDoc *doc = g_ptr_array_index(self->docs, i);
                rh_lsp_bridge_request_semantics(self, doc->editor);
            }
        }
        if (message[0] != '\0') {
            status_emit(self, message, self->ready);
        }
    } else if (g_strcmp0(event, "lsp.log") == 0 && data != NULL &&
               JSON_NODE_HOLDS_OBJECT(data)) {
        JsonObject *obj = json_node_get_object(data);
        int level = json_object_get_int_member_with_default(obj, "level", 3);
        const char *message = json_object_get_string_member_with_default(obj, "message", "");
        if (level <= 2 && message[0] != '\0') {
            GString *line = g_string_new("[jdtls] ");
            g_string_append(line, message);
            log_emit(self, line->str);
            g_string_free(line, TRUE);
        }
    } else if (g_strcmp0(event, "lsp.exited") == 0) {
        if (self->started) {
            self->ready = FALSE;
            self->starting = FALSE;
            if (self->callbacks.diagnostics != NULL) {
                self->callbacks.diagnostics(NULL, NULL, self->user_data);
            }
            status_emit(self, "Java language server stopped", FALSE);
        }
    }
}

/* ---- language feature requests --------------------------------------- */

static gboolean request_with_position_at(RhLspBridge *self, RhEditor *editor,
                                         const char *lsp_method,
                                         LspCallKind kind,
                                         JsonObject *extra_params,
                                         int forced_offset) {
    if (self == NULL || editor == NULL || !self->ready) {
        if (extra_params != NULL) {
            json_object_unref(extra_params);
        }
        return FALSE;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        if (extra_params != NULL) {
            json_object_unref(extra_params);
        }
        return FALSE;
    }
    int offset = forced_offset >= 0 ? forced_offset
                                   : rh_editor_get_cursor_offset(editor);
    int line = 0;
    int character = 0;
    rh_editor_lsp_from_offset(editor, offset, &line, &character);
    JsonObject *lsp_params = extra_params != NULL ? extra_params
                                                  : json_object_new();
    JsonObject *td = json_object_new();
    json_object_set_string_member(td, "uri", doc->uri);
    json_object_set_object_member(lsp_params, "textDocument", td);
    JsonObject *pos = json_object_new();
    json_object_set_int_member(pos, "line", line);
    json_object_set_int_member(pos, "character", character);
    json_object_set_object_member(lsp_params, "position", pos);
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method", lsp_method);
    json_object_set_object_member(wrapper, "params", lsp_params);
    return send_doc_request(self, doc, wrapper, kind, editor,
                            (guint)MAX(0, offset)) != 0;
}

static gboolean request_with_position(RhLspBridge *self, RhEditor *editor,
                                      const char *lsp_method, LspCallKind kind,
                                      JsonObject *extra_params) {
    return request_with_position_at(self, editor, lsp_method, kind,
                                    extra_params, -1);
}

void rh_lsp_bridge_hover(RhLspBridge *self, RhEditor *editor) {
    request_with_position(self, editor, "textDocument/hover", CALL_HOVER, NULL);
}

void rh_lsp_bridge_hover_at(RhLspBridge *self, RhEditor *editor,
                            int char_offset) {
    request_with_position_at(self, editor, "textDocument/hover", CALL_HOVER,
                             NULL, char_offset);
}

void rh_lsp_bridge_definition(RhLspBridge *self, RhEditor *editor) {
    request_with_position(self, editor, "textDocument/definition",
                          CALL_DEFINITION, NULL);
}

void rh_lsp_bridge_references(RhLspBridge *self, RhEditor *editor) {
    JsonObject *ctx = json_object_new();
    json_object_set_boolean_member(ctx, "includeDeclaration", TRUE);
    JsonObject *extra = json_object_new();
    json_object_set_object_member(extra, "context", ctx);
    request_with_position(self, editor, "textDocument/references",
                          CALL_REFERENCES, extra);
}

void rh_lsp_bridge_format(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || !self->ready) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        return;
    }
    JsonObject *lsp_params = json_object_new();
    JsonObject *td = json_object_new();
    json_object_set_string_member(td, "uri", doc->uri);
    json_object_set_object_member(lsp_params, "textDocument", td);
    JsonObject *options = json_object_new();
    int tab_width = self->settings_snapshot != NULL
                        ? rh_settings_get_tab_width(self->settings_snapshot) : 4;
    gboolean spaces = self->settings_snapshot != NULL
                          ? rh_settings_get_insert_spaces(self->settings_snapshot)
                          : TRUE;
    json_object_set_int_member(options, "tabSize", tab_width);
    json_object_set_boolean_member(options, "insertSpaces", spaces);
    json_object_set_object_member(lsp_params, "options", options);
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method",
                                  "textDocument/formatting");
    json_object_set_object_member(wrapper, "params", lsp_params);
    send_doc_request(self, doc, wrapper, CALL_FORMAT, editor, 0);
}

void rh_lsp_bridge_complete_with_context(RhLspBridge *self, RhEditor *editor,
                                         int trigger_kind,
                                         const char *trigger_char) {
    JsonObject *ctx = json_object_new();
    json_object_set_int_member(ctx, "triggerKind", trigger_kind);
    if (trigger_char != NULL && trigger_char[0] != '\0') {
        json_object_set_string_member(ctx, "triggerCharacter", trigger_char);
    }
    JsonObject *extra = json_object_new();
    json_object_set_object_member(extra, "context", ctx);
    request_with_position(self, editor, "textDocument/completion",
                          CALL_COMPLETE, extra);
}

void rh_lsp_bridge_complete(RhLspBridge *self, RhEditor *editor) {
    rh_lsp_bridge_complete_with_context(self, editor, 1, NULL);
}

void rh_lsp_bridge_rename(RhLspBridge *self, RhEditor *editor,
                          const char *new_name) {
    if (new_name == NULL || new_name[0] == '\0') {
        return;
    }
    JsonObject *extra = json_object_new();
    json_object_set_string_member(extra, "newName", new_name);
    request_with_position(self, editor, "textDocument/rename",
                          CALL_RENAME, extra);
}

/* ---- extended language features -------------------------------------- */

static gboolean send_execute_command(RhLspBridge *self, RhEditor *editor,
                                     const char *command_name,
                                     JsonArray *arguments) {
    if (self == NULL || !self->ready || command_name == NULL ||
        command_name[0] == '\0') {
        if (arguments != NULL) {
            json_array_unref(arguments);
        }
        return FALSE;
    }
    JsonObject *lsp_params = json_object_new();
    json_object_set_string_member(lsp_params, "command", command_name);
    json_object_set_array_member(lsp_params, "arguments",
                                 arguments != NULL ? arguments
                                                   : json_array_new());
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method",
                                  "workspace/executeCommand");
    json_object_set_object_member(wrapper, "params", lsp_params);
    return send_request(self, "lsp.request", wrapper, CALL_EXECUTE_COMMAND,
                        editor, 0) != 0;
}

void rh_lsp_bridge_signature_help(RhLspBridge *self, RhEditor *editor) {
    request_with_position(self, editor, "textDocument/signatureHelp",
                          CALL_SIGNATURE_HELP, NULL);
}

void rh_lsp_bridge_code_actions(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || !self->ready) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        return;
    }
    int offset = rh_editor_get_cursor_offset(editor);
    int line = 0;
    int character = 0;
    rh_editor_lsp_from_offset(editor, offset, &line, &character);
    JsonObject *lsp_params = json_object_new();
    JsonObject *td = json_object_new();
    json_object_set_string_member(td, "uri", doc->uri);
    json_object_set_object_member(lsp_params, "textDocument", td);
    JsonObject *start = json_object_new();
    json_object_set_int_member(start, "line", line);
    json_object_set_int_member(start, "character", character);
    JsonObject *end = json_object_new();
    json_object_set_int_member(end, "line", line);
    json_object_set_int_member(end, "character", character);
    JsonObject *range = json_object_new();
    json_object_set_object_member(range, "start", start);
    json_object_set_object_member(range, "end", end);
    json_object_set_object_member(lsp_params, "range", range);
    JsonObject *context = json_object_new();
    json_object_set_array_member(context, "diagnostics", json_array_new());
    json_object_set_int_member(context, "triggerKind", 1);
    json_object_set_object_member(lsp_params, "context", context);
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method", "textDocument/codeAction");
    json_object_set_object_member(wrapper, "params", lsp_params);
    send_doc_request(self, doc, wrapper, CALL_CODE_ACTIONS, editor, 0);
}

void rh_lsp_bridge_apply_code_action(RhLspBridge *self, RhEditor *editor,
                                     JsonNode *action_node) {
    if (self == NULL || !self->ready || action_node == NULL ||
        !JSON_NODE_HOLDS_OBJECT(action_node)) {
        return;
    }
    JsonObject *action = json_node_get_object(action_node);
    if (json_object_has_member(action, "edit")) {
        JsonNode *edit_node = json_object_get_member(action, "edit");
        if (edit_node != NULL && JSON_NODE_HOLDS_OBJECT(edit_node)) {
            apply_workspace_edit(self, edit_node);
        }
    }
    const char *command_name = "";
    JsonNode *arguments = NULL;
    if (json_object_has_member(action, "command")) {
        JsonNode *command_node = json_object_get_member(action, "command");
        if (command_node != NULL && JSON_NODE_HOLDS_VALUE(command_node) &&
            json_node_get_value_type(command_node) == G_TYPE_STRING) {
            const char *name = json_node_get_string(command_node);
            command_name = name != NULL ? name : "";
            if (json_object_has_member(action, "arguments")) {
                JsonNode *args = json_object_get_member(action, "arguments");
                if (args != NULL && JSON_NODE_HOLDS_ARRAY(args)) {
                    arguments = args;
                }
            }
        } else if (command_node != NULL && JSON_NODE_HOLDS_OBJECT(command_node)) {
            JsonObject *cmd = json_node_get_object(command_node);
            command_name = json_object_get_string_member_with_default(
                cmd, "command", "");
            if (json_object_has_member(cmd, "arguments")) {
                JsonNode *args = json_object_get_member(cmd, "arguments");
                if (args != NULL && JSON_NODE_HOLDS_ARRAY(args)) {
                    arguments = args;
                }
            }
        }
    }
    if (command_name[0] != '\0') {
        JsonArray *copied = json_array_new();
        if (arguments != NULL) {
            JsonArray *src = json_node_get_array(arguments);
            guint n = json_array_get_length(src);
            for (guint i = 0; i < n; i++) {
                json_array_add_element(copied,
                    json_node_copy(json_array_get_element(src, i)));
            }
        }
        send_execute_command(self, editor, command_name, copied);
    }
}

void rh_lsp_bridge_organize_imports(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || !self->ready) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        return;
    }
    JsonArray *args = json_array_new();
    JsonNode *uri_node = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(uri_node, doc->uri);
    json_array_add_element(args, uri_node);
    send_execute_command(self, editor, "java.edit.organizeImports", args);
}

void rh_lsp_bridge_document_symbols(RhLspBridge *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || !self->ready) {
        return;
    }
    LspDoc *doc = find_doc(self, editor);
    if (doc == NULL) {
        return;
    }
    JsonObject *lsp_params = json_object_new();
    JsonObject *td = json_object_new();
    json_object_set_string_member(td, "uri", doc->uri);
    json_object_set_object_member(lsp_params, "textDocument", td);
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method",
                                  "textDocument/documentSymbol");
    json_object_set_object_member(wrapper, "params", lsp_params);
    send_doc_request(self, doc, wrapper, CALL_DOC_SYMBOLS, editor, 0);
}

void rh_lsp_bridge_workspace_symbols(RhLspBridge *self, RhEditor *editor,
                                     const char *query) {
    if (self == NULL || !self->ready) {
        return;
    }
    JsonObject *lsp_params = json_object_new();
    json_object_set_string_member(lsp_params, "query",
                                  query != NULL ? query : "");
    JsonObject *wrapper = json_object_new();
    json_object_set_string_member(wrapper, "method", "workspace/symbol");
    json_object_set_object_member(wrapper, "params", lsp_params);
    send_request(self, "lsp.request", wrapper, CALL_WORKSPACE_SYMBOLS, editor,
                 0);
}

/* Convert a CompletionItem's newText into plain text + selection. LSP
 * snippet placeholders use smart Java defaults derived from the method
 * signature in label (e.g. println(String x) -> println(""); with caret
 * inside the quotes). */
static char *completion_expand_text(JsonObject *item, const char *raw,
                                    gboolean snippet, int *sel_start,
                                    int *sel_end, GArray **out_stops,
                                    int *out_exit) {
    *sel_start = 0;
    *sel_end = 0;
    *out_stops = NULL;
    *out_exit = 0;
    if (raw == NULL) {
        raw = "";
    }
    if (!snippet) {
        int len = (int)g_utf8_strlen(raw, -1);
        *sel_start = len;
        *sel_end = len;
        *out_exit = len;
        return g_strdup(raw);
    }
    const char *label = json_object_get_string_member_with_default(
        item, "label", "");
    GPtrArray *types = rh_snippet_param_types_from_label(label);
    guint count = types != NULL ? types->len : 0;
    const char **defaults = g_new0(const char *, count > 0 ? count : 1);
    gboolean *omit = g_new0(gboolean, count > 0 ? count : 1);
    for (guint i = 0; i < count; i++) {
        const char *type = g_ptr_array_index(types, i);
        if (g_str_has_suffix(type, "...")) {
            omit[i] = TRUE;
        } else {
            defaults[i] = rh_snippet_java_default(type, NULL);
        }
    }
    RhSnippetResult expanded = {0};
    if (rh_snippet_expand(raw, (const char *const *)defaults, omit, count,
                          &expanded)) {
        *sel_start = expanded.sel_start;
        *sel_end = expanded.sel_end;
        *out_stops = expanded.stops;
        expanded.stops = NULL;
        *out_exit = expanded.exit_pos;
        char *text = expanded.text != NULL ? expanded.text : g_strdup("");
        expanded.text = NULL;
        rh_snippet_result_clear(&expanded);
        for (guint i = 0; i < count; i++) {
            g_free((gpointer)defaults[i]);
        }
        g_free(defaults);
        g_free(omit);
        if (types != NULL) {
            g_ptr_array_unref(types);
        }
        return text;
    }
    for (guint i = 0; i < count; i++) {
        g_free((gpointer)defaults[i]);
    }
    g_free(defaults);
    g_free(omit);
    if (types != NULL) {
        g_ptr_array_unref(types);
    }
    int len = (int)g_utf8_strlen(raw, -1);
    *sel_start = len;
    *sel_end = len;
    *out_exit = len;
    return g_strdup(raw);
}

gboolean rh_lsp_bridge_apply_completion(RhLspBridge *self, RhEditor *editor,
                                        JsonNode *item) {
    (void)self;
    if (editor == NULL || item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
        return FALSE;
    }
    JsonObject *obj = json_node_get_object(item);
    gboolean snippet = json_object_get_int_member_with_default(
        obj, "insertTextFormat", 1) == 2;
    int sel_start = 0;
    int sel_end = 0;
    GArray *snippet_stops = NULL;
    int snippet_exit = 0;
    GArray *spans = g_array_new(FALSE, FALSE, sizeof(EditorEditSpan));
    EditorEditSpan main_span = {0};
    gboolean have_main = FALSE;
    if (json_object_has_member(obj, "textEdit")) {
        JsonNode *te_node = json_object_get_member(obj, "textEdit");
        if (te_node != NULL && JSON_NODE_HOLDS_OBJECT(te_node)) {
            JsonObject *te = json_node_get_object(te_node);
            if (json_object_has_member(te, "range") &&
                lsp_range_to_offsets(editor,
                    json_object_get_member(te, "range"), &main_span.start,
                    &main_span.end)) {
                const char *raw = json_object_get_string_member_with_default(
                    te, "newText", "");
                main_span.text = completion_expand_text(
                    obj, raw, snippet, &sel_start, &sel_end,
                    &snippet_stops, &snippet_exit);
                have_main = TRUE;
            }
        }
    }
    if (have_main) {
        /* The user may have typed more identifier characters after the
         * completion request was sent; extend/shrink the replacement range
         * over the current word prefix so accepting never duplicates or eats
         * text. */
        int cursor = rh_editor_get_cursor_offset(editor);
        char *content = rh_editor_get_text(editor, NULL);
        if (content != NULL) {
            int char_count = (int)g_utf8_strlen(content, -1);
            cursor = MAX(0, MIN(cursor, char_count));
            if (main_span.end < cursor) {
                const char *p = g_utf8_offset_to_pointer(content,
                                                         main_span.end);
                const char *stop = g_utf8_offset_to_pointer(content, cursor);
                gboolean ident_only = p <= stop;
                for (const char *q = p; ident_only && q < stop;
                     q = g_utf8_next_char(q)) {
                    gunichar ch = g_utf8_get_char(q);
                    if (!(g_unichar_isalnum(ch) || ch == '_' || ch == '$')) {
                        ident_only = FALSE;
                    }
                }
                if (ident_only) {
                    main_span.end = cursor;
                }
            } else if (main_span.end > cursor) {
                const char *p = g_utf8_offset_to_pointer(content, cursor);
                const char *stop = g_utf8_offset_to_pointer(content,
                                                            main_span.end);
                gboolean ident_only = p <= stop;
                for (const char *q = p; ident_only && q < stop;
                     q = g_utf8_next_char(q)) {
                    gunichar ch = g_utf8_get_char(q);
                    if (!(g_unichar_isalnum(ch) || ch == '_' || ch == '$')) {
                        ident_only = FALSE;
                    }
                }
                if (ident_only) {
                    main_span.end = cursor;
                }
            }
            if (main_span.start > main_span.end) {
                main_span.start = main_span.end;
            }
            g_free(content);
        }
    }
    if (!have_main) {
        const char *insert = json_object_get_string_member_with_default(
            obj, "insertText", "");
        if (insert[0] == '\0') {
            insert = json_object_get_string_member_with_default(
                obj, "label", "");
        }
        if (insert[0] == '\0') {
            g_array_free(spans, TRUE);
            return FALSE;
        }
        int cursor = rh_editor_get_cursor_offset(editor);
        char *text = rh_editor_get_text(editor, NULL);
        const char *cursor_ptr = g_utf8_offset_to_pointer(text, cursor);
        const char *prefix = cursor_ptr;
        while (prefix > text) {
            const char *prev = g_utf8_find_prev_char(text, prefix);
            if (prev == NULL) {
                break;
            }
            gunichar ch = g_utf8_get_char(prev);
            if (g_unichar_isalnum(ch) || ch == '_' || ch == '$') {
                prefix = prev;
            } else {
                break;
            }
        }
        int prefix_chars = (int)g_utf8_pointer_to_offset(prefix, cursor_ptr);
        main_span.start = cursor - prefix_chars;
        main_span.end = cursor;
        main_span.text = completion_expand_text(
            obj, insert, snippet, &sel_start, &sel_end,
            &snippet_stops, &snippet_exit);
        g_free(text);
        have_main = TRUE;
    }
    if (!have_main) {
        g_array_free(spans, TRUE);
        return FALSE;
    }
    gboolean main_is_valid = main_span.start >= 0 && main_span.end >= 0;
    if (!main_is_valid) {
        g_free(main_span.text);
        g_array_free(spans, TRUE);
        return FALSE;
    }
    g_array_append_val(spans, main_span);
    guint main_index = spans->len - 1;
    if (json_object_has_member(obj, "additionalTextEdits")) {
        append_editor_edit_array(spans, editor,
            json_object_get_member(obj, "additionalTextEdits"));
    }
    int delta_before = 0;
    for (guint i = 0; i < spans->len; i++) {
        if (i == main_index) {
            continue;
        }
        EditorEditSpan *span = &g_array_index(spans, EditorEditSpan, i);
        if (span->start < main_span.start) {
            int removed = span->end - span->start;
            int inserted = (int)g_utf8_strlen(span->text, -1);
            delta_before += inserted - removed;
        }
    }
    int target_start = main_span.start + delta_before + sel_start;
    int target_end = main_span.start + delta_before + sel_end;
    g_array_sort(spans, compare_editor_spans_desc);
    for (guint i = 0; i < spans->len; i++) {
        EditorEditSpan *span = &g_array_index(spans, EditorEditSpan, i);
        rh_editor_replace_range(editor, span->start, span->end, span->text);
        g_free(span->text);
    }
    g_array_free(spans, TRUE);
    rh_editor_select_range(editor, target_start, target_end);
    if (snippet) {
        int base = main_span.start + delta_before;
        guint count_stops = snippet_stops != NULL ? snippet_stops->len : 0;
        RhEditorSnippetStop *abs = g_new0(RhEditorSnippetStop,
                                          count_stops > 0 ? count_stops : 1);
        for (guint i = 0; i < count_stops; i++) {
            RhSnippetStop *rel = &g_array_index(snippet_stops,
                                                RhSnippetStop, i);
            abs[i].start_char = base + rel->start;
            abs[i].end_char = base + rel->end;
        }
        rh_editor_begin_snippet(editor, abs, count_stops,
                                base + snippet_exit);
        g_free(abs);
    } else {
        rh_editor_end_snippet(editor);
    }
    if (snippet_stops != NULL) {
        g_array_unref(snippet_stops);
    }
    return TRUE;
}
