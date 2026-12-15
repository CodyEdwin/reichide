/*
 * reichide/ui/app.c — main window, actions, tabs, engine wiring.
 *
 * Layout:
 *   GtkApplicationWindow
 *     GtkBox vertical
 *       GtkPopoverMenuBar (File/Edit/View/Gradle/Help)
 *       GtkPaned horizontal
 *         sidebar: project tree (scrolled)
 *         GtkPaned vertical
 *           editor_stack: placeholder or GtkNotebook of RhEditor tabs
 *           output panel: build/agent text console
 *       status bar: workspace | Ln/Col | engine state
 *
 * Ownership:
 *   - RhEditorTab owns its page widget and RhEditor; tabs are stored in
 *     self->tabs and destroyed by destroy_tab()/app shutdown.
 *   - The engine is created lazily; pending callbacks use the app pointer,
 *     which lives until g_application_run returns.
 */
#include "reichide/ui/app.h"

#include "reichide/core/settings.h"
#include "reichide/core/util.h"
#include "reichide/core/workspace.h"
#include "reichide/engine/engine.h"
#include "reichide/ui/editor.h"
#include "reichide/ui/project_tree.h"
#include "reichide/ui/settings_dialog.h"
#include "reichide/ui/theme.h"

#include <json-glib/json-glib.h>
#include <string.h>

typedef struct {
    RhApp *app;
    RhEditor *editor;
    GtkWidget *page;
    GtkWidget *tab_box;
    GtkLabel *label;
    gboolean close_after_save;
} RhEditorTab;

struct _RhApp {
    GtkApplication *gtk_app;
    GtkWindow *window;
    gboolean smoke;

    RhSettings *settings;
    RhProjectTree *project_tree;
    char *workspace;

    GtkWidget *main_paned;
    GtkWidget *sidebar;
    GtkWidget *editor_stack;
    GtkWidget *notebook;
    GtkWidget *empty_label;
    GtkWidget *output_panel;
    GtkWidget *output_view;
    GtkTextBuffer *output_buffer;
    GtkWidget *status_workspace;
    GtkWidget *status_cursor;
    GtkWidget *status_engine;

    GPtrArray *tabs; /* RhEditorTab* */
    RhEngine *engine;
    gboolean engine_started;
    gboolean syncing;
    GString *build_log_display; /* reserved for future paging */
    GPtrArray *initial_paths; /* char* CLI paths opened on activate */
};

static void update_window_title(RhApp *self);
static void update_status(RhApp *self);
static void open_file(RhApp *self, const char *path);
static void set_workspace(RhApp *self, const char *path);
static void show_settings(RhApp *self);
static void start_gradle_sync(RhApp *self);
static void start_gradle_task(RhApp *self, const char *task_text);
static void save_editor(RhApp *self, RhEditor *editor);
static void save_editor_as(RhApp *self, RhEditor *editor);
static void destroy_tab(RhApp *self, RhEditorTab *tab, gboolean free_editor);
static RhEditorTab *tab_for_editor(RhApp *self, RhEditor *editor);
static RhEditorTab *active_tab(RhApp *self);
static void update_empty_state(RhApp *self);

/* ---- output console --------------------------------------------------- */

static void append_output(RhApp *self, const char *text) {
    if (self->output_buffer == NULL) {
        return;
    }
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(self->output_buffer, &end);
    if (gtk_text_buffer_get_char_count(self->output_buffer) > 0) {
        gtk_text_buffer_insert(self->output_buffer, &end, "\n", -1);
        gtk_text_buffer_get_end_iter(self->output_buffer, &end);
    }
    gtk_text_buffer_insert(self->output_buffer, &end, text != NULL ? text : "", -1);
    gtk_text_buffer_get_end_iter(self->output_buffer, &end);
    GtkTextMark *mark = gtk_text_buffer_get_mark(self->output_buffer, "rh-end");
    if (mark == NULL) {
        mark = gtk_text_buffer_create_mark(self->output_buffer, "rh-end", &end, FALSE);
    } else {
        gtk_text_buffer_move_mark(self->output_buffer, mark, &end);
    }
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(self->output_view), mark);
}

/* ---- engine ----------------------------------------------------------- */

static const char *engine_state_text(RhApp *self) {
    if (self->engine == NULL || !rh_engine_is_running(self->engine)) {
        return "Engine: stopped";
    }
    return "Engine: ready";
}

static void on_engine_event(RhEngine *engine, const char *event,
                                  JsonNode *data, gpointer user_data) {
    (void)engine;
    RhApp *self = user_data;
    JsonObject *obj = (data != NULL && JSON_NODE_HOLDS_OBJECT(data))
                          ? json_node_get_object(data)
                          : NULL;
    if (g_strcmp0(event, "gradle.build.started") == 0) {
        const char *ws = obj != NULL ? json_object_get_string_member_with_default(
                                           obj, "workspace", "") : "";
        GString *msg = g_string_new("==> Gradle build started (");
        g_string_append(msg, ws);
        g_string_append(msg, ")");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
    } else if (g_strcmp0(event, "gradle.output") == 0 && obj != NULL) {
        const char *stream = json_object_get_string_member_with_default(
            obj, "stream", "stdout");
        const char *line = json_object_get_string_member_with_default(
            obj, "line", "");
        GString *out = g_string_new(NULL);
        if (g_strcmp0(stream, "stderr") == 0) {
            g_string_append(out, "[stderr] ");
        }
        g_string_append(out, line);
        append_output(self, out->str);
        g_string_free(out, TRUE);
    } else if (g_strcmp0(event, "gradle.build.finished") == 0 && obj != NULL) {
        gboolean success = json_object_get_boolean_member_with_default(
            obj, "success", FALSE);
        gboolean cancelled = json_object_get_boolean_member_with_default(
            obj, "cancelled", FALSE);
        const char *message = json_object_get_string_member_with_default(
            obj, "message", "");
        if (cancelled) {
            append_output(self, "==> Gradle build cancelled");
        } else if (success) {
            append_output(self, "==> Gradle build finished successfully");
        } else {
            GString *out = g_string_new("==> Gradle build FAILED");
            if (message[0] != '\0') {
                g_string_append(out, ": ");
                g_string_append(out, message);
            }
            append_output(self, out->str);
            g_string_free(out, TRUE);
        }
        update_status(self);
    } else if (g_strcmp0(event, "engine.exited") == 0) {
        append_output(self, "==> Engine process exited");
        self->engine_started = FALSE;
        update_status(self);
    }
}

