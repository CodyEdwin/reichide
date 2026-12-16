/*
 * reichide/ui/agent_panel.c — ACP agent chat panel widget implementation.
 *
 * The panel is deliberately transport-agnostic: app.c translates engine
 * events into handle_update()/show_permission()/prompt_finished() calls and
 * receives user actions via RhAgentPanelCallbacks. Widgets inside the
 * transcript are created once per message/tool/permission and updated in
 * place for streaming chunks so long conversations stay cheap.
 */
#include "reichide/ui/agent_panel.h"

#include <string.h>

typedef struct {
    GtkWidget *box;
    GtkLabel *title;
    GtkLabel *status;
    GtkLabel *detail;
} ToolCard;

typedef struct {
    GtkWidget *box;
    GtkLabel *status;
    GPtrArray *buttons; /* GtkWidget* borrowed from @box */
    gboolean answered;
} PermissionCard;

typedef struct {
    RhAgentPanel *panel;
    char *config_id;
    GPtrArray *values; /* char* owned */
} ConfigCtx;

struct _RhAgentPanel {
    RhAgentPanelCallbacks callbacks;
    gpointer user_data;

    GtkWidget *root;
    GtkWidget *title_label;
    GtkWidget *status_label;
    GtkWidget *config_button;
    GtkWidget *config_box;
    GtkWidget *sessions_button;
    GtkWidget *usage_label;
    GtkWidget *scroll;
    GtkWidget *transcript_box;
    GtkWidget *input_view;
    GtkTextBuffer *input_buffer;
    GtkWidget *hint_label;
    GtkWidget *attach_check;
    GtkWidget *send_button;
    GtkWidget *cancel_button;
    GtkWidget *new_button;

    gboolean prompt_running;
    gboolean config_updating;
    gboolean history_replay;
    gboolean auto_scroll;
    gboolean programmatic_scroll;
    guint scroll_source;

    GHashTable *message_labels; /* key -> GtkLabel* borrowed */
    GHashTable *tool_cards;     /* key -> ToolCard* owned */
    GHashTable *permissions;    /* request_id -> PermissionCard* owned */
};

/* ---- small GTK/JSON helpers ------------------------------------------ */

static void clear_container(GtkWidget *box) {
    if (box == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(box);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_box_remove(GTK_BOX(box), child);
        child = next;
    }
}

static GtkWidget *make_label(const char *text, const char *css, gboolean wrap,
                             gboolean selectable) {
    GtkWidget *label = gtk_label_new(text != NULL ? text : "");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    if (wrap) {
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    }
    if (selectable) {
        gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    }
    if (css != NULL) {
        gtk_widget_add_css_class(label, css);
    }
    return label;
}

static const char *json_string(JsonObject *obj, const char *key) {
    if (obj == NULL || !json_object_has_member(obj, key)) {
        return "";
    }
    JsonNode *node = json_object_get_member(obj, key);
    if (node == NULL || !JSON_NODE_HOLDS_VALUE(node)) {
        return "";
    }
    GType type = json_node_get_value_type(node);
    if (type != G_TYPE_STRING) {
        return "";
    }
    const char *value = json_node_get_string(node);
    return value != NULL ? value : "";
}

static double json_double(JsonObject *obj, const char *key, double fallback) {
    if (obj == NULL || !json_object_has_member(obj, key)) {
        return fallback;
    }
    JsonNode *node = json_object_get_member(obj, key);
    if (node == NULL || !JSON_NODE_HOLDS_VALUE(node)) {
        return fallback;
    }
    GType type = json_node_get_value_type(node);
    if (type == G_TYPE_DOUBLE || type == G_TYPE_FLOAT) {
        return json_node_get_double(node);
    }
    if (type == G_TYPE_INT64 || type == G_TYPE_INT) {
        return (double)json_node_get_int(node);
    }
    return fallback;
}

static char *json_node_compact(JsonNode *node) {
    if (node == NULL) {
        return g_strdup("");
    }
    JsonGenerator *gen = json_generator_new();
    json_generator_set_root(gen, node);
    char *data = json_generator_to_data(gen, NULL);
    g_object_unref(gen);
    return data != NULL ? data : g_strdup("");
}

static void append_detail_line(GString *detail, const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (detail->len > 0) {
        g_string_append_c(detail, '\n');
    }
    g_string_append(detail, text);
}

static void transcript_scroll_bottom(RhAgentPanel *self) {
    if (self->scroll == NULL) {
        return;
    }
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scroll));
    if (adj != NULL) {
        self->programmatic_scroll = TRUE;
        gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj));
        self->programmatic_scroll = FALSE;
    }
}

static gboolean scroll_idle_cb(gpointer user_data) {
    RhAgentPanel *self = user_data;
    self->scroll_source = 0;
    if (self->auto_scroll) {
        transcript_scroll_bottom(self);
    }
    return G_SOURCE_REMOVE;
}

/* User wheel/touch scrolling away from the bottom disables auto-follow so
 * streaming updates cannot yank the transcript back down; scrolling back to
 * the bottom re-enables it. */
static void on_scroll_vadj_changed(GtkAdjustment *adj, gpointer user_data) {
    RhAgentPanel *self = user_data;
    if (self->programmatic_scroll || adj == NULL) {
        return;
    }
    double upper = gtk_adjustment_get_upper(adj);
    double page = gtk_adjustment_get_page_size(adj);
    double value = gtk_adjustment_get_value(adj);
    self->auto_scroll = (upper - page - value) <= 24.0;
}

static void schedule_scroll(RhAgentPanel *self) {
    if (self->root == NULL || self->scroll == NULL) {
        return;
    }
    if (self->scroll_source != 0) {
        g_source_remove(self->scroll_source);
    }
    self->scroll_source = g_timeout_add(20, scroll_idle_cb, self);
}

/* ---- streaming message bubbles --------------------------------------- */

