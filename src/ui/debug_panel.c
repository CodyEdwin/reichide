/*
 * reichide/ui/debug_panel.c — debugger control/stack/variables panel.
 */
#include "reichide/ui/debug_panel.h"

#include <string.h>

struct _RhDebugPanel {
    RhDebugCommandFunc command_cb;
    RhDebugEvalFunc eval_cb;
    RhDebugFrameFunc frame_cb;
    RhDebugBreakpointFunc remove_bp_cb;
    gpointer user_data;
    GtkWidget *root;
    GtkWidget *status;
    GtkWidget *stack_list;
    GtkWidget *vars_list;
    GtkWidget *break_list;
    GtkWidget *eval_entry;
    GtkWidget *eval_result;
    int selected_frame;
};

static void clear_list(GtkWidget *list) {
    if (list == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(list);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(list), child);
        child = next;
    }
}

static void on_command_clicked(GtkButton *button, gpointer user_data) {
    RhDebugPanel *self = user_data;
    const char *command = g_object_get_data(G_OBJECT(button), "rh-debug-cmd");
    if (self != NULL && command != NULL && self->command_cb != NULL) {
        self->command_cb(command, self->user_data);
    }
}

static GtkWidget *command_button(RhDebugPanel *self, const char *label,
                                 const char *command) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "rh-debug-button");
    g_object_set_data(G_OBJECT(button), "rh-debug-cmd", (gpointer)command);
    g_signal_connect(button, "clicked", G_CALLBACK(on_command_clicked), self);
    return button;
}

static GtkWidget *scrolled_list(GtkWidget **out_list) {
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list),
                                    GTK_SELECTION_SINGLE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    *out_list = list;
    return scroll;
}

static void on_stack_row_selected(GtkListBox *list, GtkListBoxRow *row,
                                  gpointer user_data) {
    (void)list;
    RhDebugPanel *self = user_data;
    if (row == NULL || self == NULL) {
        return;
    }
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row),
                                                  "rh-frame-index"));
    self->selected_frame = index;
    if (self->frame_cb != NULL) {
        self->frame_cb(index, self->user_data);
    }
}

static void on_eval_activate(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhDebugPanel *self = user_data;
    if (self == NULL || self->eval_entry == NULL || self->eval_cb == NULL) {
        return;
    }
    const char *expr = gtk_editable_get_text(GTK_EDITABLE(self->eval_entry));
    if (expr != NULL && expr[0] != '\0') {
        self->eval_cb(expr, self->selected_frame, self->user_data);
    }
}

static void on_remove_bp_clicked(GtkButton *button, gpointer user_data) {
    RhDebugPanel *self = user_data;
    long id = (long)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),
                                                      "rh-bp-id"));
    if (self != NULL && id > 0 && self->remove_bp_cb != NULL) {
        self->remove_bp_cb(id, self->user_data);
    }
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhDebugPanel *self = user_data;
    self->root = NULL;
    self->status = NULL;
    self->stack_list = NULL;
    self->vars_list = NULL;
    self->break_list = NULL;
    self->eval_entry = NULL;
    self->eval_result = NULL;
}