static gboolean ensure_engine(RhApp *self) {
    if (self->engine == NULL) {
        self->engine = rh_engine_new(on_engine_event, self);
    }
    if (!rh_engine_is_running(self->engine)) {
        GError *error = NULL;
        if (!rh_engine_start(self->engine, &error)) {
            GString *msg = g_string_new("Cannot start engine: ");
            g_string_append(msg, error != NULL ? error->message : "unknown error");
            append_output(self, msg->str);
            g_string_free(msg, TRUE);
            g_clear_error(&error);
            update_status(self);
            return FALSE;
        }
        self->engine_started = TRUE;
    }
    update_status(self);
    return TRUE;
}

static JsonObject *build_gradle_params(RhApp *self) {
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "workspace",
                                  self->workspace != NULL ? self->workspace : "");
    json_object_set_string_member(
        params, "gradle_home", rh_settings_get_gradle_home(self->settings));
    json_object_set_string_member(
        params, "java_home", rh_settings_get_java_home(self->settings));
    json_object_set_boolean_member(
        params, "offline", rh_settings_get_gradle_offline(self->settings));
    json_object_set_string_member(
        params, "jvm_args", rh_settings_get_gradle_jvm_args(self->settings));
    return params;
}

static void on_engine_response_error(RhApp *self, const char *what,
                                     const char *error_message) {
    GString *msg = g_string_new("==> ");
    g_string_append(msg, what);
    g_string_append(msg, " failed: ");
    g_string_append(msg, error_message != NULL ? error_message : "unknown error");
    append_output(self, msg->str);
    g_string_free(msg, TRUE);
    update_status(self);
}

static void on_sync_response(RhEngine *engine, gboolean ok, JsonNode *result,
                             const char *error_message, gpointer user_data) {
    (void)engine;
    RhApp *self = user_data;
    self->syncing = FALSE;
    if (!ok) {
        on_engine_response_error(self, "Gradle sync", error_message);
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
        on_engine_response_error(self, "Gradle sync", "malformed result");
        return;
    }
    JsonObject *obj = json_node_get_object(result);
    JsonObject *project = json_object_has_member(obj, "project")
        ? json_object_get_object_member(obj, "project") : NULL;
    JsonObject *gradle = json_object_has_member(obj, "gradle")
        ? json_object_get_object_member(obj, "gradle") : NULL;
    const char *name = project != NULL
        ? json_object_get_string_member_with_default(project, "name", "?") : "?";
    const char *version = gradle != NULL
        ? json_object_get_string_member_with_default(gradle, "version", "?") : "?";
    gint64 task_count = 0;
    if (project != NULL && json_object_has_member(project, "tasks")) {
        JsonNode *tasks_node = json_object_get_member(project, "tasks");
        if (JSON_NODE_HOLDS_ARRAY(tasks_node)) {
            task_count = json_array_get_length(json_node_get_array(tasks_node));
        }
    }
    GString *msg = g_string_new("==> Gradle sync complete: ");
    g_string_append_printf(msg, "%s (Gradle %s, %" G_GINT64_FORMAT " tasks)",
                           name, version, task_count);
    append_output(self, msg->str);
    g_string_free(msg, TRUE);
    update_status(self);
}

static void on_run_response(RhEngine *engine, gboolean ok, JsonNode *result,
                            const char *error_message, gpointer user_data) {
    (void)engine;
    (void)result;
    RhApp *self = user_data;
    if (!ok) {
        on_engine_response_error(self, "Gradle run", error_message);
    }
}

static void start_gradle_sync(RhApp *self) {
    if (self->workspace == NULL) {
        append_output(self, "==> Open a folder before syncing Gradle");
        return;
    }
    if (!ensure_engine(self)) {
        return;
    }
    JsonObject *params = build_gradle_params(self);
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    GError *error = NULL;
    self->syncing = TRUE;
    gboolean ok = rh_engine_call(self->engine, "gradle.sync", node,
                                 on_sync_response, self, &error) != 0;
    json_node_free(node);
    if (!ok) {
        self->syncing = FALSE;
        on_engine_response_error(self, "Gradle sync",
                                 error != NULL ? error->message : "engine call failed");
    } else {
        append_output(self, "==> Syncing Gradle project…");
    }
    g_clear_error(&error);
    update_status(self);
}

static void start_gradle_task(RhApp *self, const char *task_text) {
    if (self->workspace == NULL) {
        append_output(self, "==> Open a folder before running Gradle");
        return;
    }
    if (task_text == NULL || task_text[0] == '\0') {
        return;
    }
    if (!ensure_engine(self)) {
        return;
    }
    JsonObject *params = build_gradle_params(self);
    JsonArray *tasks = json_array_new();
    /* Split on whitespace: task names/args in one simple entry; extra CLI
     * flags belong in Gradle arguments, but accepting multiple task names is
     * convenient. */
    char **parts = g_strsplit_set(task_text, " \t", -1);
    for (int i = 0; parts[i] != NULL; i++) {
        const char *p = parts[i];
        if (p[0] == '\0') {
            continue;
        }
        JsonNode *item = json_node_new(JSON_NODE_VALUE);
        json_node_set_string(item, p);
        json_array_add_element(tasks, item);
    }
    g_strfreev(parts);
    if (json_array_get_length(tasks) == 0) {
        json_array_unref(tasks);
        json_object_unref(params);
        return;
    }
    JsonNode *tasks_node = json_node_alloc();
    json_node_init_array(tasks_node, tasks);
    json_array_unref(tasks);
    json_object_set_member(params, "tasks", json_node_copy(tasks_node));

    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    json_node_free(tasks_node);

    GError *error = NULL;
    gboolean ok = rh_engine_call(self->engine, "gradle.run", node,
                                 on_run_response, self, &error) != 0;
    json_node_free(node);
    if (!ok) {
        on_engine_response_error(self, "Gradle run",
                                 error != NULL ? error->message : "engine call failed");
    }
    g_clear_error(&error);
    update_status(self);
}