static void stream_append(RhAgentPanel *self, const char *kind,
                          const char *message_id, const char *role_text,
                          const char *delta) {
    if (self->transcript_box == NULL || delta == NULL || delta[0] == '\0') {
        return;
    }
    gboolean thought = g_strcmp0(kind, "thought") == 0;
    char *key;
    if (message_id != NULL && message_id[0] != '\0') {
        key = g_strdup_printf("%s:%s", kind, message_id);
    } else {
        key = g_strdup_printf("%s:current", kind);
    }
    GtkLabel *label = g_hash_table_lookup(self->message_labels, key);
    if (label == NULL) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_add_css_class(box,
                                 thought ? "rh-agent-thought" : "rh-agent-assistant");
        gtk_box_append(GTK_BOX(box),
                       make_label(role_text, "rh-agent-role", FALSE, FALSE));
        GtkWidget *content = make_label("", "rh-agent-text", TRUE, TRUE);
        if (thought) {
            gtk_widget_add_css_class(content, "rh-agent-thought-text");
        }
        gtk_box_append(GTK_BOX(box), content);
        gtk_box_append(GTK_BOX(self->transcript_box), box);
        label = GTK_LABEL(content);
        /* Map takes ownership of @key. */
        g_hash_table_insert(self->message_labels, key, label);
        key = NULL;
        schedule_scroll(self);
    }
    g_free(key);
    const char *old = gtk_label_get_text(label);
    char *combined = g_strconcat(old, delta, NULL);
    gtk_label_set_text(label, combined);
    g_free(combined);
    schedule_scroll(self);
}

static void stream_user_append(RhAgentPanel *self, const char *message_id,
                               const char *delta) {
    if (self == NULL || self->transcript_box == NULL || delta == NULL ||
        delta[0] == '\0') {
        return;
    }
    char *key = message_id != NULL && message_id[0] != '\0'
        ? g_strdup_printf("history-user:%s", message_id)
        : g_strdup("history-user:current");
    GtkLabel *label = g_hash_table_lookup(self->message_labels, key);
    if (label == NULL) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_add_css_class(box, "rh-agent-user");
        gtk_box_append(GTK_BOX(box),
                       make_label("You", "rh-agent-role", FALSE, FALSE));
        GtkWidget *content = make_label("", "rh-agent-text", TRUE, TRUE);
        gtk_box_append(GTK_BOX(box), content);
        gtk_box_append(GTK_BOX(self->transcript_box), box);
        label = GTK_LABEL(content);
        g_hash_table_insert(self->message_labels, key, label);
        key = NULL;
        schedule_scroll(self);
    }
    g_free(key);
    const char *old = gtk_label_get_text(label);
    char *combined = g_strconcat(old, delta, NULL);
    gtk_label_set_text(label, combined);
    g_free(combined);
    schedule_scroll(self);
}

/* ---- tool-call cards ------------------------------------------------- */

static ToolCard *ensure_tool_card(RhAgentPanel *self, const char *id,
                                  const char *title) {
    ToolCard *card = g_hash_table_lookup(self->tool_cards, id);
    if (card != NULL) {
        return card;
    }
    if (self->transcript_box == NULL) {
        return NULL;
    }
    card = g_new0(ToolCard, 1);
    card->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(card->box, "rh-agent-tool");
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    card->title = GTK_LABEL(make_label(title != NULL && title[0] != '\0'
                                               ? title : "Tool",
                                       "rh-agent-tool-title", FALSE, FALSE));
    gtk_widget_set_hexpand(GTK_WIDGET(card->title), TRUE);
    gtk_label_set_ellipsize(card->title, PANGO_ELLIPSIZE_END);
    card->status = GTK_LABEL(make_label("", "rh-agent-role", FALSE, FALSE));
    gtk_box_append(GTK_BOX(header), GTK_WIDGET(card->title));
    gtk_box_append(GTK_BOX(header), GTK_WIDGET(card->status));
    card->detail = GTK_LABEL(make_label("", "rh-agent-text", TRUE, TRUE));
    gtk_widget_set_visible(GTK_WIDGET(card->detail), FALSE);
    gtk_box_append(GTK_BOX(card->box), header);
    gtk_box_append(GTK_BOX(card->box), GTK_WIDGET(card->detail));
    gtk_box_append(GTK_BOX(self->transcript_box), card->box);
    g_hash_table_insert(self->tool_cards, g_strdup(id), card);
    schedule_scroll(self);
    return card;
}

static guint trim_trailing_empty_line(char **lines, guint count) {
    if (count > 0 && lines[count - 1][0] == '\0') {
        count--;
    }
    return count;
}

/* Append a small line-prefixed excerpt of a diff side slice, bounded by
 * @max_lines/@max_bytes to keep permission/tool cards compact. */
static void append_diff_lines(GString *detail, char **lines, guint start,
                              guint count, char prefix, guint max_lines,
                              gsize max_bytes) {
    guint shown = 0;
    gsize bytes = 0;
    for (guint i = 0; i < count && shown < max_lines; i++) {
        const char *line = lines[start + i];
        gsize line_len = strlen(line);
        if (max_bytes > 0 && bytes + line_len + 2 > max_bytes) {
            break;
        }
        char *formatted = g_strdup_printf("%c %s", prefix, line);
        append_detail_line(detail, formatted);
        g_free(formatted);
        bytes += line_len + 2;
        shown++;
    }
    if (shown < count) {
        char *more = g_strdup_printf("  … (%u more line%s)",
                                     count - shown,
                                     count - shown == 1 ? "" : "s");
        append_detail_line(detail, more);
        g_free(more);
    }
}

/* Render the changed middle of oldText/newText as bounded -/+ lines.
 * Trimming the shared prefix and suffix keeps unrelated file prelude/postlude
 * out of the card; the remainder is shown verbatim. */
static void append_diff_detail(GString *detail, JsonObject *cobj) {
    const char *path = json_string(cobj, "path");
    if (path[0] != '\0') {
        char *line = g_strdup_printf("diff: %s", path);
        append_detail_line(detail, line);
        g_free(line);
    }
    const char *old_text = json_string(cobj, "oldText");
    const char *new_text = json_string(cobj, "newText");
    if (old_text[0] == '\0' && new_text[0] == '\0') {
        return;
    }
    char **old_lines = g_strsplit(old_text, "\n", -1);
    char **new_lines = g_strsplit(new_text, "\n", -1);
    guint old_count = trim_trailing_empty_line(old_lines,
                                               g_strv_length(old_lines));
    guint new_count = trim_trailing_empty_line(new_lines,
                                               g_strv_length(new_lines));
    guint prefix = 0;
    while (prefix < old_count && prefix < new_count &&
           g_strcmp0(old_lines[prefix], new_lines[prefix]) == 0) {
        prefix++;
    }
    guint suffix = 0;
    while (suffix < old_count - prefix && suffix < new_count - prefix &&
           g_strcmp0(old_lines[old_count - 1 - suffix],
                     new_lines[new_count - 1 - suffix]) == 0) {
        suffix++;
    }
    guint old_changed = old_count - prefix - suffix;
    guint new_changed = new_count - prefix - suffix;
    if (old_changed == 0 && new_changed == 0) {
        append_detail_line(detail, "  (no changes)");
    } else {
        append_diff_lines(detail, old_lines, prefix, old_changed, '-', 12, 700);
        append_diff_lines(detail, new_lines, prefix, new_changed, '+', 12, 900);
    }
    g_strfreev(old_lines);
    g_strfreev(new_lines);
}