RhDebugPanel *rh_debug_panel_new(RhDebugCommandFunc command_cb,
                                 RhDebugEvalFunc eval_cb,
                                 RhDebugFrameFunc frame_cb,
                                 RhDebugBreakpointFunc remove_bp_cb,
                                 gpointer user_data) {
    RhDebugPanel *self = g_new0(RhDebugPanel, 1);
    self->command_cb = command_cb;
    self->eval_cb = eval_cb;
    self->frame_cb = frame_cb;
    self->remove_bp_cb = remove_bp_cb;
    self->user_data = user_data;
    self->selected_frame = 0;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(self->root, 4);
    gtk_widget_set_margin_bottom(self->root, 4);
    gtk_widget_set_margin_start(self->root, 6);
    gtk_widget_set_margin_end(self->root, 6);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);

    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *toolbar_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(toolbar_scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(toolbar_scroll), toolbar);
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Resume", "resume"));
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Suspend", "suspend"));
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Step Over", "step_over"));
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Step Into", "step_into"));
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Step Out", "step_out"));
    gtk_box_append(GTK_BOX(toolbar),
                   command_button(self, "Stop", "stop"));
    self->status = gtk_label_new("No debug session");
    gtk_label_set_xalign(GTK_LABEL(self->status), 0.0f);
    gtk_widget_set_hexpand(self->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(self->status), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(toolbar), self->status);
    gtk_box_append(GTK_BOX(self->root), toolbar_scroll);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *stack_title = gtk_label_new("Call Stack");
    gtk_label_set_xalign(GTK_LABEL(stack_title), 0.0f);
    gtk_widget_add_css_class(stack_title, "dim-label");
    gtk_box_append(GTK_BOX(left), stack_title);
    gtk_box_append(GTK_BOX(left), scrolled_list(&self->stack_list));
    g_signal_connect(self->stack_list, "row-selected",
                     G_CALLBACK(on_stack_row_selected), self);
    GtkWidget *bp_title = gtk_label_new("Breakpoints");
    gtk_label_set_xalign(GTK_LABEL(bp_title), 0.0f);
    gtk_widget_add_css_class(bp_title, "dim-label");
    gtk_box_append(GTK_BOX(left), bp_title);
    GtkWidget *bp_scroll = scrolled_list(&self->break_list);
    gtk_widget_set_size_request(bp_scroll, -1, 80);
    gtk_box_append(GTK_BOX(left), bp_scroll);
    gtk_paned_set_start_child(GTK_PANED(paned), left);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);

    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *vars_title = gtk_label_new("Variables");
    gtk_label_set_xalign(GTK_LABEL(vars_title), 0.0f);
    gtk_widget_add_css_class(vars_title, "dim-label");
    gtk_box_append(GTK_BOX(right), vars_title);
    gtk_box_append(GTK_BOX(right), scrolled_list(&self->vars_list));
    GtkWidget *eval_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    self->eval_entry = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(self->eval_entry), 10);
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->eval_entry),
                                   "Evaluate expression (var, this.field, literal)");
    gtk_widget_set_hexpand(self->eval_entry, TRUE);
    g_signal_connect(self->eval_entry, "activate",
                     G_CALLBACK(on_eval_activate), self);
    gtk_box_append(GTK_BOX(eval_row), self->eval_entry);
    GtkWidget *eval_button = gtk_button_new_with_label("Evaluate");
    g_signal_connect(eval_button, "clicked", G_CALLBACK(on_eval_activate),
                     self);
    gtk_box_append(GTK_BOX(eval_row), eval_button);
    gtk_box_append(GTK_BOX(right), eval_row);
    self->eval_result = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(self->eval_result), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->eval_result), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(self->eval_result, "rh-debug-eval");
    gtk_box_append(GTK_BOX(right), self->eval_result);
    gtk_paned_set_end_child(GTK_PANED(paned), right);
    gtk_paned_set_position(GTK_PANED(paned), 360);
    gtk_box_append(GTK_BOX(self->root), paned);
    return self;
}

void rh_debug_panel_free(RhDebugPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    g_free(self);
}