/* ---- editor tabs ------------------------------------------------------ */

static RhEditorTab *tab_for_editor(RhApp *self, RhEditor *editor) {
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        if (tab->editor == editor) {
            return tab;
        }
    }
    return NULL;
}

static RhEditorTab *active_tab(RhApp *self) {
    int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(self->notebook));
    if (page < 0) {
        return NULL;
    }
    GtkWidget *child = gtk_notebook_get_nth_page(GTK_NOTEBOOK(self->notebook),
                                                 page);
    if (child == NULL) {
        return NULL;
    }
    RhEditorTab *tab = g_object_get_data(G_OBJECT(child), "rh-tab");
    return tab;
}

static void refresh_tab_label(RhApp *self, RhEditorTab *tab) {
    if (tab == NULL || tab->label == NULL) {
        return;
    }
    const char *title = rh_editor_get_title(tab->editor);
    gboolean dirty = rh_editor_is_dirty(tab->editor);
    char *text = dirty ? g_strdup_printf("● %s", title) : g_strdup(title);
    gtk_label_set_text(tab->label, text);
    g_free(text);
    update_window_title(self);
}

static void on_editor_changed(RhEditor *editor, gpointer user_data) {
    RhEditorTab *tab = user_data;
    refresh_tab_label(tab->app, tab);
}

static void on_editor_cursor(RhEditor *editor, int line, int column,
                             gpointer user_data) {
    (void)editor;
    RhEditorTab *tab = user_data;
    RhApp *self = tab->app;
    if (active_tab(self) != tab) {
        return;
    }
    char text[64];
    g_snprintf(text, sizeof(text), "Ln %d, Col %d", line, column);
    gtk_label_set_text(GTK_LABEL(self->status_cursor), text);
}

static void update_empty_state(RhApp *self) {
    gboolean has_tabs = self->tabs->len > 0;
    gtk_stack_set_visible_child_name(
        GTK_STACK(self->editor_stack), has_tabs ? "editor" : "empty");
    if (!has_tabs && self->workspace != NULL) {
        gtk_label_set_text(
            GTK_LABEL(self->empty_label),
            "Select a file in the project tree or press Ctrl+Shift+O to open a file.");
    } else if (!has_tabs) {
        gtk_label_set_text(
            GTK_LABEL(self->empty_label),
            "Welcome to ReichIDE\nOpen a folder (Ctrl+O) to get started.");
    }
}

static void update_window_title(RhApp *self) {
    if (self->window == NULL) {
        return;
    }
    RhEditorTab *tab = active_tab(self);
    if (tab != NULL) {
        const char *title = rh_editor_get_title(tab->editor);
        char *full = rh_editor_is_dirty(tab->editor)
            ? g_strdup_printf("● %s — %s", title, RH_APP_NAME)
            : g_strdup_printf("%s — %s", title, RH_APP_NAME);
        gtk_window_set_title(self->window, full);
        g_free(full);
    } else if (self->workspace != NULL) {
        char *full = g_strdup_printf("%s — %s", rh_path_basename(self->workspace),
                                     RH_APP_NAME);
        gtk_window_set_title(self->window, full);
        g_free(full);
    } else {
        gtk_window_set_title(self->window, RH_APP_NAME);
    }
}

static void update_status(RhApp *self) {
    if (self->status_workspace == NULL) {
        return;
    }
    const char *ws = self->workspace != NULL ? self->workspace : "No folder";
    gtk_label_set_text(GTK_LABEL(self->status_workspace), ws);
    if (self->status_engine != NULL) {
        const char *text = engine_state_text(self);
        if (self->syncing) {
            text = "Engine: syncing Gradle…";
        }
        gtk_label_set_text(GTK_LABEL(self->status_engine), text);
    }
}

/* Free editor resources after its page widget has been unparented. */
static void destroy_tab(RhApp *self, RhEditorTab *tab, gboolean free_editor) {
    if (tab == NULL) {
        return;
    }
    int index = gtk_notebook_page_num(GTK_NOTEBOOK(self->notebook), tab->page);
    if (index >= 0) {
        g_object_ref(tab->page);
        gtk_notebook_remove_page(GTK_NOTEBOOK(self->notebook), index);
        if (gtk_widget_get_parent(tab->page) != NULL) {
            gtk_widget_unparent(tab->page);
        }
        g_object_unref(tab->page);
    }
    if (free_editor) {
        rh_editor_free(tab->editor);
    }
    for (guint i = 0; i < self->tabs->len; i++) {
        if (g_ptr_array_index(self->tabs, i) == tab) {
            g_ptr_array_remove_index(self->tabs, i);
            break;
        }
    }
    g_free(tab);
    update_empty_state(self);
    update_window_title(self);
    update_status(self);
}

static gboolean confirm_close_tab(RhApp *self, RhEditorTab *tab);

/* GtkAlertDialog response: 0 = Save, 1 = Discard, 2 = Cancel */
static void on_close_confirm(GObject *source, GAsyncResult *result,
                             gpointer user_data) {
    RhEditorTab *tab = user_data;
    RhApp *self = tab->app;
    GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                result, &error);
    g_clear_error(&error);
    if (choice == 0) {
        /* Save then close. Save may open a Save As dialog; save_editor()
         * handles that asynchronously, so keep this path simple: if the file
         * has a path it saves now and closes; untitled files are unparented
         * only via Save As callback. */
        if (rh_editor_get_path(tab->editor) != NULL &&
            rh_editor_get_path(tab->editor)[0] != '\0') {
            GError *save_error = NULL;
            if (rh_editor_save(tab->editor, &save_error)) {
                destroy_tab(self, tab, TRUE);
            } else {
                on_engine_response_error(self, "Save",
                    save_error != NULL ? save_error->message : "unknown error");
                g_clear_error(&save_error);
            }
        } else {
            tab->close_after_save = TRUE;
            save_editor_as(self, tab->editor);
        }
    } else if (choice == 1) {
        destroy_tab(self, tab, TRUE);
    }
}