/* Build a bounded human-readable tool-call detail from locations, content
 * and (optionally) rawInput. Used by both tool cards and permission cards so
 * users can review file paths, commands and diffs before approving. */
static GString *build_tool_detail(JsonObject *obj, gboolean force_raw) {
    GString *detail = g_string_new(NULL);
    if (obj == NULL) {
        return detail;
    }
    if (json_object_has_member(obj, "locations")) {
        JsonNode *loc_node = json_object_get_member(obj, "locations");
        if (JSON_NODE_HOLDS_ARRAY(loc_node)) {
            JsonArray *locs = json_node_get_array(loc_node);
            guint n = json_array_get_length(locs);
            for (guint i = 0; i < n; i++) {
                JsonNode *item = json_array_get_element(locs, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *loc = json_node_get_object(item);
                const char *path = json_string(loc, "path");
                if (path[0] == '\0') {
                    continue;
                }
                char *line = NULL;
                if (json_object_has_member(loc, "line")) {
                    line = g_strdup_printf("• %s:%" G_GINT64_FORMAT,
                        path,
                        json_object_get_int_member_with_default(loc, "line", 0));
                } else {
                    line = g_strdup_printf("• %s", path);
                }
                append_detail_line(detail, line);
                g_free(line);
            }
        }
    }
    if (json_object_has_member(obj, "content")) {
        JsonNode *content_node = json_object_get_member(obj, "content");
        if (JSON_NODE_HOLDS_ARRAY(content_node)) {
            JsonArray *items = json_node_get_array(content_node);
            guint n = json_array_get_length(items);
            for (guint i = 0; i < n; i++) {
                JsonNode *item = json_array_get_element(items, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *cobj = json_node_get_object(item);
                const char *type = json_string(cobj, "type");
                if (g_strcmp0(type, "content") == 0 &&
                    json_object_has_member(cobj, "content")) {
                    JsonNode *inner_node = json_object_get_member(cobj, "content");
                    if (JSON_NODE_HOLDS_OBJECT(inner_node)) {
                        JsonObject *inner = json_node_get_object(inner_node);
                        if (g_strcmp0(json_string(inner, "type"), "text") == 0) {
                            append_detail_line(detail, json_string(inner, "text"));
                        }
                    }
                } else if (g_strcmp0(type, "diff") == 0) {
                    append_diff_detail(detail, cobj);
                } else if (g_strcmp0(type, "terminal") == 0) {
                    const char *tid = json_string(cobj, "terminalId");
                    if (tid[0] != '\0') {
                        char *line = g_strdup_printf("terminal: %s", tid);
                        append_detail_line(detail, line);
                        g_free(line);
                    }
                }
            }
        }
    }
    if ((force_raw || detail->len == 0) &&
        json_object_has_member(obj, "rawInput")) {
        JsonNode *raw = json_object_get_member(obj, "rawInput");
        if (raw != NULL && JSON_NODE_HOLDS_OBJECT(raw) &&
            json_object_get_size(json_node_get_object(raw)) > 0) {
            char *compact = json_node_compact(raw);
            if (compact[0] != '\0' && g_strcmp0(compact, "{}") != 0) {
                gsize limit = force_raw ? 900 : 400;
                if (strlen(compact) > limit) {
                    char *cut = g_strndup(compact, limit);
                    char *with_dots = g_strconcat(cut, "…", NULL);
                    append_detail_line(detail, with_dots);
                    g_free(cut);
                    g_free(with_dots);
                } else {
                    append_detail_line(detail, compact);
                }
            }
            g_free(compact);
        }
    }
    return detail;
}

static void tool_card_update(RhAgentPanel *self, JsonObject *obj) {
    const char *id = json_string(obj, "toolCallId");
    if (id[0] == '\0') {
        return;
    }
    const char *title = json_string(obj, "title");
    if (title[0] == '\0') {
        title = json_string(obj, "name");
    }
    ToolCard *card = ensure_tool_card(self, id,
                                      title[0] != '\0' ? title : "Tool");
    if (card == NULL) {
        return;
    }
    if (title[0] != '\0') {
        gtk_label_set_text(card->title, title);
    }
    const char *status = json_string(obj, "status");
    if (status[0] != '\0') {
        gtk_label_set_text(card->status, status);
    }
    GString *detail = build_tool_detail(obj, FALSE);
    if (detail->len > 4000) {
        g_string_truncate(detail, 4000);
        g_string_append(detail, "\n…");
    }
    if (detail->len > 0) {
        gtk_label_set_text(card->detail, detail->str);
        gtk_widget_set_visible(GTK_WIDGET(card->detail), TRUE);
    } else {
        gtk_widget_set_visible(GTK_WIDGET(card->detail), FALSE);
    }
    g_string_free(detail, TRUE);
    schedule_scroll(self);
}

static void plan_card_update(RhAgentPanel *self, JsonObject *update) {
    if (!json_object_has_member(update, "entries")) {
        return;
    }
    JsonNode *entries_node = json_object_get_member(update, "entries");
    if (!JSON_NODE_HOLDS_ARRAY(entries_node)) {
        return;
    }
    ToolCard *card = ensure_tool_card(self, "__plan__", "Plan");
    if (card == NULL) {
        return;
    }
    gtk_label_set_text(card->status, "plan");
    GString *detail = g_string_new(NULL);
    JsonArray *entries = json_node_get_array(entries_node);
    guint n = json_array_get_length(entries);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(entries, i);
        if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
            continue;
        }
        JsonObject *entry = json_node_get_object(item);
        const char *content = json_string(entry, "content");
        const char *status = json_string(entry, "status");
        if (content[0] == '\0') {
            continue;
        }
        char *line = g_strdup_printf("• [%s] %s",
                                     status[0] != '\0' ? status : "pending",
                                     content);
        append_detail_line(detail, line);
        g_free(line);
    }
    if (detail->len > 0) {
        gtk_label_set_text(card->detail, detail->str);
        gtk_widget_set_visible(GTK_WIDGET(card->detail), TRUE);
    }
    g_string_free(detail, TRUE);
    schedule_scroll(self);
}