GtkWidget *rh_debug_panel_get_widget(RhDebugPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_debug_panel_set_status(RhDebugPanel *self, const char *text) {
    if (self != NULL && self->status != NULL) {
        gtk_label_set_text(GTK_LABEL(self->status),
                           text != NULL ? text : "");
    }
}

void rh_debug_panel_append_output(RhDebugPanel *self, const char *line) {
    (void)self;
    (void)line;
}

void rh_debug_panel_set_variables(RhDebugPanel *self, JsonNode *variables) {
    if (self == NULL || self->vars_list == NULL) {
        return;
    }
    clear_list(self->vars_list);
    if (variables == NULL || !JSON_NODE_HOLDS_ARRAY(variables)) {
        return;
    }
    JsonArray *arr = json_node_get_array(variables);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(arr, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        const char *name = json_object_get_string_member_with_default(
            obj, "name", "?");
        const char *type = json_object_get_string_member_with_default(
            obj, "type", "");
        const char *value = json_object_get_string_member_with_default(
            obj, "value", "");
        char *text = g_strdup_printf("%s = %s  (%s)", name, value, type);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *label = gtk_label_new(text);
        g_free(text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(label, 4);
        gtk_widget_set_margin_end(label, 4);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        gtk_list_box_append(GTK_LIST_BOX(self->vars_list), row);
    }
}

void rh_debug_panel_set_suspended(RhDebugPanel *self, const char *summary,
                                  JsonNode *stack, JsonNode *variables) {
    if (self == NULL) {
        return;
    }
    self->selected_frame = 0;
    rh_debug_panel_set_status(self, summary);
    if (self->stack_list != NULL) {
        clear_list(self->stack_list);
        if (stack != NULL && JSON_NODE_HOLDS_ARRAY(stack)) {
            JsonArray *arr = json_node_get_array(stack);
            guint n = json_array_get_length(arr);
            for (guint i = 0; i < n; i++) {
                JsonNode *node = json_array_get_element(arr, i);
                if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                    continue;
                }
                JsonObject *obj = json_node_get_object(node);
                const char *cls = json_object_get_string_member_with_default(
                    obj, "class_name", "");
                const char *method = json_object_get_string_member_with_default(
                    obj, "method", "");
                int line = (int)json_object_get_int_member_with_default(
                    obj, "line", 0);
                char *text = g_strdup_printf("#%u %s.%s :%d", i, cls, method,
                                             line);
                GtkWidget *row = gtk_list_box_row_new();
                GtkWidget *label = gtk_label_new(text);
                g_free(text);
                gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
                gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
                gtk_widget_set_margin_start(label, 4);
                gtk_widget_set_margin_end(label, 4);
                gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
                g_object_set_data(G_OBJECT(row), "rh-frame-index",
                                  GINT_TO_POINTER((int)i));
                gtk_list_box_append(GTK_LIST_BOX(self->stack_list), row);
            }
        }
    }
    rh_debug_panel_set_variables(self, variables);
}

void rh_debug_panel_set_breakpoints(RhDebugPanel *self, JsonNode *breakpoints) {
    if (self == NULL || self->break_list == NULL) {
        return;
    }
    clear_list(self->break_list);
    if (breakpoints == NULL || !JSON_NODE_HOLDS_ARRAY(breakpoints)) {
        return;
    }
    JsonArray *arr = json_node_get_array(breakpoints);
    guint n = json_array_get_length(arr);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(arr, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        const char *cls = json_object_get_string_member_with_default(
            obj, "class_name", "");
        int line = (int)json_object_get_int_member_with_default(obj, "line", 0);
        long id = (long)json_object_get_int_member_with_default(obj, "id", 0);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        char *text = g_strdup_printf("%s:%d", cls, line);
        GtkWidget *label = gtk_label_new(text);
        g_free(text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(box), label);
        GtkWidget *remove = gtk_button_new_with_label("×");
        gtk_widget_add_css_class(remove, "rh-debug-button");
        g_object_set_data(G_OBJECT(remove), "rh-bp-id",
                          GINT_TO_POINTER((int)id));
        g_signal_connect(remove, "clicked",
                         G_CALLBACK(on_remove_bp_clicked), self);
        gtk_box_append(GTK_BOX(box), remove);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(GTK_LIST_BOX(self->break_list), row);
    }
}

void rh_debug_panel_set_evaluation(RhDebugPanel *self, const char *text) {
    if (self != NULL && self->eval_result != NULL) {
        gtk_label_set_text(GTK_LABEL(self->eval_result),
                           text != NULL ? text : "");
    }
}

void rh_debug_panel_clear_session(RhDebugPanel *self, const char *status) {
    if (self == NULL) {
        return;
    }
    clear_list(self->stack_list);
    clear_list(self->vars_list);
    rh_debug_panel_set_evaluation(self, "");
    rh_debug_panel_set_status(self, status);
}