static gboolean confirm_close_tab(RhApp *self, RhEditorTab *tab) {
    if (!rh_editor_is_dirty(tab->editor)) {
        destroy_tab(self, tab, TRUE);
        return TRUE;
    }
    GtkAlertDialog *dialog = gtk_alert_dialog_new(
        "This file has unsaved changes. Save before closing?");
    gtk_alert_dialog_set_detail(dialog,
        "If you don't save, your changes will be lost.");
    const char *buttons[] = {"Save", "Discard", "Cancel", NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_set_cancel_button(dialog, 2);
    gtk_alert_dialog_choose(dialog, self->window, NULL, on_close_confirm, tab);
    g_object_unref(dialog);
    return FALSE;
}

static void on_tab_close_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhEditorTab *tab = user_data;
    RhApp *self = tab->app;
    confirm_close_tab(self, tab);
}

static RhEditorTab *add_editor_tab(RhApp *self, RhEditor *editor) {
    RhEditorTab *tab = g_new0(RhEditorTab, 1);
    tab->app = self;
    tab->editor = editor;
    tab->page = rh_editor_get_widget(editor);
    g_object_set_data(G_OBJECT(tab->page), "rh-tab", tab);

    tab->tab_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->label = GTK_LABEL(gtk_label_new("Untitled"));
    gtk_label_set_xalign(tab->label, 0.0f);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->label), FALSE);
    GtkWidget *close = gtk_button_new_with_label("×");
    gtk_widget_add_css_class(close, "flat");
    gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    gtk_widget_set_tooltip_text(close, "Close tab (Ctrl+W)");
    g_signal_connect(close, "clicked", G_CALLBACK(on_tab_close_clicked), tab);
    gtk_widget_set_hexpand(tab->tab_box, FALSE);
    gtk_box_append(GTK_BOX(tab->tab_box), GTK_WIDGET(tab->label));
    gtk_box_append(GTK_BOX(tab->tab_box), close);

    int index = gtk_notebook_append_page(GTK_NOTEBOOK(self->notebook),
                                         tab->page, tab->tab_box);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(self->notebook),
                                     tab->page, TRUE);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(self->notebook), index);
    g_ptr_array_add(self->tabs, tab);

    rh_editor_set_changed_callback(editor, on_editor_changed, tab);
    rh_editor_set_cursor_callback(editor, on_editor_cursor, tab);
    refresh_tab_label(self, tab);
    update_empty_state(self);
    rh_editor_focus(editor);
    return tab;
}

/* ---- files / workspace ------------------------------------------------ */

static RhEditorTab *find_tab_by_path(RhApp *self, const char *canonical) {
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        const char *path = rh_editor_get_path(tab->editor);
        if (path != NULL && g_strcmp0(path, canonical) == 0) {
            return tab;
        }
    }
    return NULL;
}

static void open_file(RhApp *self, const char *path) {
    char *canonical = g_canonicalize_filename(path, NULL);
    RhEditorTab *existing = find_tab_by_path(self, canonical);
    if (existing != NULL) {
        int index = gtk_notebook_page_num(GTK_NOTEBOOK(self->notebook),
                                          existing->page);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(self->notebook), index);
        rh_editor_focus(existing->editor);
        g_free(canonical);
        return;
    }
    RhEditor *editor = rh_editor_new(self->settings);
    GError *error = NULL;
    if (!rh_editor_load_file(editor, canonical, &error)) {
        GString *msg = g_string_new("Cannot open ");
        g_string_append(msg, canonical);
        g_string_append(msg, ": ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        rh_editor_free(editor);
        g_free(canonical);
        return;
    }
    add_editor_tab(self, editor);
    g_free(canonical);
}

static void on_open_file_chosen(GObject *source, GAsyncResult *result,
                                gpointer user_data) {
    RhApp *self = user_data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                              &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL) {
            open_file(self, path);
            g_free(path);
        }
        g_object_unref(file);
    }
    g_clear_error(&error);
}

static void action_open_file(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open File");
    gtk_file_dialog_open(dialog, self->window, NULL, on_open_file_chosen,
                         self);
    g_object_unref(dialog);
}

static void action_new_file(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = rh_editor_new(self->settings);
    add_editor_tab(self, editor);
}

typedef struct {
    RhApp *app;
    RhEditorTab *tab;
} SaveAsContext;

static void on_save_dialog_chosen(GObject *source, GAsyncResult *result,
                                  gpointer user_data) {
    SaveAsContext *ctx = user_data;
    RhApp *self = ctx->app;
    RhEditorTab *tab = ctx->tab;
    g_free(ctx);
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result,
                                              &error);
    if (file == NULL) {
        if (tab != NULL) {
            tab->close_after_save = FALSE;
        }
        g_clear_error(&error);
        return;
    }
    char *path = g_file_get_path(file);
    g_object_unref(file);
    if (path == NULL) {
        if (tab != NULL) {
            tab->close_after_save = FALSE;
        }
        return;
    }
    if (tab == NULL || tab_for_editor(self, tab->editor) == NULL) {
        g_free(path);
        return;
    }
    rh_editor_set_path(tab->editor, path);
    GError *save_error = NULL;
    if (!rh_editor_save(tab->editor, &save_error)) {
        GString *msg = g_string_new("Cannot save ");
        g_string_append(msg, path);
        g_string_append(msg, ": ");
        g_string_append(msg, save_error != NULL ? save_error->message
                                                : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&save_error);
        tab->close_after_save = FALSE;
    } else {
        refresh_tab_label(self, tab);
        if (tab->close_after_save) {
            tab->close_after_save = FALSE;
            destroy_tab(self, tab, TRUE);
        }
    }
    g_free(path);
}