/* ---- permissions ----------------------------------------------------- */

static void permission_card_free(gpointer data) {
    PermissionCard *card = data;
    if (card == NULL) {
        return;
    }
    if (card->buttons != NULL) {
        g_ptr_array_unref(card->buttons);
    }
    g_free(card);
}

typedef struct {
    RhAgentPanel *panel;
    char *request_id;
    char *option_id;
    char *status_text;
    gboolean cancelled;
    PermissionCard *card;
} PermissionClick;

static void permission_click_free(gpointer data) {
    PermissionClick *ctx = data;
    if (ctx == NULL) {
        return;
    }
    g_free(ctx->request_id);
    g_free(ctx->option_id);
    g_free(ctx->status_text);
    g_free(ctx);
}

static void finish_permission_card(PermissionCard *card,
                                   const char *status_text) {
    card->answered = TRUE;
    if (card->buttons != NULL) {
        for (guint i = 0; i < card->buttons->len; i++) {
            GtkWidget *button = g_ptr_array_index(card->buttons, i);
            gtk_widget_set_sensitive(button, FALSE);
        }
    }
    if (card->status != NULL) {
        gtk_label_set_text(card->status, status_text);
    }
}

static void on_permission_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    PermissionClick *ctx = user_data;
    if (ctx == NULL || ctx->card == NULL || ctx->card->answered) {
        return;
    }
    finish_permission_card(ctx->card, ctx->status_text);
    if (ctx->panel->callbacks.permission != NULL) {
        ctx->panel->callbacks.permission(ctx->request_id, ctx->option_id,
                                         ctx->cancelled,
                                         ctx->panel->user_data);
    }
}

static void add_permission_button(RhAgentPanel *self, PermissionCard *card,
                                  GtkWidget *container, const char *request_id,
                                  const char *option_id, const char *label,
                                  const char *status_text, gboolean cancelled,
                                  const char *css_class) {
    GtkWidget *button = gtk_button_new_with_label(label);
    if (css_class != NULL) {
        gtk_widget_add_css_class(button, css_class);
    }
    PermissionClick *ctx = g_new0(PermissionClick, 1);
    ctx->panel = self;
    ctx->request_id = g_strdup(request_id);
    ctx->option_id = option_id != NULL ? g_strdup(option_id) : NULL;
    ctx->status_text = g_strdup(status_text);
    ctx->cancelled = cancelled;
    ctx->card = card;
    g_object_set_data_full(G_OBJECT(button), "rh-perm-ctx", ctx,
                           permission_click_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_permission_clicked), ctx);
    g_ptr_array_add(card->buttons, button);
    gtk_flow_box_append(GTK_FLOW_BOX(container), button);
}

void rh_agent_panel_show_permission(RhAgentPanel *self, const char *request_id,
                                    JsonObject *tool_call, JsonArray *options) {
    if (self == NULL || self->transcript_box == NULL || request_id == NULL ||
        request_id[0] == '\0') {
        return;
    }
    if (g_hash_table_contains(self->permissions, request_id)) {
        return;
    }
    PermissionCard *card = g_new0(PermissionCard, 1);
    card->buttons = g_ptr_array_new();
    card->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_widget_add_css_class(card->box, "rh-agent-permission");
    const char *title = tool_call != NULL ? json_string(tool_call, "title") : "";
    if (title[0] == '\0' && tool_call != NULL) {
        title = json_string(tool_call, "name");
    }
    if (title[0] == '\0') {
        title = "agent action";
    }
    char *header = g_strdup_printf("Permission required: %s", title);
    gtk_box_append(GTK_BOX(card->box),
                   make_label(header, "rh-agent-tool-title", TRUE, FALSE));
    g_free(header);
    if (tool_call != NULL) {
        const char *kind = json_string(tool_call, "kind");
        if (kind[0] != '\0') {
            char *kind_text = g_strdup_printf("Tool kind: %s", kind);
            gtk_box_append(GTK_BOX(card->box),
                           make_label(kind_text, "rh-agent-note", FALSE, FALSE));
            g_free(kind_text);
        }
        GString *detail = build_tool_detail(tool_call, TRUE);
        if (detail->len > 1400) {
            g_string_truncate(detail, 1400);
            g_string_append(detail, "\n…");
        }
        if (detail->len > 0) {
            gtk_box_append(GTK_BOX(card->box),
                           make_label(detail->str, "rh-agent-text", TRUE, TRUE));
        }
        g_string_free(detail, TRUE);
    }
    GtkWidget *flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 2);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_box_append(GTK_BOX(card->box), flow);
    guint count = options != NULL ? json_array_get_length(options) : 0;
    for (guint i = 0; i < count; i++) {
        JsonNode *node = json_array_get_element(options, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *opt = json_node_get_object(node);
        const char *option_id = json_string(opt, "optionId");
        if (option_id[0] == '\0') {
            continue;
        }
        const char *name = json_string(opt, "name");
        const char *kind = json_string(opt, "kind");
        const char *status_text = "Answered";
        const char *css = NULL;
        if (strstr(kind, "allow_once") != NULL) {
            status_text = "Allowed";
            css = "suggested-action";
        } else if (strstr(kind, "allow_always") != NULL) {
            status_text = "Allowed (always)";
            css = "suggested-action";
        } else if (strstr(kind, "reject") != NULL) {
            status_text = "Rejected";
        }
        add_permission_button(self, card, flow, request_id, option_id,
                              name[0] != '\0' ? name : option_id, status_text,
                              FALSE, css);
    }
    add_permission_button(self, card, flow, request_id, NULL, "Cancel",
                          "Cancelled", TRUE, NULL);
    card->status = GTK_LABEL(make_label("Waiting for your decision",
                                        "rh-agent-note", TRUE, FALSE));
    gtk_box_append(GTK_BOX(card->box), GTK_WIDGET(card->status));
    gtk_box_append(GTK_BOX(self->transcript_box), card->box);
    g_hash_table_insert(self->permissions, g_strdup(request_id), card);
    schedule_scroll(self);
}

/* ---- config option dropdowns ----------------------------------------- */

static void config_ctx_free(gpointer data) {
    ConfigCtx *ctx = data;
    if (ctx == NULL) {
        return;
    }
    g_free(ctx->config_id);
    if (ctx->values != NULL) {
        g_ptr_array_unref(ctx->values);
    }
    g_free(ctx);
}

static void on_config_changed(GObject *object, GParamSpec *pspec,
                              gpointer user_data) {
    (void)pspec;
    ConfigCtx *ctx = user_data;
    RhAgentPanel *self = ctx->panel;
    if (self->config_updating || !GTK_IS_DROP_DOWN(object)) {
        return;
    }
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(object));
    if (index < ctx->values->len && self->callbacks.config_changed != NULL) {
        const char *value = g_ptr_array_index(ctx->values, index);
        self->callbacks.config_changed(ctx->config_id, value,
                                       self->user_data);
    }
}

/* Ellipsized item factory so long model names never force the dropdown (and
 * therefore the popover and panel) to grow past the panel width. */
static void dropdown_item_setup(GtkSignalListItemFactory *factory,
                                GtkListItem *item, gpointer user_data) {
    (void)factory;
    (void)user_data;
    GtkWidget *label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 22);
    gtk_list_item_set_child(item, label);
}

static void dropdown_item_bind(GtkSignalListItemFactory *factory,
                               GtkListItem *item, gpointer user_data) {
    (void)factory;
    (void)user_data;
    GObject *object = gtk_list_item_get_item(item);
    GtkWidget *label = gtk_list_item_get_child(item);
    const char *text = "";
    if (object != NULL && GTK_IS_STRING_OBJECT(object)) {
        const char *value = gtk_string_object_get_string(
            GTK_STRING_OBJECT(object));
        if (value != NULL) {
            text = value;
        }
    }
    gtk_label_set_text(GTK_LABEL(label), text);
}

static GtkListItemFactory *make_dropdown_factory(void) {
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(dropdown_item_setup), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(dropdown_item_bind), NULL);
    return factory;
}

void rh_agent_panel_set_config_options(RhAgentPanel *self, JsonNode *options) {
    if (self == NULL || self->config_box == NULL) {
        return;
    }
    self->config_updating = TRUE;
    clear_container(self->config_box);
    if (options == NULL || !JSON_NODE_HOLDS_ARRAY(options)) {
        self->config_updating = FALSE;
        return;
    }
    JsonArray *arr = json_node_get_array(options);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *entry_node = json_array_get_element(arr, i);
        if (entry_node == NULL || !JSON_NODE_HOLDS_OBJECT(entry_node)) {
            continue;
        }
        JsonObject *entry = json_node_get_object(entry_node);
        const char *type = json_string(entry, "type");
        const char *id = json_string(entry, "id");
        if (id[0] == '\0' || g_strcmp0(type, "select") != 0 ||
            !json_object_has_member(entry, "options")) {
            continue;
        }
        JsonNode *opts_node = json_object_get_member(entry, "options");
        if (!JSON_NODE_HOLDS_ARRAY(opts_node)) {
            continue;
        }
        JsonArray *opts = json_node_get_array(opts_node);
        guint m = json_array_get_length(opts);
        GPtrArray *values = g_ptr_array_new_with_free_func(g_free);
        GPtrArray *labels = g_ptr_array_new_with_free_func(g_free);
        const char *current = json_string(entry, "currentValue");
        guint selected = 0;
        for (guint j = 0; j < m; j++) {
            JsonNode *opt_node = json_array_get_element(opts, j);
            if (opt_node == NULL || !JSON_NODE_HOLDS_OBJECT(opt_node)) {
                continue;
            }
            JsonObject *opt = json_node_get_object(opt_node);
            const char *value = json_string(opt, "value");
            if (value[0] == '\0') {
                continue;
            }
            const char *name = json_string(opt, "name");
            if (g_strcmp0(value, current) == 0) {
                selected = values->len;
            }
            g_ptr_array_add(values, g_strdup(value));
            g_ptr_array_add(labels, g_strdup(name[0] != '\0' ? name : value));
        }
        if (values->len == 0) {
            g_ptr_array_unref(values);
            g_ptr_array_unref(labels);
            continue;
        }
        g_ptr_array_add(labels, NULL);
        GtkWidget *dropdown = gtk_drop_down_new_from_strings(
            (const char *const *)labels->pdata);
        /* gtk_drop_down_new_from_strings copies labels; drop ours now. */
        g_ptr_array_unref(labels);
        GtkListItemFactory *factory = make_dropdown_factory();
        gtk_drop_down_set_factory(GTK_DROP_DOWN(dropdown), factory);
        g_object_unref(factory);
        if (selected >= values->len) {
            selected = 0;
        }
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), selected);
        ConfigCtx *ctx = g_new0(ConfigCtx, 1);
        ctx->panel = self;
        ctx->config_id = g_strdup(id);
        ctx->values = values;
        g_object_set_data_full(G_OBJECT(dropdown), "rh-cfg-ctx", ctx,
                               config_ctx_free);
        g_signal_connect(dropdown, "notify::selected",
                         G_CALLBACK(on_config_changed), ctx);
        gtk_widget_set_hexpand(dropdown, TRUE);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        const char *name = json_string(entry, "name");
        gtk_box_append(GTK_BOX(row),
                       make_label(name[0] != '\0' ? name : id, "rh-agent-note",
                                  FALSE, FALSE));
        gtk_box_append(GTK_BOX(row), dropdown);
        gtk_box_append(GTK_BOX(self->config_box), row);
    }
    self->config_updating = FALSE;
}

/* ---- public panel API ------------------------------------------------ */