static void save_editor_as(RhApp *self, RhEditor *editor) {
    RhEditorTab *tab = tab_for_editor(self, editor);
    if (tab == NULL) {
        return;
    }
    int page = gtk_notebook_page_num(GTK_NOTEBOOK(self->notebook), tab->page);
    if (page >= 0) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(self->notebook), page);
    }
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Save File As");
    gtk_file_dialog_set_initial_name(dialog, "Untitled.java");
    SaveAsContext *ctx = g_new0(SaveAsContext, 1);
    ctx->app = self;
    ctx->tab = tab;
    gtk_file_dialog_save(dialog, self->window, NULL, on_save_dialog_chosen,
                         ctx);
    g_object_unref(dialog);
}

static void save_editor(RhApp *self, RhEditor *editor) {
    if (editor == NULL) {
        editor = active_tab(self) != NULL ? active_tab(self)->editor : NULL;
    }
    if (editor == NULL) {
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        save_editor_as(self, editor);
        return;
    }
    GError *error = NULL;
    if (!rh_editor_save(editor, &error)) {
        GString *msg = g_string_new("Cannot save ");
        g_string_append(msg, path);
        g_string_append(msg, ": ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
    }
}

static void on_open_folder_chosen(GObject *source, GAsyncResult *result,
                                  gpointer user_data) {
    RhApp *self = user_data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), result, &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL) {
            set_workspace(self, path);
            g_free(path);
        }
        g_object_unref(file);
    }
    g_clear_error(&error);
}

static void action_open_folder(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open Folder");
    gtk_file_dialog_select_folder(dialog, self->window, NULL,
                                  on_open_folder_chosen, self);
    g_object_unref(dialog);
}

static void set_workspace(RhApp *self, const char *path) {
    char *canonical = g_canonicalize_filename(path, NULL);
    RhScanOptions opts = rh_scan_options_default();
    opts.show_hidden = rh_settings_get_show_hidden_files(self->settings);
    GError *error = NULL;
    RhNode *root = rh_workspace_scan(canonical, &opts, &error);
    if (root == NULL) {
        GString *msg = g_string_new("Cannot open folder ");
        g_string_append(msg, canonical);
        g_string_append(msg, ": ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        g_free(canonical);
        return;
    }
    g_free(self->workspace);
    self->workspace = canonical;
    rh_project_tree_set_root(self->project_tree, root);
    /* RhProjectTree takes ownership; keep a borrowed pointer only for size
     * checks while the app lives. */
    rh_settings_set_last_workspace(self->settings, canonical);
    char *settings_path = rh_settings_default_path();
    GError *save_error = NULL;
    if (!rh_settings_save(self->settings, settings_path, &save_error)) {
        g_clear_error(&save_error);
    }
    g_free(settings_path);
    update_window_title(self);
    update_status(self);
    update_empty_state(self);
}

/* ---- actions ---------------------------------------------------------- */

static void action_save(GSimpleAction *action, GVariant *parameter,
                        gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    save_editor(self, NULL);
}

static void action_save_as(GSimpleAction *action, GVariant *parameter,
                           gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditorTab *tab = active_tab(self);
    if (tab != NULL) {
        save_editor_as(self, tab->editor);
    }
}

static void action_close_tab(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditorTab *tab = active_tab(self);
    if (tab != NULL) {
        confirm_close_tab(self, tab);
    }
}

static void action_undo(GSimpleAction *action, GVariant *parameter,
                        gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditorTab *tab = active_tab(self);
    if (tab != NULL) {
        rh_editor_undo(tab->editor);
    }
}

static void action_redo(GSimpleAction *action, GVariant *parameter,
                        gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditorTab *tab = active_tab(self);
    if (tab != NULL) {
        rh_editor_redo(tab->editor);
    }
}

static void action_settings(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    show_settings(self);
}

static void action_gradle_sync(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action;
    (void)parameter;
    start_gradle_sync(user_data);
}

static void action_gradle_cancel(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (self->engine == NULL || !rh_engine_is_running(self->engine)) {
        append_output(self, "==> No running Gradle build");
        return;
    }
    JsonObject *params = json_object_new();
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    GError *error = NULL;
    rh_engine_call(self->engine, "gradle.cancel", node, NULL, NULL, &error);
    if (error != NULL) {
        append_output(self, error->message);
    }
    g_clear_error(&error);
    json_node_free(node);
}

static void on_run_task_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    GtkWidget **widgets = user_data; /* [entry, window] */
    GtkEntry *entry = GTK_ENTRY(widgets[0]);
    RhApp *self = g_object_get_data(G_OBJECT(widgets[1]), "rh-app");
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    char *copy = g_strdup(text);
    gtk_window_destroy(GTK_WINDOW(widgets[1]));
    start_gradle_task(self, copy);
    g_free(copy);
}

static void on_run_task_entry_activate(GtkEntry *entry, gpointer user_data) {
    (void)entry;
    GtkWidget *window = user_data;
    GtkWidget *submit = g_object_get_data(G_OBJECT(window), "rh-submit");
    if (submit != NULL) {
        g_signal_emit_by_name(submit, "clicked");
    }
}

static void action_gradle_run(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (self->workspace == NULL) {
        append_output(self, "==> Open a folder before running Gradle");
        return;
    }
    GtkWidget *dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Run Gradle Tasks");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), self->window);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 460, 120);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), "build");
    gtk_box_append(GTK_BOX(box), entry);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             dialog);
    GtkWidget *run = gtk_button_new_with_label("Run");
    gtk_widget_add_css_class(run, "suggested-action");
    GtkWidget **ctx = g_new0(GtkWidget *, 2);
    ctx[0] = entry;
    ctx[1] = dialog;
    g_object_set_data_full(G_OBJECT(dialog), "rh-ctx", ctx, g_free);
    g_object_set_data(G_OBJECT(dialog), "rh-app", self);
    g_object_set_data(G_OBJECT(dialog), "rh-submit", run);
    g_signal_connect(run, "clicked", G_CALLBACK(on_run_task_submit), ctx);
    g_signal_connect(entry, "activate",
                     G_CALLBACK(on_run_task_entry_activate), dialog);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), run);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(entry);
}

typedef struct {
    RhApp *app;
} QuitConfirmContext;