void rh_agent_panel_handle_update(RhAgentPanel *self, JsonObject *update) {
    if (self == NULL || update == NULL) {
        return;
    }
    const char *kind = json_string(update, "sessionUpdate");
    if (g_strcmp0(kind, "user_message_chunk") == 0) {
        if (!self->history_replay || !json_object_has_member(update, "content")) {
            return;
        }
        JsonNode *content_node = json_object_get_member(update, "content");
        if (content_node == NULL || !JSON_NODE_HOLDS_OBJECT(content_node)) {
            return;
        }
        JsonObject *content = json_node_get_object(content_node);
        if (g_strcmp0(json_string(content, "type"), "text") != 0) {
            return;
        }
        stream_user_append(self, json_string(update, "messageId"),
                           json_string(content, "text"));
    } else if (g_strcmp0(kind, "agent_message_chunk") == 0 ||
        g_strcmp0(kind, "agent_thought_chunk") == 0) {
        gboolean thought = g_strcmp0(kind, "agent_thought_chunk") == 0;
        if (!json_object_has_member(update, "content")) {
            return;
        }
        JsonNode *content_node = json_object_get_member(update, "content");
        if (content_node == NULL || !JSON_NODE_HOLDS_OBJECT(content_node)) {
            return;
        }
        JsonObject *content = json_node_get_object(content_node);
        if (g_strcmp0(json_string(content, "type"), "text") != 0) {
            return; /* images/audio are not rendered inline yet */
        }
        const char *text = json_string(content, "text");
        const char *message_id = json_string(update, "messageId");
        stream_append(self, thought ? "thought" : "assistant", message_id,
                      thought ? "Thinking" : "Assistant", text);
    } else if (g_strcmp0(kind, "tool_call") == 0 ||
               g_strcmp0(kind, "tool_call_update") == 0) {
        tool_card_update(self, update);
    } else if (g_strcmp0(kind, "plan") == 0) {
        plan_card_update(self, update);
    } else if (g_strcmp0(kind, "session_info_update") == 0) {
        const char *title = json_string(update, "title");
        if (self->title_label != NULL) {
            if (title[0] != '\0') {
                char *text = g_strdup_printf("Agent · %s", title);
                gtk_label_set_text(GTK_LABEL(self->title_label), text);
                g_free(text);
            } else {
                gtk_label_set_text(GTK_LABEL(self->title_label), "Agent");
            }
        }
    } else if (g_strcmp0(kind, "config_option_update") == 0) {
        if (json_object_has_member(update, "configOptions")) {
            rh_agent_panel_set_config_options(
                self, json_object_get_member(update, "configOptions"));
        }
    } else if (g_strcmp0(kind, "available_commands_update") == 0) {
        if (self->hint_label != NULL &&
            json_object_has_member(update, "availableCommands")) {
            JsonNode *commands_node = json_object_get_member(
                update, "availableCommands");
            if (JSON_NODE_HOLDS_ARRAY(commands_node)) {
                GString *hint = g_string_new("Enter to send · Shift+Enter newline");
                JsonArray *commands = json_node_get_array(commands_node);
                guint shown = 0;
                guint n = json_array_get_length(commands);
                for (guint i = 0; i < n && shown < 6; i++) {
                    JsonNode *item = json_array_get_element(commands, i);
                    if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                        continue;
                    }
                    const char *name = json_string(json_node_get_object(item),
                                                   "name");
                    if (name[0] == '\0') {
                        continue;
                    }
                    g_string_append_printf(hint, " · /%s", name);
                    shown++;
                }
                gtk_label_set_text(GTK_LABEL(self->hint_label), hint->str);
                g_string_free(hint, TRUE);
            }
        }
    } else if (g_strcmp0(kind, "usage_update") == 0) {
        if (self->usage_label != NULL) {
            gint64 used = json_object_get_int_member_with_default(update, "used", 0);
            gint64 size = json_object_get_int_member_with_default(update, "size", 0);
            GString *text = g_string_new(NULL);
            if (size > 0) {
                g_string_append_printf(text, "Tokens: %" G_GINT64_FORMAT
                                       " / %" G_GINT64_FORMAT,
                                       used, size);
            } else {
                g_string_append_printf(text, "Tokens: %" G_GINT64_FORMAT,
                                       used);
            }
            if (json_object_has_member(update, "cost")) {
                JsonNode *cost_node = json_object_get_member(update, "cost");
                if (cost_node != NULL && JSON_NODE_HOLDS_OBJECT(cost_node)) {
                    JsonObject *cost = json_node_get_object(cost_node);
                    double amount = json_double(cost, "amount", 0.0);
                    const char *currency = json_string(cost, "currency");
                    g_string_append_printf(text, " · %s %.4f",
                                           currency[0] != '\0' ? currency : "$",
                                           amount);
                }
            }
            gtk_label_set_text(GTK_LABEL(self->usage_label), text->str);
            g_string_free(text, TRUE);
        }
    }
}

void rh_agent_panel_set_history_replay(RhAgentPanel *self, gboolean replaying) {
    if (self != NULL) {
        self->history_replay = replaying != FALSE;
    }
}

void rh_agent_panel_set_session_title(RhAgentPanel *self, const char *title) {
    if (self == NULL || self->title_label == NULL) {
        return;
    }
    if (title != NULL && title[0] != '\0') {
        char *text = g_strdup_printf("Agent · %s", title);
        gtk_label_set_text(GTK_LABEL(self->title_label), text);
        g_free(text);
    } else {
        gtk_label_set_text(GTK_LABEL(self->title_label), "Agent");
    }
}

void rh_agent_panel_clear(RhAgentPanel *self) {
    if (self == NULL) {
        return;
    }
    g_hash_table_remove_all(self->message_labels);
    g_hash_table_remove_all(self->tool_cards);
    g_hash_table_remove_all(self->permissions);
    self->history_replay = FALSE;
    self->auto_scroll = TRUE;
    if (self->transcript_box != NULL) {
        clear_container(self->transcript_box);
    }
    if (self->scroll != NULL) {
        self->programmatic_scroll = TRUE;
        GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
            GTK_SCROLLED_WINDOW(self->scroll));
        if (adj != NULL) {
            gtk_adjustment_set_value(adj, 0.0);
        }
        self->programmatic_scroll = FALSE;
    }
    if (self->title_label != NULL) {
        gtk_label_set_text(GTK_LABEL(self->title_label), "Agent");
    }
    if (self->usage_label != NULL) {
        gtk_label_set_text(GTK_LABEL(self->usage_label), "");
    }
    if (self->hint_label != NULL) {
        gtk_label_set_text(GTK_LABEL(self->hint_label),
                           "Enter to send · Shift+Enter newline");
    }
}

void rh_agent_panel_set_status(RhAgentPanel *self, const char *status,
                               gboolean ready) {
    if (self == NULL || self->status_label == NULL) {
        return;
    }
    gtk_label_set_text(GTK_LABEL(self->status_label),
                       status != NULL ? status : "");
    if (ready) {
        gtk_widget_remove_css_class(self->status_label, "rh-agent-error");
    } else {
        gtk_widget_add_css_class(self->status_label, "rh-agent-note");
    }
}

void rh_agent_panel_add_user_message(RhAgentPanel *self, const char *text,
                                     gboolean attached_file) {
    if (self == NULL || self->transcript_box == NULL) {
        return;
    }
    GtkWidget *bubble = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(bubble, "rh-agent-user");
    gtk_box_append(GTK_BOX(bubble),
                   make_label("You", "rh-agent-role", FALSE, FALSE));
    GtkWidget *content = make_label(text != NULL ? text : "", "rh-agent-text",
                                    TRUE, TRUE);
    gtk_box_append(GTK_BOX(bubble), content);
    if (attached_file) {
        gtk_box_append(GTK_BOX(bubble),
                       make_label("context attached", "rh-agent-note",
                                  FALSE, FALSE));
    }
    gtk_box_append(GTK_BOX(self->transcript_box), bubble);
    self->auto_scroll = TRUE;
    /* Start a fresh assistant/thought bubble for the next turn. */
    g_hash_table_remove(self->message_labels, "assistant:current");
    g_hash_table_remove(self->message_labels, "thought:current");
    schedule_scroll(self);
}

void rh_agent_panel_add_note(RhAgentPanel *self, const char *text,
                             gboolean error) {
    if (self == NULL || self->transcript_box == NULL || text == NULL ||
        text[0] == '\0') {
        return;
    }
    GtkWidget *label = make_label(text, error ? "rh-agent-error" : "rh-agent-note",
                                  TRUE, TRUE);
    gtk_box_append(GTK_BOX(self->transcript_box), label);
    schedule_scroll(self);
}

void rh_agent_panel_set_prompt_running(RhAgentPanel *self, gboolean running) {
    if (self == NULL) {
        return;
    }
    self->prompt_running = running;
    if (self->send_button != NULL) {
        gtk_widget_set_sensitive(self->send_button, !running);
    }
    if (self->cancel_button != NULL) {
        gtk_widget_set_sensitive(self->cancel_button, running);
    }
}

void rh_agent_panel_prompt_finished(RhAgentPanel *self, JsonObject *data) {
    if (self == NULL) {
        return;
    }
    if (data != NULL) {
        gboolean ok = FALSE;
        if (json_object_has_member(data, "ok")) {
            JsonNode *ok_node = json_object_get_member(data, "ok");
            if (ok_node != NULL && JSON_NODE_HOLDS_VALUE(ok_node) &&
                json_node_get_value_type(ok_node) == G_TYPE_BOOLEAN) {
                ok = json_node_get_boolean(ok_node);
            }
        }
        if (!ok) {
            const char *error = json_string(data, "error");
            char *text = g_strdup_printf("Agent error: %s",
                                         error[0] != '\0' ? error : "unknown error");
            rh_agent_panel_add_note(self, text, TRUE);
            g_free(text);
        } else {
            const char *reason = json_string(data, "stop_reason");
            if (g_strcmp0(reason, "cancelled") == 0) {
                rh_agent_panel_add_note(self, "Prompt cancelled", FALSE);
            }
        }
    }
    rh_agent_panel_set_prompt_running(self, FALSE);
}

/* ---- user input handling --------------------------------------------- */

static void panel_submit(RhAgentPanel *self) {
    if (self == NULL || self->input_buffer == NULL || self->prompt_running) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->input_buffer, &start, &end);
    char *raw = gtk_text_buffer_get_text(self->input_buffer, &start, &end, FALSE);
    char *text = g_strstrip(g_strdup(raw));
    g_free(raw);
    if (text[0] == '\0') {
        g_free(text);
        return;
    }
    gboolean attach = self->attach_check != NULL &&
        gtk_check_button_get_active(GTK_CHECK_BUTTON(self->attach_check));
    self->history_replay = FALSE;
    rh_agent_panel_add_user_message(self, text, attach);
    gtk_text_buffer_set_text(self->input_buffer, "", 0);
    rh_agent_panel_set_prompt_running(self, TRUE);
    if (self->callbacks.send != NULL) {
        self->callbacks.send(text, attach, self->user_data);
    }
    g_free(text);
}

static void on_send_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    panel_submit(user_data);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhAgentPanel *self = user_data;
    if (self->callbacks.cancel != NULL) {
        self->callbacks.cancel(self->user_data);
    }
}

static void on_new_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhAgentPanel *self = user_data;
    if (self->callbacks.new_session != NULL) {
        self->callbacks.new_session(self->user_data);
    }
}

static void on_sessions_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhAgentPanel *self = user_data;
    if (self->callbacks.sessions != NULL) {
        self->callbacks.sessions(self->user_data);
    }
}

static gboolean on_input_key(GtkEventControllerKey *controller, guint keyval,
                             guint keycode, GdkModifierType state,
                             gpointer user_data) {
    (void)controller;
    (void)keycode;
    if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
        (state & GDK_SHIFT_MASK) == 0) {
        panel_submit(user_data);
        return TRUE;
    }
    return FALSE;
}

/* ---- construction / destruction -------------------------------------- */

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhAgentPanel *self = user_data;
    if (self->scroll_source != 0) {
        g_source_remove(self->scroll_source);
        self->scroll_source = 0;
    }
    if (self->message_labels != NULL) {
        g_hash_table_remove_all(self->message_labels);
    }
    if (self->tool_cards != NULL) {
        g_hash_table_remove_all(self->tool_cards);
    }
    if (self->permissions != NULL) {
        g_hash_table_remove_all(self->permissions);
    }
    self->root = NULL;
    self->title_label = NULL;
    self->status_label = NULL;
    self->config_button = NULL;
    self->config_box = NULL;
    self->sessions_button = NULL;
    self->usage_label = NULL;
    self->scroll = NULL;
    self->transcript_box = NULL;
    self->input_view = NULL;
    self->input_buffer = NULL;
    self->hint_label = NULL;
    self->attach_check = NULL;
    self->send_button = NULL;
    self->cancel_button = NULL;
    self->new_button = NULL;
}