static void on_quit_confirm(GObject *source, GAsyncResult *result,
                            gpointer user_data) {
    QuitConfirmContext *ctx = user_data;
    RhApp *self = ctx->app;
    g_free(ctx);
    GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                result, &error);
    g_clear_error(&error);
    if (choice == 0 && self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void action_quit(GSimpleAction *action, GVariant *parameter,
                        gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    int dirty = 0;
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        if (rh_editor_is_dirty(tab->editor)) {
            dirty++;
        }
    }
    if (dirty > 0) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new(
            "You have unsaved changes. Quit anyway?");
        char *detail = g_strdup_printf(
            "%d tab%s still %s unsaved changes.", dirty, dirty == 1 ? "" : "s",
            dirty == 1 ? "has" : "have");
        gtk_alert_dialog_set_detail(dialog, detail);
        g_free(detail);
        const char *buttons[] = {"Quit Anyway", "Cancel", NULL};
        gtk_alert_dialog_set_buttons(dialog, buttons);
        gtk_alert_dialog_set_default_button(dialog, 1);
        gtk_alert_dialog_set_cancel_button(dialog, 1);
        QuitConfirmContext *ctx = g_new0(QuitConfirmContext, 1);
        ctx->app = self;
        gtk_alert_dialog_choose(dialog, self->window, NULL, on_quit_confirm,
                                ctx);
        g_object_unref(dialog);
        return;
    }
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void action_about(GSimpleAction *action, GVariant *parameter,
                         gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *authors[] = {"ReichArch project", NULL};
    gtk_show_about_dialog(self->window,
                          "program-name", RH_APP_NAME,
                          "version", RH_VERSION,
                          "comments",
                          "Native Java IDE for ReichArch and Linux desktops "
                          "(C/GTK4 UI + Java Gradle/ACP engine).",
                          "authors", authors,
                          "logo-icon-name", "applications-development",
                          NULL);
}

/* ---- settings callback ------------------------------------------------ */

static void on_settings_applied(const RhSettings *applied,
                                gpointer user_data) {
    RhApp *self = user_data;
    RhSettings *copy = rh_settings_clone(applied);
    gboolean hidden_changed = rh_settings_get_show_hidden_files(copy) !=
                              rh_settings_get_show_hidden_files(self->settings);
    rh_settings_free(self->settings);
    self->settings = copy;
    rh_theme_apply_css(self->settings);
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        rh_editor_apply_settings(tab->editor, self->settings);
    }
    if (hidden_changed && self->workspace != NULL) {
        set_workspace(self, self->workspace);
    }
    append_output(self, "==> Settings applied");
}

static void show_settings(RhApp *self) {
    rh_settings_dialog_present(self->window, self->settings,
                               on_settings_applied, self);
}

/* Close hook to save window state; never cancels closing. */
static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhApp *self = user_data;
    self->window = NULL;
}

static gboolean on_window_close_request(GtkWindow *window, gpointer user_data) {
    RhApp *self = user_data;
    if (self->settings != NULL) {
        int width = gtk_widget_get_width(GTK_WIDGET(window));
        int height = gtk_widget_get_height(GTK_WIDGET(window));
        if (width >= 400 && height >= 300) {
            rh_settings_set_window_width(self->settings, width);
            rh_settings_set_window_height(self->settings, height);
        }
        rh_settings_set_window_maximized(
            self->settings, gtk_window_is_maximized(window));
        char *path = rh_settings_default_path();
        GError *error = NULL;
        if (!rh_settings_save(self->settings, path, &error)) {
            g_clear_error(&error);
        }
        g_free(path);
    }
    return FALSE;
}

/* ---- menu / actions setup -------------------------------------------- */

static const char *const MENU_XML =
    "<interface>"
    "  <menu id='menubar'>"
    "    <submenu>"
    "      <attribute name='label'>File</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Open Folder…</attribute>"
    "          <attribute name='action'>app.open-folder</attribute></item>"
    "        <item><attribute name='label'>Open File…</attribute>"
    "          <attribute name='action'>app.open-file</attribute></item>"
    "        <item><attribute name='label'>New File</attribute>"
    "          <attribute name='action'>app.new-file</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Save</attribute>"
    "          <attribute name='action'>app.save</attribute></item>"
    "        <item><attribute name='label'>Save As…</attribute>"
    "          <attribute name='action'>app.save-as</attribute></item>"
    "        <item><attribute name='label'>Close Tab</attribute>"
    "          <attribute name='action'>app.close-tab</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Quit</attribute>"
    "          <attribute name='action'>app.quit</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Edit</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Undo</attribute>"
    "          <attribute name='action'>app.undo</attribute></item>"
    "        <item><attribute name='label'>Redo</attribute>"
    "          <attribute name='action'>app.redo</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>View</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Toggle Sidebar</attribute>"
    "          <attribute name='action'>app.toggle-sidebar</attribute></item>"
    "        <item><attribute name='label'>Toggle Output Panel</attribute>"
    "          <attribute name='action'>app.toggle-output</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Settings…</attribute>"
    "          <attribute name='action'>app.settings</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Gradle</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Sync Project</attribute>"
    "          <attribute name='action'>app.gradle-sync</attribute></item>"
    "        <item><attribute name='label'>Run Task…</attribute>"
    "          <attribute name='action'>app.gradle-run</attribute></item>"
    "        <item><attribute name='label'>Cancel Build</attribute>"
    "          <attribute name='action'>app.gradle-cancel</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Help</attribute>"
    "      <section>"
    "        <item><attribute name='label'>About ReichIDE</attribute>"
    "          <attribute name='action'>app.about</attribute></item>"
    "      </section>"
    "    </submenu>"
    "  </menu>"
    "</interface>";

/* Toggle actions need stateful actions; register them separately with
 * change-state handlers that apply the incoming boolean value. */
static void on_toggle_sidebar_change(GSimpleAction *action, GVariant *value,
                                     gpointer user_data) {
    RhApp *self = user_data;
    gboolean visible = g_variant_get_boolean(value);
    gtk_widget_set_visible(self->sidebar, visible);
    g_simple_action_set_state(action, value);
}