RhAgentPanel *rh_agent_panel_new(const RhAgentPanelCallbacks *callbacks,
                                 gpointer user_data) {
    RhAgentPanel *self = g_new0(RhAgentPanel, 1);
    if (callbacks != NULL) {
        self->callbacks = *callbacks;
    }
    self->user_data = user_data;
    self->message_labels = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                 g_free, NULL);
    self->tool_cards = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             g_free);
    self->permissions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                              permission_card_free);
    self->auto_scroll = TRUE;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(self->root, "rh-agent");
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);

    /* Header: title + status, then session/config/new-chat controls + usage. */
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(header, "rh-agent-header");
    gtk_widget_set_margin_top(header, 5);
    gtk_widget_set_margin_bottom(header, 5);
    gtk_widget_set_margin_start(header, 8);
    gtk_widget_set_margin_end(header, 8);
    GtkWidget *title_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->title_label = make_label("Agent", "rh-agent-title", FALSE, FALSE);
    gtk_label_set_ellipsize(GTK_LABEL(self->title_label),
                            PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(self->title_label, TRUE);
    self->status_label = make_label("not started", "rh-agent-note", FALSE, FALSE);
    gtk_label_set_ellipsize(GTK_LABEL(self->status_label),
                            PANGO_ELLIPSIZE_END);
    GtkWidget *controls_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_widget_set_halign(controls_row, GTK_ALIGN_END);
    self->sessions_button = gtk_button_new_with_label("Sessions");
    gtk_widget_add_css_class(self->sessions_button, "rh-agent-small-button");
    gtk_widget_set_tooltip_text(self->sessions_button,
                                "Resume a previous OpenCode session");
    g_signal_connect(self->sessions_button, "clicked",
                     G_CALLBACK(on_sessions_clicked), self);
    self->config_button = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(self->config_button), "Config");
    gtk_widget_add_css_class(self->config_button, "rh-agent-small-button");
    gtk_widget_set_tooltip_text(self->config_button,
                                "Model, effort and session mode");
    GtkWidget *popover = gtk_popover_new();
    GtkWidget *config_wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(config_wrap, 260, -1);
    gtk_widget_set_margin_top(config_wrap, 8);
    gtk_widget_set_margin_bottom(config_wrap, 8);
    gtk_widget_set_margin_start(config_wrap, 8);
    gtk_widget_set_margin_end(config_wrap, 8);
    gtk_box_append(GTK_BOX(config_wrap),
                   make_label("Session settings", "rh-agent-title", FALSE,
                              FALSE));
    self->config_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_box_append(GTK_BOX(config_wrap), self->config_box);
    gtk_popover_set_child(GTK_POPOVER(popover), config_wrap);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(self->config_button),
                                popover);
    self->new_button = gtk_button_new_with_label("New Chat");
    gtk_widget_add_css_class(self->new_button, "rh-agent-small-button");
    g_signal_connect(self->new_button, "clicked",
                     G_CALLBACK(on_new_clicked), self);
    gtk_box_append(GTK_BOX(title_row), self->title_label);
    gtk_box_append(GTK_BOX(title_row), self->status_label);
    gtk_box_append(GTK_BOX(header), title_row);
    gtk_box_append(GTK_BOX(controls_row), self->sessions_button);
    gtk_box_append(GTK_BOX(controls_row), self->config_button);
    gtk_box_append(GTK_BOX(controls_row), self->new_button);
    gtk_box_append(GTK_BOX(header), controls_row);
    self->usage_label = make_label("", "rh-agent-usage", TRUE, FALSE);
    gtk_box_append(GTK_BOX(header), self->usage_label);
    gtk_box_append(GTK_BOX(self->root), header);

    /* Transcript. */
    self->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(self->scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(self->scroll, TRUE);
    gtk_widget_add_css_class(self->scroll, "rh-agent-scroll");
    self->transcript_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(self->transcript_box, "rh-agent-transcript");
    gtk_widget_set_margin_top(self->transcript_box, 6);
    gtk_widget_set_margin_bottom(self->transcript_box, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->scroll),
                                  self->transcript_box);
    gtk_box_append(GTK_BOX(self->root), self->scroll);
    {
        GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(
            GTK_SCROLLED_WINDOW(self->scroll));
        g_signal_connect(vadj, "value-changed",
                         G_CALLBACK(on_scroll_vadj_changed), self);
    }

    /* Input area. */
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(footer, 5);
    gtk_widget_set_margin_bottom(footer, 6);
    gtk_widget_set_margin_start(footer, 6);
    gtk_widget_set_margin_end(footer, 6);
    self->hint_label = make_label("Enter to send · Shift+Enter newline",
                                  "rh-agent-note", TRUE, FALSE);
    gtk_label_set_max_width_chars(GTK_LABEL(self->hint_label), 28);
    gtk_box_append(GTK_BOX(footer), self->hint_label);

    GtkWidget *input_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(input_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(input_scroll, -1, 64);
    gtk_widget_add_css_class(input_scroll, "rh-agent-input-frame");
    self->input_view = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(self->input_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(self->input_view), FALSE);
    gtk_widget_add_css_class(self->input_view, "rh-agent-input");
    self->input_buffer = gtk_text_view_get_buffer(
        GTK_TEXT_VIEW(self->input_view));
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_input_key), self);
    gtk_widget_add_controller(self->input_view, keys);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(input_scroll),
                                  self->input_view);
    gtk_box_append(GTK_BOX(footer), input_scroll);

    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    self->attach_check = gtk_check_button_new_with_label("Attach context");
    gtk_widget_set_tooltip_text(self->attach_check,
                                "Attach the active file and selected text as context");
    gtk_widget_set_hexpand(self->attach_check, TRUE);
    self->cancel_button = gtk_button_new_with_label("Stop");
    gtk_widget_set_sensitive(self->cancel_button, FALSE);
    g_signal_connect(self->cancel_button, "clicked",
                     G_CALLBACK(on_cancel_clicked), self);
    self->send_button = gtk_button_new_with_label("Send");
    gtk_widget_add_css_class(self->send_button, "suggested-action");
    g_signal_connect(self->send_button, "clicked",
                     G_CALLBACK(on_send_clicked), self);
    gtk_box_append(GTK_BOX(controls), self->attach_check);
    gtk_box_append(GTK_BOX(controls), self->cancel_button);
    gtk_box_append(GTK_BOX(controls), self->send_button);
    gtk_box_append(GTK_BOX(footer), controls);
    gtk_box_append(GTK_BOX(self->root), footer);
    return self;
}

void rh_agent_panel_free(RhAgentPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    if (self->message_labels != NULL) {
        g_hash_table_destroy(self->message_labels);
    }
    if (self->tool_cards != NULL) {
        g_hash_table_destroy(self->tool_cards);
    }
    if (self->permissions != NULL) {
        g_hash_table_destroy(self->permissions);
    }
    g_free(self);
}

GtkWidget *rh_agent_panel_get_widget(RhAgentPanel *self) {
    return self != NULL ? self->root : NULL;
}