static void on_toggle_output_change(GSimpleAction *action, GVariant *value,
                                    gpointer user_data) {
    RhApp *self = user_data;
    gboolean visible = g_variant_get_boolean(value);
    gtk_widget_set_visible(self->output_panel, visible);
    g_simple_action_set_state(action, value);
}

/* ---- UI construction -------------------------------------------------- */

static void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page,
                                    guint page_num, gpointer user_data) {
    (void)notebook;
    (void)page_num;
    RhApp *self = user_data;
    RhEditorTab *tab = g_object_get_data(G_OBJECT(page), "rh-tab");
    if (tab != NULL) {
        rh_editor_focus(tab->editor);
        int line = 1;
        int col = 1;
        rh_editor_get_cursor(tab->editor, &line, &col);
        char text[64];
        g_snprintf(text, sizeof(text), "Ln %d, Col %d", line, col);
        gtk_label_set_text(GTK_LABEL(self->status_cursor), text);
    }
    update_window_title(self);
}

static void on_project_open(const char *path, gpointer user_data) {
    open_file(user_data, path);
}

static gboolean on_smoke_timeout(gpointer user_data) {
    RhApp *self = user_data;
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
    return G_SOURCE_REMOVE;
}

static GtkWidget *build_status_bar(RhApp *self) {
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(bar, "rh-status");
    self->status_workspace = gtk_label_new("No folder");
    gtk_label_set_xalign(GTK_LABEL(self->status_workspace), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->status_workspace),
                            PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(self->status_workspace, TRUE);
    self->status_cursor = gtk_label_new("Ln 1, Col 1");
    self->status_engine = gtk_label_new("Engine: stopped");
    gtk_box_append(GTK_BOX(bar), self->status_workspace);
    gtk_box_append(GTK_BOX(bar), self->status_cursor);
    gtk_box_append(GTK_BOX(bar), self->status_engine);
    return bar;
}

static GtkWidget *build_output_panel(RhApp *self) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(header, "rh-bar");
    GtkWidget *title = gtk_label_new("Output");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_set_margin_start(title, 8);
    gtk_widget_set_margin_top(title, 3);
    gtk_widget_set_margin_bottom(title, 3);
    gtk_box_append(GTK_BOX(header), title);
    gtk_box_append(GTK_BOX(box), header);

    self->output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(self->output_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(self->output_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(self->output_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(self->output_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(self->output_view, "rh-output");
    self->output_buffer = gtk_text_view_get_buffer(
        GTK_TEXT_VIEW(self->output_view));
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->output_view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(box), scroll);
    self->output_panel = box;
    return box;
}

static GtkWidget *build_main_content(RhApp *self) {
    self->main_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);

    /* Sidebar */
    self->project_tree = rh_project_tree_new(on_project_open, self);
    GtkWidget *sidebar_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(sidebar_box, 240, -1);
    GtkWidget *sidebar_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(sidebar_header, "rh-bar");
    GtkWidget *explorer_label = gtk_label_new("Explorer");
    gtk_label_set_xalign(GTK_LABEL(explorer_label), 0.0f);
    gtk_widget_set_margin_start(explorer_label, 8);
    gtk_widget_set_margin_top(explorer_label, 3);
    gtk_widget_set_margin_bottom(explorer_label, 3);
    gtk_box_append(GTK_BOX(sidebar_header), explorer_label);
    gtk_box_append(GTK_BOX(sidebar_box), sidebar_header);
    gtk_box_append(GTK_BOX(sidebar_box),
                   rh_project_tree_get_widget(self->project_tree));
    self->sidebar = sidebar_box;
    gtk_paned_set_start_child(GTK_PANED(self->main_paned), self->sidebar);
    gtk_paned_set_resize_start_child(GTK_PANED(self->main_paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(self->main_paned), FALSE);

    /* Right side: editor stack over output panel */
    GtkWidget *right_paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    self->editor_stack = gtk_stack_new();
    gtk_widget_set_vexpand(self->editor_stack, TRUE);
    gtk_widget_set_hexpand(self->editor_stack, TRUE);
    self->empty_label = gtk_label_new(
        "Welcome to ReichIDE\nOpen a folder (Ctrl+O) to get started.");
    gtk_label_set_justify(GTK_LABEL(self->empty_label), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(self->empty_label, "dim-label");
    gtk_stack_add_named(GTK_STACK(self->editor_stack), self->empty_label,
                        "empty");

    self->notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(self->notebook), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(self->notebook), FALSE);
    g_signal_connect(self->notebook, "switch-page",
                     G_CALLBACK(on_notebook_switch_page), self);
    gtk_stack_add_named(GTK_STACK(self->editor_stack), self->notebook,
                        "editor");
    gtk_paned_set_start_child(GTK_PANED(right_paned), self->editor_stack);
    gtk_paned_set_resize_start_child(GTK_PANED(right_paned), TRUE);

    gtk_paned_set_end_child(GTK_PANED(right_paned),
                            build_output_panel(self));
    gtk_paned_set_resize_end_child(GTK_PANED(right_paned), TRUE);
    gtk_paned_set_shrink_end_child(GTK_PANED(right_paned), FALSE);
    gtk_paned_set_position(GTK_PANED(right_paned), 470);

    gtk_paned_set_end_child(GTK_PANED(self->main_paned), right_paned);
    gtk_paned_set_position(GTK_PANED(self->main_paned), 260);
    return self->main_paned;
}

static GtkWidget *build_menu_bar(void) {
    GtkBuilder *builder = gtk_builder_new_from_string(MENU_XML, -1);
    GMenuModel *menu = G_MENU_MODEL(
        gtk_builder_get_object(builder, "menubar"));
    GtkWidget *bar = gtk_popover_menu_bar_new_from_model(menu);
    g_object_unref(builder);
    gtk_widget_add_css_class(bar, "rh-menubar");
    return bar;
}

/* ---- GtkApplication handlers ----------------------------------------- */

void rh_app_startup(GApplication *application, gpointer user_data) {
    RhApp *self = user_data;
    (void)application;
    const GActionEntry actions[] = {
        {.name = "open-folder", .activate = action_open_folder},
        {.name = "open-file", .activate = action_open_file},
        {.name = "new-file", .activate = action_new_file},
        {.name = "save", .activate = action_save},
        {.name = "save-as", .activate = action_save_as},
        {.name = "close-tab", .activate = action_close_tab},
        {.name = "undo", .activate = action_undo},
        {.name = "redo", .activate = action_redo},
        {.name = "toggle-sidebar", .activate = NULL,
         .state = "true", .change_state = on_toggle_sidebar_change},
        {.name = "toggle-output", .activate = NULL,
         .state = "true", .change_state = on_toggle_output_change},
        {.name = "settings", .activate = action_settings},
        {.name = "gradle-sync", .activate = action_gradle_sync},
        {.name = "gradle-run", .activate = action_gradle_run},
        {.name = "gradle-cancel", .activate = action_gradle_cancel},
        {.name = "quit", .activate = action_quit},
        {.name = "about", .activate = action_about},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(application), actions,
                                    G_N_ELEMENTS(actions), self);
    const char *accels[][2] = {
        {"app.open-folder", "<Control>o"},
        {"app.open-file", "<Control><Shift>o"},
        {"app.new-file", "<Control>n"},
        {"app.save", "<Control>s"},
        {"app.save-as", "<Control><Shift>s"},
        {"app.close-tab", "<Control>w"},
        {"app.undo", "<Control>z"},
        {"app.redo", "<Control><Shift>z"},
        {"app.settings", "<Control>comma"},
        {"app.gradle-sync", "<Control><Alt>s"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(accels); i++) {
        const char *list[] = {accels[i][1], NULL};
        gtk_application_set_accels_for_action(self->gtk_app, accels[i][0],
                                              list);
    }
}

void rh_app_activate(GApplication *application, gpointer user_data) {
    RhApp *self = user_data;
    (void)application;
    if (self->window != NULL) {
        gtk_window_present(self->window);
        return;
    }
    rh_theme_apply_css(self->settings);

    self->window = GTK_WINDOW(gtk_application_window_new(self->gtk_app));
    gtk_window_set_title(self->window, RH_APP_NAME);
    gtk_window_set_default_size(self->window,
                                rh_settings_get_window_width(self->settings),
                                rh_settings_get_window_height(self->settings));
    gtk_widget_add_css_class(GTK_WIDGET(self->window), "rh-app");
    g_signal_connect(self->window, "close-request",
                     G_CALLBACK(on_window_close_request), self);
    g_signal_connect(self->window, "destroy",
                     G_CALLBACK(on_window_destroy), self);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(root), build_menu_bar());
    gtk_box_append(GTK_BOX(root), build_main_content(self));
    gtk_box_append(GTK_BOX(root), build_status_bar(self));
    gtk_window_set_child(self->window, root);

    update_empty_state(self);
    update_window_title(self);
    update_status(self);

    if (rh_settings_get_window_maximized(self->settings)) {
        gtk_window_maximize(self->window);
    }

    const char *last = rh_settings_get_last_workspace(self->settings);
    if (rh_settings_get_restore_session(self->settings) && last != NULL &&
        last[0] != '\0' && g_file_test(last, G_FILE_TEST_IS_DIR)) {
        set_workspace(self, last);
    }
    for (guint i = 0; i < self->initial_paths->len; i++) {
        const char *path = g_ptr_array_index(self->initial_paths, i);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            set_workspace(self, path);
        } else if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            if (self->workspace == NULL) {
                char *dir = rh_path_dirname(path);
                char *abs = g_canonicalize_filename(path, NULL);
                char *abs_dir = rh_path_dirname(abs);
                set_workspace(self, abs_dir);
                g_free(abs);
                g_free(abs_dir);
                g_free(dir);
            }
            open_file(self, path);
        } else {
            append_output(self, "==> Path does not exist");
        }
    }
    g_ptr_array_set_size(self->initial_paths, 0);

    gtk_window_present(self->window);
    if (self->smoke) {
        g_timeout_add(900, on_smoke_timeout, self);
    }
}

void rh_app_shutdown(GApplication *application, gpointer user_data) {
    (void)application;
    RhApp *self = user_data;
    /* Window state is saved in close-request; here only stop child work. */
    if (self->engine != NULL) {
        rh_engine_stop(self->engine);
    }
}

/* ---- construction / destruction -------------------------------------- */

void rh_app_add_initial_path(RhApp *self, const char *path) {
    if (self != NULL && path != NULL) {
        g_ptr_array_add(self->initial_paths, g_strdup(path));
    }
}

RhApp *rh_app_new(GtkApplication *gtk_app, gboolean smoke) {
    RhApp *self = g_new0(RhApp, 1);
    self->gtk_app = gtk_app;
    self->smoke = smoke;
    self->settings = rh_settings_new();
    GError *error = NULL;
    char *settings_path = rh_settings_default_path();
    if (!rh_settings_load(self->settings, settings_path, &error)) {
        /* Corrupt settings: keep defaults and continue so the IDE still
         * starts; the next Apply overwrites the file atomically. */
        g_clear_error(&error);
    }
    g_free(settings_path);
    self->tabs = g_ptr_array_new();
    self->initial_paths = g_ptr_array_new_with_free_func(g_free);
    self->build_log_display = g_string_new(NULL);
    return self;
}

void rh_app_free(RhApp *self) {
    if (self == NULL) {
        return;
    }
    if (self->engine != NULL) {
        rh_engine_stop(self->engine);
        rh_engine_free(self->engine);
        self->engine = NULL;
    }
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        rh_editor_free(tab->editor);
        g_free(tab);
    }
    g_ptr_array_unref(self->tabs);
    if (self->project_tree != NULL) {
        rh_project_tree_free(self->project_tree);
    }
    rh_settings_free(self->settings);
    g_free(self->workspace);
    g_ptr_array_unref(self->initial_paths);
    g_string_free(self->build_log_display, TRUE);
    g_free(self);
}
