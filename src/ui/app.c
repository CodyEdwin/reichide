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

#include "reichide/core/argv.h"
#include "reichide/core/cleanup.h"
#include "reichide/core/diff.h"
#include "reichide/core/history.h"
#include "reichide/core/keymap.h"
#include "reichide/core/fuzzy.h"
#include "reichide/core/javasource.h"
#include "reichide/core/markdown.h"
#include "reichide/core/session.h"
#include "reichide/core/syntax.h"
#include "reichide/core/tasks.h"
#include "reichide/core/templates.h"
#include "reichide/core/word_completion.h"
#include "reichide/core/formatter_profile.h"
#include "reichide/core/fileops.h"
#include "reichide/core/project.h"
#include "reichide/core/projects.h"
#include "reichide/core/run_configs.h"
#include "reichide/core/java_runs.h"
#include "reichide/core/settings.h"
#include "reichide/core/util.h"
#include "reichide/core/workspace.h"
#include "reichide/engine/engine.h"
#include "reichide/ui/agent_panel.h"
#include "reichide/ui/debug_panel.h"
#include "reichide/ui/diff_dialog.h"
#include "reichide/ui/editor.h"
#include "reichide/ui/file_chooser.h"
#include "reichide/ui/find_replace.h"
#include "reichide/ui/import_project_dialog.h"
#include "reichide/ui/keybindings_dialog.h"
#include "reichide/ui/jar_viewer.h"
#include "reichide/ui/junit_results_dialog.h"
#include "reichide/ui/lsp_bridge.h"
#include "reichide/ui/new_java_dialog.h"
#include "reichide/ui/new_project_dialog.h"
#include "reichide/ui/outline_panel.h"
#include "reichide/ui/problems_panel.h"
#include "reichide/ui/project_selector.h"
#include "reichide/ui/quick_open.h"
#include "reichide/ui/quick_pick.h"
#include "reichide/ui/refactor_preview.h"
#include "reichide/ui/run_configs_dialog.h"
#include "reichide/ui/java_runs_dialog.h"
#include "reichide/ui/project_tree.h"
#include "reichide/ui/search_panel.h"
#include "reichide/ui/settings_dialog.h"
#include "reichide/ui/terminal_panel.h"
#include "reichide/ui/tasks_panel.h"
#include "reichide/ui/tests_panel.h"
#include "reichide/ui/theme.h"
#include "reichide/ui/workspace_launcher.h"

#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
    RhApp *app;
    RhEditor *editor;
    GtkWidget *page;
    GtkWidget *tab_box;
    GtkLabel *label;
    gboolean close_after_save;
} RhEditorTab;

typedef struct {
    char *path;
    char *name;
    char *description;
    char *group;
} RhGradleTask;

typedef struct {
    char *path;
    int offset;
} NavEntry;

typedef struct {
    char *path;
    char *class_name;
    int line;      /* 0-based source line */
    long id;       /* server breakpoint id when a session is active */
} AppBreakpoint;

typedef struct {
    char *path;
    char *content;
} UndoFile;

typedef struct {
    GPtrArray *files; /* UndoFile* */
} RefactorEdit;

static void gradle_task_free(gpointer data) {
    RhGradleTask *task = data;
    if (task == NULL) {
        return;
    }
    g_free(task->path);
    g_free(task->name);
    g_free(task->description);
    g_free(task->group);
    g_free(task);
}

typedef struct {
    char *title;
    char *message;
    int percentage;
} LspProgressInfo;

static void lsp_progress_info_free(gpointer data) {
    LspProgressInfo *info = data;
    if (info == NULL) {
        return;
    }
    g_free(info->title);
    g_free(info->message);
    g_free(info);
}

struct _RhApp {
    GtkApplication *gtk_app;
    GtkWindow *window;
    gboolean smoke;

    RhSettings *settings;
    RhKeymap *keymap;
    RhProjectTree *project_tree;
    RhProjectSelector *project_selector;
    RhProjectList *projects;   /* registry for self->workspace */
    char *workspace;           /* canonical workspace root */
    char *active_project;      /* canonical active project or NULL */

    GtkWidget *main_paned;
    GtkWidget *center_paned;
    int agent_pane_width;
    gboolean maximize_on_map;
    guint maximize_timeout;
    GtkWidget *sidebar;
    GtkWidget *sidebar_notebook;
    RhSearchPanel *search_panel;
    RhProblemsPanel *problems_panel;
    RhOutlinePanel *outline_panel;
    RhTasksPanel *tasks_panel;
    RhTestsPanel *tests_panel;
    GtkWidget *editor_stack;
    GtkWidget *notebook;
    GtkWidget *empty_label;
    GtkWidget *output_panel;
    GtkWidget *output_view;
    GtkTextBuffer *output_buffer;
    GtkWidget *bottom_notebook;
    GtkWidget *terminal_page;
    RhTerminalPanel *terminal_panel;
    GtkWidget *status_workspace;
    GtkWidget *status_cursor;
    GtkWidget *status_encoding;
    GtkWidget *status_build;
    GtkWidget *status_progress;
    GtkWidget *status_lsp;
    GtkWidget *status_engine;
    GtkWidget *status_java;
    GtkWidget *status_tests;
    char *build_status_text;
    char *test_status_text;
    gboolean test_run_active;
    GtkWidget *window_overlay;
    GtkWidget *toast_revealer;
    GtkWidget *toast_label;
    guint toast_timeout;
    gboolean jdtls_error_shown;

    GtkWidget *agent_pane;
    RhAgentPanel *agent_panel;
    gboolean agent_starting;
    gboolean agent_ready;
    gboolean agent_prompt_in_flight;
    gboolean agent_sessions_after_start;
    gboolean agent_sessions_request_in_flight;
    gboolean agent_loading_session;
    guint agent_generation; /* bumped on stop/exit; stale responses are dropped */
    char *agent_session_id;
    char *agent_pending_session_id; /* session/load target while replaying */
    GHashTable *agent_session_titles; /* session id -> title */
    char *pending_agent_text;
    gboolean pending_agent_attach;

    /* Java editor inline completion / mouse hover / signature hints */
    guint completion_trigger_source;
    guint signature_trigger_source;
    int completion_pending_offset;
    RhEditor *completion_pending_editor;
    gboolean completion_manual_request;
    JsonNode *completion_result;
    GPtrArray *completion_items;
    gboolean hover_from_mouse;
    GHashTable *completion_docs; /* label -> resolved Pango markup */
    char *completion_resolve_pending;
    RhEditor *completion_selected_editor;
    int completion_selected_index;

    /* navigation history */
    GPtrArray *nav_history; /* NavEntry* */
    int nav_index;
    gboolean nav_navigating;
    char *last_edit_path;
    int last_edit_offset;

    /* code lens state (resolved serially) */
    RhEditor *code_lens_editor;
    JsonNode *code_lens_result; /* deep copy of raw codeLens array */
    JsonArray *code_lens_resolved; /* accumulated resolved items */
    guint code_lens_next_index;

    /* highlight debounce */
    guint highlight_trigger_source;

    /* format/organize-imports on save pipeline */
    RhEditor *pending_save_editor;
    int pending_save_stage; /* 1 format, 2 organize imports, 3 cleanUp */

    /* multi-file refactoring undo snapshots */
    GPtrArray *refactor_undo_stack; /* RefactorEdit* */
    RefactorEdit *pending_refactor_undo;

    /* debugger */
    RhDebugPanel *debug_panel;
    GtkWidget *debug_page;
    gboolean debug_active;
    gboolean debug_starting;
    gboolean debug_run_mode;
    gboolean debug_install_bps;
    GPtrArray *breakpoints; /* AppBreakpoint* */

    RhSettingsDialog *settings_dialog;
    RhRunConfigs *run_configs;
    RhJavaRuns *java_runs;
    JsonNode *project_model; /* last successful Gradle sync project model */
    char *last_launch_main;
    char *last_launch_args;
    char *last_launch_vm_args;
    char *last_launch_dir;
    char *last_launch_env;
    gboolean last_launch_debug;
    gboolean settings_gradle_done;
    gboolean settings_gradle_ok;
    guint settings_gradle_count;
    gboolean settings_jdk_done;
    gboolean settings_jdk_ok;
    guint settings_jdk_count;
    char *settings_gradle_error;
    char *settings_jdk_error;
    guint settings_discovery_generation;

    GPtrArray *tabs; /* RhEditorTab* */
    GPtrArray *gradle_tasks; /* RhGradleTask* discovered by last sync */
    guint sync_inflight;     /* in-flight Gradle sync requests */
    gboolean open_task_picker_after_sync;
    RhEngine *engine;
    RhLspBridge *lsp;
    GHashTable *diagnostics_by_path; /* canonical path -> JsonNode array copy */
    GHashTable *lsp_progress; /* token -> LspProgressInfo* */
    char *lsp_progress_token;
    gboolean engine_started;
    gboolean syncing;
    GString *build_log_display; /* reserved for future paging */
    GPtrArray *initial_paths; /* char* CLI paths opened on activate */
};

/* Generation-tagged async agent callback context: freed by the callback. */
typedef struct {
    RhApp *self;
    guint generation;
} AgentRequestCtx;

static AgentRequestCtx *agent_request_ctx_new(RhApp *self) {
    AgentRequestCtx *ctx = g_new0(AgentRequestCtx, 1);
    ctx->self = self;
    ctx->generation = self->agent_generation;
    return ctx;
}

/* Directory that is the current project context: the active registered
 * project when present, otherwise the workspace root (a folder opened without
 * project metadata still works as a simple single-folder project). */
static const char *project_root(const RhApp *self) {
    if (self == NULL) {
        return NULL;
    }
    if (self->active_project != NULL && self->active_project[0] != '\0') {
        return self->active_project;
    }
    return self->workspace;
}

static void update_window_title(RhApp *self);
static void update_status(RhApp *self);
static void open_file(RhApp *self, const char *path);
static void open_workspace_project(RhApp *self, const char *path,
                                   const char *prefer_project,
                                   gboolean auto_sync);
static void set_active_project(RhApp *self, const char *path,
                               gboolean auto_sync);
static void show_settings(RhApp *self);
static void reload_project_tree(RhApp *self);
static void show_workspace_launcher(RhApp *self);
static gboolean start_gradle_sync(RhApp *self);
static void start_gradle_task(RhApp *self, const char *task_text,
                              const char *args_text);
static void present_gradle_task_picker(RhApp *self);
static void show_gradle_custom_task_dialog(RhApp *self);
static void save_editor(RhApp *self, RhEditor *editor);
static void save_editor_as(RhApp *self, RhEditor *editor);
static void destroy_tab(RhApp *self, RhEditorTab *tab, gboolean free_editor);
static RhEditorTab *tab_for_editor(RhApp *self, RhEditor *editor);
static RhEditorTab *active_tab(RhApp *self);
static void update_empty_state(RhApp *self);
static void handle_agent_event(RhApp *self, const char *event, JsonNode *data);
static void agent_stop(RhApp *self);
static void agent_start(RhApp *self);
static void agent_clear_pending(RhApp *self);
static void agent_send_prompt_now(RhApp *self, const char *text,
                                  gboolean attach_file);
static void show_agent_sessions(RhApp *self);
static void on_agent_list_sessions_response(RhEngine *engine, gboolean ok,
                                            JsonNode *result,
                                            const char *error_message,
                                            gpointer user_data);
static void on_agent_load_session_response(RhEngine *engine, gboolean ok,
                                           JsonNode *result,
                                           const char *error_message,
                                           gpointer user_data);
static void on_editor_edit(RhEditor *editor, gpointer user_data);
static void on_editor_hover(RhEditor *editor, int char_offset,
                            gpointer user_data);
static void app_dismiss_editor_popups(RhApp *self);
static void app_clear_completion_result(RhApp *self);
static void schedule_auto_signature(RhApp *self, RhEditor *editor);
static void app_cancel_signature_timer(RhApp *self);
static void navigate_to_path(RhApp *self, const char *path, int line,
                             int character, gboolean record_history);
static void nav_record(RhApp *self, const char *path, int offset);
static gboolean editor_is_java_source(RhEditor *editor);
static void on_code_lens_activate(RhEditor *editor, int index,
                                  gpointer user_data);
static void on_lsp_document_edited(RhEditor *editor, const char *source,
                                   gpointer user_data);
static void save_editor_internal(RhApp *self, RhEditor *editor,
                                 gboolean run_actions);
static void refresh_editor_panels(RhApp *self);
static void app_breakpoint_free(gpointer data);
static void refresh_editor_breakpoint_markers(RhApp *self, RhEditor *editor);
static void refresh_tasks_panel(RhApp *self);
static void refresh_tests_panel(RhApp *self);
static void present_junit_failures(RhApp *self);
static gboolean resume_after_test_attach(gpointer user_data);
static RhEditor *active_editor(RhApp *self);
static void show_word_completions(RhApp *self, RhEditor *editor,
                                  gboolean manual);
static void on_lsp_completion_resolved(RhEditor *editor, const char *label,
                                       const char *markup, gpointer user_data);
static void on_lsp_inlay_hints(RhEditor *editor, JsonNode *result,
                               gpointer user_data);
static void on_lsp_code_lens(RhEditor *editor, JsonNode *result,
                             gpointer user_data);
static void on_lsp_code_lens_resolved(RhEditor *editor, JsonNode *result,
                                      gpointer user_data);
static void on_lsp_folding_ranges(RhEditor *editor, JsonNode *result,
                                  gpointer user_data);
static void on_lsp_linked_editing(RhEditor *editor, JsonNode *result,
                                  gpointer user_data);
static void on_lsp_peek(RhEditor *editor, JsonNode *result,
                        gboolean references, gpointer user_data);
static void on_lsp_hover_range(RhEditor *editor, int start_char,
                               int end_char, gpointer user_data);
static void on_lsp_code_action_resolved(RhEditor *editor, JsonNode *action,
                                        gpointer user_data);
static void on_lsp_client_command(JsonNode *data, gpointer user_data);
static void refactor_edit_free(gpointer data);
static void on_workspace_edit_before(JsonNode *edit, gpointer user_data);
static void on_workspace_edit_after(JsonNode *edit, gpointer user_data);
static void action_undo_refactoring(GSimpleAction *action,
                                    GVariant *parameter,
                                    gpointer user_data);
static void on_editor_hover_action(RhEditor *editor, int action,
                                   int char_offset, gpointer user_data);
static void on_editor_ctrl_click(RhEditor *editor, int char_offset,
                                 gpointer user_data);
static void on_completion_select(RhEditor *editor, int index,
                                 gpointer user_data);
static void on_problem_quickfix(const char *path, int line, int character,
                                JsonNode *diagnostic, gpointer user_data);
static void action_java_declaration(GSimpleAction *action,
                                    GVariant *parameter, gpointer user_data);
static void action_java_implementation(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data);
static void action_java_type_definition(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data);
static void action_java_smart_select(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data);
static void action_java_highlight(GSimpleAction *action,
                                  GVariant *parameter, gpointer user_data);
static void action_java_matching_bracket(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data);
static void action_java_peek_definition(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data);
static void action_java_peek_references(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data);
static void action_java_call_hierarchy_in(GSimpleAction *action,
                                          GVariant *parameter,
                                          gpointer user_data);
static void action_java_call_hierarchy_out(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data);
static void action_java_type_hierarchy_super(GSimpleAction *action,
                                             GVariant *parameter,
                                             gpointer user_data);
static void action_java_type_hierarchy_sub(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data);
static void action_java_format_range(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data);
static void action_java_source_actions(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data);
static void action_java_refactor_actions(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data);
static void action_java_quick_assist(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data);
static GtkWidget *chooser_dialog_shell(RhApp *self, const char *title,
                                       const char *placeholder, int width,
                                       int height, GtkWidget **out_search,
                                       GtkWidget **out_list);
static GtkWidget *chooser_row(GtkListBox *list, const char *title,
                              const char *detail, int indent,
                              const char *search_text, int index);
static void filter_chooser_rows(GtkWidget *list, const char *query);

static void action_java_surround(GSimpleAction *action,
                                 GVariant *parameter, gpointer user_data);
static void action_java_fold_toggle(GSimpleAction *action,
                                    GVariant *parameter, gpointer user_data);
static void action_java_fold_all(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data);
static void action_java_unfold_all(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_nav_back(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data);
static void action_nav_forward(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data);
static void action_last_edit(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data);
static void action_open_type(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data);
static void action_open_resource(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data);
static void action_compare_history(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_trim_whitespace(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_cleanup_document(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data);
static void handle_debug_event(RhApp *self, const char *event, JsonNode *data);
static void action_debug_toggle_breakpoint(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data);
static void action_debug_java(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data);
static void action_run_java(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data);
static void action_java_run_configs(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data);
static void action_java_debug_configs(GSimpleAction *action,
                                      GVariant *parameter, gpointer user_data);
static void action_java_manage_configs(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data);
static void action_run_last_launch(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_run_test_at_cursor(GSimpleAction *action,
                                      GVariant *parameter, gpointer user_data);
static void action_debug_test_at_cursor(GSimpleAction *action,
                                        GVariant *parameter, gpointer user_data);
static void action_debug_attach(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data);
static void action_new_java_type(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data);
static void action_new_java_package(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data);
static void action_new_junit_test(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data);
static void action_new_source_folder(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data);
static void action_editor_zoom_in(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data);
static void action_editor_zoom_out(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_editor_zoom_reset(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data);
static void action_java_build_path(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data);
static void action_import_formatter_profile(GSimpleAction *action,
                                            GVariant *parameter,
                                            gpointer user_data);
static void show_toast(RhApp *self, const char *message);
static void action_preview_markdown(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data);
static void action_eol_lf(GSimpleAction *action, GVariant *parameter,
                          gpointer user_data);
static void action_eol_crlf(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data);

static void apply_app_accels(RhApp *self, gboolean terminal_focused) {
    static const char *const none[] = {NULL};
    if (self == NULL || self->keymap == NULL) {
        return;
    }
    for (guint i = 0; i < rh_keymap_count(self->keymap); i++) {
        const char *action = NULL;
        const char *accel = NULL;
        if (!rh_keymap_get(self->keymap, i, &action, &accel)) {
            continue;
        }
        gboolean keep = !terminal_focused ||
                        g_strcmp0(action, "app.terminal") == 0;
        if (keep && accel != NULL && accel[0] != '\0') {
            const char *list[] = {accel, NULL};
            gtk_application_set_accels_for_action(self->gtk_app, action, list);
        } else {
            gtk_application_set_accels_for_action(self->gtk_app, action, none);
        }
    }
}

static void on_terminal_focus_changed(gboolean focused, gpointer user_data) {
    RhApp *self = user_data;
    apply_app_accels(self, focused);
}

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

static void save_settings_file(RhApp *self) {
    char *path = rh_settings_default_path();
    GError *error = NULL;
    if (!rh_settings_save(self->settings, path, &error)) {
        GString *msg = g_string_new("==> Could not save settings: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
    }
    g_free(path);
}

static void save_run_configs_file(RhApp *self) {
    char *path = rh_run_configs_default_path();
    GError *error = NULL;
    if (!rh_run_configs_save(self->run_configs, path, &error)) {
        GString *msg = g_string_new("==> Could not save run configurations: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
    }
    g_free(path);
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
    if (g_str_has_prefix(event, "lsp.")) {
        rh_lsp_bridge_handle_event(self->lsp, event, data);
        return;
    }
    if (g_str_has_prefix(event, "agent.")) {
        handle_agent_event(self, event, data);
        return;
    }
    if (g_str_has_prefix(event, "debug.")) {
        handle_debug_event(self, event, data);
        return;
    }
    JsonObject *obj = (data != NULL && JSON_NODE_HOLDS_OBJECT(data))
                          ? json_node_get_object(data)
                          : NULL;
    if (g_strcmp0(event, "gradle.build.started") == 0) {
        g_free(self->build_status_text);
        self->build_status_text = g_strdup("Build: running");
        update_status(self);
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
        g_free(self->build_status_text);
        self->build_status_text = g_strdup(cancelled ? "Build: cancelled"
            : success ? "Build: OK" : "Build: failed");
        if (self->test_run_active) {
            self->test_run_active = FALSE;
            g_free(self->test_status_text);
            self->test_status_text = g_strdup(cancelled ? "Tests: cancelled"
                : success ? "Tests: passed" : "Tests: failed");
            show_toast(self, success ? "Gradle tests passed"
                                     : "Gradle tests failed");
            if (!success && !cancelled) {
                present_junit_failures(self);
            }
        } else if (success) {
            show_toast(self, "Gradle build succeeded");
        }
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
    const char *root = project_root(self);
    json_object_set_string_member(params, "workspace",
                                  root != NULL ? root : "");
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

static void collect_gradle_tasks(GPtrArray *tasks, JsonNode *project_node) {
    if (project_node == NULL || !JSON_NODE_HOLDS_OBJECT(project_node)) {
        return;
    }
    JsonObject *project = json_node_get_object(project_node);
    if (json_object_has_member(project, "tasks")) {
        JsonNode *tasks_node = json_object_get_member(project, "tasks");
        if (JSON_NODE_HOLDS_ARRAY(tasks_node)) {
            JsonArray *array = json_node_get_array(tasks_node);
            guint length = json_array_get_length(array);
            for (guint i = 0; i < length; i++) {
                JsonNode *item = json_array_get_element(array, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *obj = json_node_get_object(item);
                const char *name = json_object_get_string_member_with_default(
                    obj, "name", "");
                const char *path = json_object_get_string_member_with_default(
                    obj, "path", "");
                if (path[0] == '\0') {
                    path = name;
                }
                if (path[0] == '\0') {
                    continue;
                }
                RhGradleTask *task = g_new0(RhGradleTask, 1);
                task->path = g_strdup(path);
                task->name = g_strdup(name);
                task->description = g_strdup(
                    json_object_get_string_member_with_default(
                        obj, "description", ""));
                task->group = g_strdup(
                    json_object_get_string_member_with_default(
                        obj, "group", ""));
                g_ptr_array_add(tasks, task);
            }
        }
    }
    if (json_object_has_member(project, "children")) {
        JsonNode *children_node = json_object_get_member(project, "children");
        if (JSON_NODE_HOLDS_ARRAY(children_node)) {
            JsonArray *children = json_node_get_array(children_node);
            guint length = json_array_get_length(children);
            for (guint i = 0; i < length; i++) {
                collect_gradle_tasks(tasks,
                                     json_array_get_element(children, i));
            }
        }
    }
}

typedef struct {
    RhApp *app;
    char *project;
    gboolean show_picker;
} SyncContext;

static void sync_request_finished(RhApp *self) {
    if (self->sync_inflight > 0) {
        self->sync_inflight--;
    }
    self->syncing = self->sync_inflight > 0;
}

static void on_sync_response(RhEngine *engine, gboolean ok, JsonNode *result,
                             const char *error_message, gpointer user_data) {
    (void)engine;
    SyncContext *ctx = user_data;
    RhApp *self = ctx->app;
    gboolean stale = g_strcmp0(ctx->project, project_root(self)) != 0;
    gboolean show_picker = ctx->show_picker;
    g_free(ctx->project);
    g_free(ctx);
    sync_request_finished(self);
    if (!ok) {
        on_engine_response_error(self, "Gradle sync", error_message);
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
        on_engine_response_error(self, "Gradle sync", "malformed result");
        return;
    }
    if (stale) {
        append_output(self, "==> Ignored stale Gradle sync result");
        update_status(self);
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
    if (self->gradle_tasks != NULL) {
        g_ptr_array_set_size(self->gradle_tasks, 0);
    }
    JsonNode *project_node = project != NULL
        ? json_object_get_member(obj, "project") : NULL;
    if (self->project_model != NULL) {
        json_node_free(self->project_model);
        self->project_model = NULL;
    }
    if (project_node != NULL) {
        self->project_model = json_node_copy(project_node);
    }
    if (self->gradle_tasks != NULL && project_node != NULL) {
        collect_gradle_tasks(self->gradle_tasks, project_node);
    }
    guint task_count = self->gradle_tasks != NULL
                           ? self->gradle_tasks->len : 0;
    GString *msg = g_string_new("==> Gradle sync complete: ");
    g_string_append_printf(msg, "%s (Gradle %s, %u task%s)",
                           name, version, task_count,
                           task_count == 1 ? "" : "s");
    append_output(self, msg->str);
    g_string_free(msg, TRUE);
    update_status(self);
    if (self->lsp != NULL) {
        rh_lsp_bridge_import_projects(self->lsp);
    }
    if (show_picker) {
        present_gradle_task_picker(self);
    }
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

static gboolean start_gradle_sync(RhApp *self) {
    const char *root = project_root(self);
    if (root == NULL) {
        self->open_task_picker_after_sync = FALSE;
        append_output(self, "==> Open a project or folder before syncing Gradle");
        return FALSE;
    }
    if (!ensure_engine(self)) {
        self->open_task_picker_after_sync = FALSE;
        return FALSE;
    }
    JsonObject *params = build_gradle_params(self);
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    GError *error = NULL;
    SyncContext *ctx = g_new0(SyncContext, 1);
    ctx->app = self;
    ctx->project = g_strdup(root);
    ctx->show_picker = self->open_task_picker_after_sync;
    self->open_task_picker_after_sync = FALSE;
    self->sync_inflight++;
    self->syncing = TRUE;
    gboolean ok = rh_engine_call(self->engine, "gradle.sync", node,
                                 on_sync_response, ctx, &error) != 0;
    json_node_free(node);
    if (!ok) {
        sync_request_finished(self);
        g_free(ctx->project);
        g_free(ctx);
        on_engine_response_error(self, "Gradle sync",
                                 error != NULL ? error->message
                                               : "engine call failed");
    } else {
        append_output(self, "==> Syncing Gradle project\xE2\x80\xA6");
    }
    g_clear_error(&error);
    update_status(self);
    return ok;
}

static void json_array_add_string(JsonArray *array, const char *value) {
    JsonNode *item = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(item, value != NULL ? value : "");
    json_array_add_element(array, item);
}

static void start_gradle_task(RhApp *self, const char *task_text,
                              const char *args_text) {
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Gradle");
        return;
    }
    char *clean_tasks = rh_strdup_trim(task_text != NULL ? task_text : "");
    char *clean_args = rh_strdup_trim(args_text != NULL ? args_text : "");
    GError *parse_error = NULL;
    GPtrArray *task_tokens = rh_argv_split(clean_tasks, &parse_error);
    if (task_tokens == NULL) {
        char *msg = g_strdup_printf("==> Invalid Gradle tasks: %s",
                                     parse_error != NULL
                                         ? parse_error->message : "parse error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&parse_error);
        g_free(clean_tasks);
        g_free(clean_args);
        return;
    }
    if (task_tokens->len == 0) {
        append_output(self, "==> Enter at least one Gradle task");
        g_ptr_array_unref(task_tokens);
        g_free(clean_tasks);
        g_free(clean_args);
        return;
    }
    GPtrArray *arg_tokens = rh_argv_split(clean_args, &parse_error);
    if (arg_tokens == NULL) {
        char *msg = g_strdup_printf("==> Invalid Gradle arguments: %s",
                                     parse_error != NULL
                                         ? parse_error->message : "parse error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&parse_error);
        g_ptr_array_unref(task_tokens);
        g_free(clean_tasks);
        g_free(clean_args);
        return;
    }
    if (g_strcmp0(rh_settings_get_gradle_last_task(self->settings),
                  clean_tasks) != 0 ||
        g_strcmp0(rh_settings_get_gradle_last_args(self->settings),
                  clean_args) != 0) {
        rh_settings_set_gradle_last_task(self->settings, clean_tasks);
        rh_settings_set_gradle_last_args(self->settings, clean_args);
        save_settings_file(self);
    }
    if (!ensure_engine(self)) {
        g_ptr_array_unref(task_tokens);
        g_ptr_array_unref(arg_tokens);
        g_free(clean_tasks);
        g_free(clean_args);
        return;
    }
    JsonObject *params = build_gradle_params(self);
    JsonArray *tasks = json_array_new();
    for (guint i = 0; i < task_tokens->len; i++) {
        json_array_add_string(tasks, g_ptr_array_index(task_tokens, i));
    }
    JsonNode *tasks_node = json_node_alloc();
    json_node_init_array(tasks_node, tasks);
    json_array_unref(tasks);
    json_object_set_member(params, "tasks", json_node_copy(tasks_node));
    json_node_free(tasks_node);
    if (arg_tokens->len > 0) {
        JsonArray *args = json_array_new();
        for (guint i = 0; i < arg_tokens->len; i++) {
            json_array_add_string(args, g_ptr_array_index(arg_tokens, i));
        }
        JsonNode *args_node = json_node_alloc();
        json_node_init_array(args_node, args);
        json_array_unref(args);
        json_object_set_member(params, "args", json_node_copy(args_node));
        json_node_free(args_node);
    }
    g_ptr_array_unref(task_tokens);
    g_ptr_array_unref(arg_tokens);
    g_free(clean_tasks);
    g_free(clean_args);

    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);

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
    RhApp *self = tab->app;
    refresh_tab_label(self, tab);
    rh_lsp_bridge_document_changed(self->lsp, editor);
    const char *path = rh_editor_get_path(editor);
    if (path != NULL && path[0] != '\0' && active_tab(self) == tab) {
        g_free(self->last_edit_path);
        self->last_edit_path = g_strdup(path);
        self->last_edit_offset = rh_editor_get_cursor_offset(editor);
    }
    if (self->outline_panel != NULL && active_tab(self) == tab) {
        rh_outline_panel_refresh(self->outline_panel);
    }
}

static gboolean on_highlight_trigger_timeout(gpointer user_data) {
    RhApp *self = user_data;
    self->highlight_trigger_source = 0;
    RhEditor *editor = active_editor(self);
    if (editor == NULL || !rh_lsp_bridge_is_ready(self->lsp) ||
        !editor_is_java_source(editor)) {
        return G_SOURCE_REMOVE;
    }
    rh_lsp_bridge_document_highlights(self->lsp, editor);
    return G_SOURCE_REMOVE;
}

static void schedule_document_highlight(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    if (self->highlight_trigger_source != 0) {
        g_source_remove(self->highlight_trigger_source);
        self->highlight_trigger_source = 0;
    }
    if (!rh_lsp_bridge_is_ready(self->lsp) ||
        !editor_is_java_source(editor)) {
        return;
    }
    self->highlight_trigger_source = g_timeout_add(
        170, on_highlight_trigger_timeout, self);
}

static void on_editor_cursor(RhEditor *editor, int line, int column,
                             gpointer user_data) {
    RhEditorTab *tab = user_data;
    RhApp *self = tab->app;
    if (active_tab(self) != tab) {
        return;
    }
    char text[64];
    g_snprintf(text, sizeof(text), "Ln %d, Col %d", line, column);
    gtk_label_set_text(GTK_LABEL(self->status_cursor), text);
    update_status(self);
    schedule_document_highlight(self, editor);
    if (self->outline_panel != NULL) {
        rh_outline_panel_set_cursor_line(self->outline_panel, line);
    }
}

static void update_empty_state(RhApp *self) {
    gboolean has_tabs = self->tabs->len > 0;
    gtk_stack_set_visible_child_name(
        GTK_STACK(self->editor_stack), has_tabs ? "editor" : "empty");
    if (!has_tabs && project_root(self) != NULL) {
        gtk_label_set_text(
            GTK_LABEL(self->empty_label),
            "Select a file in the project tree or press Ctrl+Shift+O to open a file.");
    } else if (!has_tabs) {
        gtk_label_set_text(
            GTK_LABEL(self->empty_label),
            "Welcome to ReichIDE\nOpen a workspace or project (Ctrl+O) to get started.");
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
    } else {
        const char *root = project_root(self);
        if (root != NULL) {
            char *full = g_strdup_printf("%s — %s", rh_path_basename(root),
                                         RH_APP_NAME);
            gtk_window_set_title(self->window, full);
            g_free(full);
        } else {
            gtk_window_set_title(self->window, RH_APP_NAME);
        }
    }
}

static void update_status(RhApp *self) {
    if (self->status_workspace == NULL) {
        return;
    }
    const char *root = project_root(self);
    gtk_label_set_text(GTK_LABEL(self->status_workspace),
                       root != NULL ? root : "No folder");
    if (self->status_engine != NULL) {
        const char *text = engine_state_text(self);
        if (self->syncing) {
            text = "Engine: syncing Gradle…";
        }
        gtk_label_set_text(GTK_LABEL(self->status_engine), text);
    }
    if (self->status_build != NULL) {
        gtk_label_set_text(GTK_LABEL(self->status_build),
                           self->build_status_text != NULL
                               ? self->build_status_text : "Build: idle");
    }
    if (self->status_java != NULL) {
        char text[48];
        g_snprintf(text, sizeof(text), "Java %s",
                   rh_settings_get_java_compliance(self->settings));
        gtk_label_set_text(GTK_LABEL(self->status_java), text);
    }
    if (self->status_tests != NULL) {
        gtk_label_set_text(GTK_LABEL(self->status_tests),
                           self->test_status_text != NULL
                               ? self->test_status_text : "Tests: idle");
    }
    if (self->status_encoding != NULL) {
        RhEditor *editor = active_editor(self);
        const char *eol = "LF";
        if (editor != NULL) {
            char *text = rh_editor_get_text(editor, NULL);
            if (text != NULL && strstr(text, "\r\n") != NULL) {
                eol = "CRLF";
            }
            g_free(text);
        }
        char text[64];
        g_snprintf(text, sizeof(text), "UTF-8 · %s · %d pt", eol,
                   rh_settings_get_font_size(self->settings));
        gtk_label_set_text(GTK_LABEL(self->status_encoding), text);
    }
}

/* Free editor resources after its page widget has been unparented. */
static void destroy_tab(RhApp *self, RhEditorTab *tab, gboolean free_editor) {
    if (tab == NULL) {
        return;
    }
    if (self->completion_trigger_source != 0) {
        g_source_remove(self->completion_trigger_source);
        self->completion_trigger_source = 0;
    }
    app_cancel_signature_timer(self);
    if (self->completion_pending_editor == tab->editor) {
        self->completion_pending_editor = NULL;
        self->completion_pending_offset = -1;
        self->completion_manual_request = FALSE;
    }
    if (self->pending_save_editor == tab->editor) {
        self->pending_save_editor = NULL;
        self->pending_save_stage = 0;
    }
    if (self->code_lens_editor == tab->editor) {
        self->code_lens_editor = NULL;
    }
    app_clear_completion_result(self);
    rh_lsp_bridge_close_document(self->lsp, tab->editor);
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
    refresh_editor_panels(self);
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

static void on_context_popover_closed(GtkPopover *popover, gpointer user_data) {
    (void)user_data;
    gtk_widget_unparent(GTK_WIDGET(popover));
}

static void on_editor_context_menu(GtkGestureClick *gesture, int n_press,
                                   double x, double y, gpointer user_data) {
    (void)n_press;
    RhApp *self = user_data;
    GtkWidget *widget = gtk_event_controller_get_widget(
        GTK_EVENT_CONTROLLER(gesture));
    if (self == NULL || widget == NULL) {
        return;
    }
    GMenu *menu = g_menu_new();
    static const struct {
        const char *label;
        const char *action;
    } items[] = {
        {"Go to Definition", "app.java-definition"},
        {"Go to Declaration", "app.java-declaration"},
        {"Find References", "app.java-references"},
        {"Implementations", "app.java-implementation"},
        {"Peek Definition", "app.java-peek-definition"},
        {"Peek References", "app.java-peek-references"},
        {"Rename Symbol…", "app.java-rename"},
        {"Show Hover / Javadoc", "app.java-hover"},
        {"Signature Help", "app.java-signature"},
        {"Code Actions…", "app.java-code-actions"},
        {"Source Actions…", "app.java-source-actions"},
        {"Refactor…", "app.java-refactor-actions"},
        {"Quick Assist / Quick Fix…", "app.java-quick-assist"},
        {"Surround With…", "app.java-surround"},
        {"Format Document", "app.java-format"},
        {"Format Selection / Line", "app.java-format-range"},
        {"Organize Imports", "app.java-organize-imports"},
        {"Toggle Fold", "app.java-fold-toggle"},
        {"Highlight Occurrences", "app.java-highlight"},
        {"Compare with Local History…", "app.compare-history"},
        {"Run JUnit Test at Cursor", "app.run-test-at-cursor"},
        {"Debug JUnit Test at Cursor", "app.debug-test-at-cursor"},
    };
    GMenu *section1 = g_menu_new();
    for (size_t i = 0; i < 8; i++) {
        g_menu_append(section1, items[i].label, items[i].action);
    }
    g_menu_append_section(menu, NULL, G_MENU_MODEL(section1));
    GMenu *section2 = g_menu_new();
    for (size_t i = 8; i < 15; i++) {
        g_menu_append(section2, items[i].label, items[i].action);
    }
    g_menu_append_section(menu, NULL, G_MENU_MODEL(section2));
    GMenu *section3 = g_menu_new();
    for (size_t i = 15; i < G_N_ELEMENTS(items); i++) {
        g_menu_append(section3, items[i].label, items[i].action);
    }
    g_menu_append_section(menu, NULL, G_MENU_MODEL(section3));
    GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(section1);
    g_object_unref(section2);
    g_object_unref(section3);
    g_object_unref(menu);
    gtk_widget_set_parent(popover, widget);
    GdkRectangle rect = {(int)x, (int)y, 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rect);
    g_signal_connect(popover, "closed",
                     G_CALLBACK(on_context_popover_closed), NULL);
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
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
    rh_editor_set_edit_callback(editor, on_editor_edit, tab);
    rh_editor_set_cursor_callback(editor, on_editor_cursor, tab);
    rh_editor_set_hover_callback(editor, on_editor_hover, tab);
    rh_editor_set_hover_action_callback(editor, on_editor_hover_action, self);
    rh_editor_set_ctrl_click_callback(editor, on_editor_ctrl_click, self);
    rh_editor_set_overlay_host(editor, self->window_overlay);
    rh_editor_set_completion_select_callback(editor, on_completion_select, self);
    GtkGesture *context_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(context_click),
                                  GDK_BUTTON_SECONDARY);
    g_signal_connect(context_click, "pressed",
                     G_CALLBACK(on_editor_context_menu), self);
    gtk_widget_add_controller(rh_editor_get_widget(editor),
                              GTK_EVENT_CONTROLLER(context_click));
    refresh_tab_label(self, tab);
    update_empty_state(self);
    rh_editor_focus(editor);
    refresh_editor_panels(self);
    refresh_editor_breakpoint_markers(self, editor);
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
    if (g_str_has_suffix(canonical, ".jar") ||
        g_str_has_suffix(canonical, ".zip") ||
        g_str_has_suffix(canonical, ".war") ||
        g_str_has_suffix(canonical, ".ear")) {
        rh_jar_viewer_present(self->window, canonical);
        g_free(canonical);
        return;
    }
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
    rh_lsp_bridge_open_document(self->lsp, editor);
    g_free(canonical);
}

static void nav_entry_free(gpointer data) {
    NavEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->path);
    g_free(entry);
}

static void nav_record(RhApp *self, const char *path, int offset) {
    if (self == NULL || self->nav_history == NULL || path == NULL ||
        path[0] == '\0' || self->nav_navigating) {
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    if (self->nav_index >= 0 &&
        (guint)self->nav_index < self->nav_history->len) {
        NavEntry *cur = g_ptr_array_index(self->nav_history,
                                          (guint)self->nav_index);
        if (g_strcmp0(cur->path, canonical) == 0 && cur->offset == offset) {
            g_free(canonical);
            return;
        }
    }
    while ((int)self->nav_history->len > self->nav_index + 1) {
        g_ptr_array_remove_index(self->nav_history,
                                 self->nav_history->len - 1);
    }
    NavEntry *entry = g_new0(NavEntry, 1);
    entry->path = canonical;
    entry->offset = MAX(0, offset);
    g_ptr_array_add(self->nav_history, entry);
    if (self->nav_history->len > 60) {
        g_ptr_array_remove_index(self->nav_history, 0);
    }
    self->nav_index = (int)self->nav_history->len - 1;
}

static void nav_record_editor(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path != NULL && path[0] != '\0') {
        nav_record(self, path, rh_editor_get_cursor_offset(editor));
    }
}

static void navigate_to_path(RhApp *self, const char *path, int line,
                             int character, gboolean record_history) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    open_file(self, path);
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    int offset = rh_editor_offset_from_lsp(editor, MAX(0, line),
                                           MAX(0, character));
    if (offset >= 0) {
        rh_editor_set_cursor_offset(editor, offset);
    }
    rh_editor_focus(editor);
    if (record_history) {
        nav_record(self, path, rh_editor_get_cursor_offset(editor));
    }
}

static void on_open_file_chosen(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (path != NULL) {
        open_file(self, path);
    }
}

static void action_open_file(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    RhFileChooserOptions opts = {
        .title = "Open File",
        .accept_label = "Open",
        .mode = RH_FILE_CHOOSER_OPEN_FILE,
        .initial_folder = root != NULL &&
                                  g_file_test(root, G_FILE_TEST_IS_DIR)
                              ? root
                              : NULL,
    };
    rh_file_chooser_present(self->window, &opts, on_open_file_chosen, self);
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

static void on_save_dialog_chosen(const char *path, gpointer user_data) {
    SaveAsContext *ctx = user_data;
    RhApp *self = ctx->app;
    RhEditorTab *tab = ctx->tab;
    g_free(ctx);
    if (path == NULL) {
        if (tab != NULL) {
            tab->close_after_save = FALSE;
        }
        return;
    }
    if (tab == NULL || tab_for_editor(self, tab->editor) == NULL) {
        return;
    }
    /* Save As changes the document URI; detach the old LSP document so the
     * new path opens under its canonical URI. */
    rh_lsp_bridge_close_document(self->lsp, tab->editor);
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
        rh_lsp_bridge_document_saved(self->lsp, tab->editor);
        if (g_str_has_suffix(path, ".java")) {
            rh_lsp_bridge_open_document(self->lsp, tab->editor);
        }
        if (tab->close_after_save) {
            tab->close_after_save = FALSE;
            destroy_tab(self, tab, TRUE);
        }
    }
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
    const char *current = rh_editor_get_path(editor);
    const char *initial_name = current != NULL && current[0] != '\0'
                                   ? rh_path_basename(current)
                                   : "Untitled.java";
    char *initial_folder = NULL;
    if (current != NULL && current[0] != '\0') {
        initial_folder = rh_path_dirname(current);
    } else {
        const char *root = project_root(self);
        if (root != NULL && g_file_test(root, G_FILE_TEST_IS_DIR)) {
            initial_folder = g_strdup(root);
        } else {
            if (!rh_ensure_default_workspace_dir(&initial_folder, NULL) ||
                initial_folder == NULL) {
                g_clear_pointer(&initial_folder, g_free);
                initial_folder = g_strdup(g_get_home_dir());
            }
        }
    }
    RhFileChooserOptions opts = {
        .title = "Save File As",
        .accept_label = "Save",
        .mode = RH_FILE_CHOOSER_SAVE_FILE,
        .initial_folder = initial_folder,
        .initial_name = initial_name,
    };
    SaveAsContext *ctx = g_new0(SaveAsContext, 1);
    ctx->app = self;
    ctx->tab = tab;
    rh_file_chooser_present(self->window, &opts, on_save_dialog_chosen, ctx);
    g_free(initial_folder);
}

static gboolean apply_save_cleanup(RhApp *self, RhEditor *editor) {
    gboolean cleanup = rh_settings_get_cleanup_on_save(self->settings);
    gboolean trim = rh_settings_get_trim_whitespace_on_save(self->settings);
    gboolean newline = rh_settings_get_final_newline_on_save(self->settings);
    if (!trim && !newline && !cleanup) {
        return FALSE;
    }
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return FALSE;
    }
    char *next = cleanup
        ? rh_cleanup_apply_profile(text,
                                   rh_settings_get_cleanup_profile(self->settings))
        : g_strdup(text);
    if (trim) {
        char *trimmed = rh_cleanup_trim_trailing_whitespace(next);
        g_free(next);
        next = trimmed;
    }
    if (newline) {
        char *with_nl = rh_cleanup_ensure_final_newline(next);
        g_free(next);
        next = with_nl;
    }
    gboolean changed = g_strcmp0(text, next) != 0;
    if (changed) {
        int cursor = rh_editor_get_cursor_offset(editor);
        int old_count = (int)g_utf8_strlen(text, -1);
        int new_count = (int)g_utf8_strlen(next, -1);
        rh_editor_replace_range(editor, 0, old_count, next);
        rh_editor_set_cursor_offset(editor, MIN(cursor, new_count));
    }
    g_free(text);
    g_free(next);
    return changed;
}

static void save_editor_internal(RhApp *self, RhEditor *editor,
                                 gboolean run_actions) {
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
    if (run_actions) {
        apply_save_cleanup(self, editor);
        /* Snapshot the previous on-disk version for local history/diff. */
        char *old_content = NULL;
        gsize old_len = 0;
        if (g_file_test(path, G_FILE_TEST_IS_REGULAR) &&
            g_file_get_contents(path, &old_content, &old_len, NULL)) {
            GError *hist_error = NULL;
            rh_history_save(path, old_content, 0, NULL, &hist_error);
            g_clear_error(&hist_error);
            g_free(old_content);
        }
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
        return;
    }
    rh_lsp_bridge_document_saved(self->lsp, editor);
    RhEditorTab *tab = tab_for_editor(self, editor);
    if (tab != NULL) {
        refresh_tab_label(self, tab);
    }
    if (run_actions && editor_is_java_source(editor) &&
        rh_lsp_bridge_is_ready(self->lsp)) {
        gboolean format = rh_settings_get_format_on_save(self->settings);
        gboolean organize =
            rh_settings_get_organize_imports_on_save(self->settings);
        gboolean cleanup = rh_settings_get_cleanup_on_save(self->settings);
        if (format || organize || cleanup) {
            self->pending_save_editor = editor;
            if (format) {
                self->pending_save_stage = 1;
                rh_lsp_bridge_format(self->lsp, editor);
            } else if (organize) {
                self->pending_save_stage = 2;
                rh_lsp_bridge_organize_imports(self->lsp, editor);
            } else {
                self->pending_save_stage = 3;
                rh_lsp_bridge_cleanup(self->lsp, editor);
            }
        }
    }
}

static void save_editor(RhApp *self, RhEditor *editor) {
    save_editor_internal(self, editor, TRUE);
}

static void on_lsp_document_edited(RhEditor *editor, const char *source,
                                   gpointer user_data) {
    RhApp *self = user_data;
    (void)source;
    if (self == NULL || editor == NULL || editor != self->pending_save_editor ||
        self->pending_save_stage == 0) {
        return;
    }
    if (self->pending_save_stage == 1) {
        if (rh_settings_get_organize_imports_on_save(self->settings)) {
            self->pending_save_stage = 2;
            rh_lsp_bridge_organize_imports(self->lsp, editor);
            return;
        }
        if (rh_settings_get_cleanup_on_save(self->settings)) {
            self->pending_save_stage = 3;
            rh_lsp_bridge_cleanup(self->lsp, editor);
            return;
        }
        self->pending_save_editor = NULL;
        self->pending_save_stage = 0;
        save_editor_internal(self, editor, FALSE);
        return;
    }
    if (self->pending_save_stage == 2) {
        if (rh_settings_get_cleanup_on_save(self->settings)) {
            self->pending_save_stage = 3;
            rh_lsp_bridge_cleanup(self->lsp, editor);
            return;
        }
        self->pending_save_editor = NULL;
        self->pending_save_stage = 0;
        save_editor_internal(self, editor, FALSE);
        return;
    }
    if (self->pending_save_stage == 3) {
        self->pending_save_editor = NULL;
        self->pending_save_stage = 0;
        save_editor_internal(self, editor, FALSE);
    }
}

/* ---- workspace / project model --------------------------------------- */

static void save_workspace_projects(RhApp *self) {
    if (self == NULL || self->workspace == NULL || self->projects == NULL) {
        return;
    }
    GError *error = NULL;
    if (!rh_projects_save(self->projects, self->workspace, &error)) {
        GString *msg = g_string_new("==> Cannot save workspace projects: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
    }
}

static void sync_project_selector(RhApp *self, gboolean rebuild) {
    if (self == NULL || self->project_selector == NULL) {
        return;
    }
    if (rebuild) {
        rh_project_selector_set_projects(self->project_selector,
                                         self->projects);
    }
    rh_project_selector_set_active(self->project_selector,
                                   self->active_project);
}

/* Refresh the active project's context (tree, search/problems roots, terminal
 * cwd, LSP) after a project or workspace switch. */
static void apply_active_project_context(RhApp *self, gboolean changed,
                                         gboolean auto_sync) {
    const char *root = project_root(self);
    if (root == NULL) {
        return;
    }
    if (changed) {
        if (self->agent_panel != NULL) {
            agent_stop(self);
            rh_agent_panel_clear(self->agent_panel);
        }
        if (self->gradle_tasks != NULL) {
            g_ptr_array_set_size(self->gradle_tasks, 0);
        }
        self->open_task_picker_after_sync = FALSE;
        if (self->problems_panel != NULL) {
            rh_problems_panel_clear(self->problems_panel);
        }
    }
    if (self->search_panel != NULL) {
        rh_search_panel_set_workspace(self->search_panel, root);
    }
    if (self->problems_panel != NULL) {
        rh_problems_panel_set_root(self->problems_panel, root);
    }
    if (self->tasks_panel != NULL) {
        refresh_tasks_panel(self);
    }
    if (self->tests_panel != NULL) {
        refresh_tests_panel(self);
    }
    if (self->terminal_panel != NULL) {
        rh_terminal_panel_set_cwd(self->terminal_panel, root);
    }
    reload_project_tree(self);
    update_window_title(self);
    update_status(self);
    update_empty_state(self);
    if (changed && self->lsp != NULL && !self->smoke && ensure_engine(self)) {
        rh_lsp_bridge_restart(self->lsp, root, self->settings);
    }
    if (changed && auto_sync && !self->smoke &&
        rh_project_is_gradle(root)) {
        start_gradle_sync(self);
    }
}

static void set_active_project(RhApp *self, const char *path,
                               gboolean auto_sync) {
    if (self == NULL || self->workspace == NULL || self->projects == NULL) {
        return;
    }
    if (!rh_projects_set_active(self->projects, self->workspace, path)) {
        if (path != NULL) {
            char *msg = g_strdup_printf(
                "==> Unknown project in workspace: %s", path);
            append_output(self, msg);
            g_free(msg);
        }
        return;
    }
    const char *active = rh_projects_get_active(self->projects);
    gboolean changed = g_strcmp0(self->active_project, active) != 0;
    if (changed) {
        g_free(self->active_project);
        self->active_project = active != NULL ? g_strdup(active) : NULL;
    }
    save_workspace_projects(self);
    sync_project_selector(self, FALSE);
    if (changed) {
        apply_active_project_context(self, TRUE, auto_sync);
    }
}

static void open_workspace_project(RhApp *self, const char *path,
                                   const char *prefer_project,
                                   gboolean auto_sync) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        append_output(self, "==> Choose a workspace folder");
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    if (!g_file_test(canonical, G_FILE_TEST_IS_DIR)) {
        GString *msg = g_string_new("==> Cannot open workspace ");
        g_string_append(msg, canonical);
        g_string_append(msg, ": not a directory");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_free(canonical);
        return;
    }
    RhProjectList *projects = rh_projects_new();
    GError *error = NULL;
    if (!rh_projects_load(projects, canonical, &error)) {
        GString *msg = g_string_new("==> Cannot load workspace projects: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        rh_projects_free(projects);
        g_free(canonical);
        return;
    }
    rh_projects_discover(projects, canonical);
    char *chosen = NULL;
    if (prefer_project != NULL && prefer_project[0] != '\0') {
        char *pref = g_path_is_absolute(prefer_project)
                         ? g_strdup(prefer_project)
                         : g_build_filename(canonical, prefer_project, NULL);
        if (rh_projects_set_active(projects, canonical, pref)) {
            const char *active = rh_projects_get_active(projects);
            if (active != NULL) {
                chosen = g_strdup(active);
            }
        }
        g_free(pref);
    }
    if (chosen == NULL) {
        const char *active = rh_projects_get_active(projects);
        if (active != NULL) {
            chosen = g_strdup(active);
        } else if (rh_projects_count(projects) > 0 &&
                   rh_projects_set_active(projects, canonical,
                                          rh_projects_get_first(projects))) {
            const char *first = rh_projects_get_active(projects);
            if (first != NULL) {
                chosen = g_strdup(first);
            }
        }
    }
    gboolean workspace_changed = self->workspace == NULL ||
                                 g_strcmp0(self->workspace, canonical) != 0;
    gboolean active_changed = self->active_project == NULL
                                  ? chosen != NULL
                                  : g_strcmp0(self->active_project, chosen) != 0;
    g_free(self->workspace);
    self->workspace = canonical; /* take ownership */
    if (self->projects != NULL) {
        rh_projects_free(self->projects);
    }
    self->projects = projects;
    g_free(self->active_project);
    self->active_project = chosen;
    chosen = NULL; /* ownership transferred to self->active_project */
    sync_project_selector(self, TRUE);
    save_workspace_projects(self);
    if (workspace_changed) {
        rh_settings_set_last_workspace(self->settings, self->workspace);
        char *settings_path = rh_settings_default_path();
        GError *save_error = NULL;
        if (!rh_settings_save(self->settings, settings_path, &save_error)) {
            g_clear_error(&save_error);
        }
        g_free(settings_path);
    }
    if (workspace_changed || active_changed) {
        const char *root = project_root(self);
        if (root != NULL && self->agent_panel != NULL) {
            agent_stop(self);
            rh_agent_panel_clear(self->agent_panel);
        }
        if (self->gradle_tasks != NULL) {
            g_ptr_array_set_size(self->gradle_tasks, 0);
        }
        self->open_task_picker_after_sync = FALSE;
    }
    apply_active_project_context(self, workspace_changed || active_changed,
                                 auto_sync);
    if (workspace_changed || active_changed) {
        char *base = g_strdup(rh_path_basename(self->workspace));
        char *msg = g_strdup_printf("==> Workspace opened: %s%s%s", base,
                                    self->active_project != NULL ? " \xE2\x80\x94 active project " : "",
                                    self->active_project != NULL
                                        ? rh_path_basename(self->active_project)
                                        : "");
        append_output(self, msg);
        g_free(msg);
        g_free(base);
    }
    g_free(chosen);
}

static void open_project_folder(RhApp *self, const char *path,
                                gboolean auto_sync) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    if (!g_file_test(canonical, G_FILE_TEST_IS_DIR)) {
        GString *msg = g_string_new("==> Cannot open project ");
        g_string_append(msg, canonical);
        g_string_append(msg, ": not a directory");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_free(canonical);
        return;
    }
    if (self->workspace == NULL) {
        open_workspace_project(self, canonical, canonical, auto_sync);
        g_free(canonical);
        return;
    }
    if (self->projects == NULL) {
        self->projects = rh_projects_new();
    }
    GError *error = NULL;
    if (!rh_projects_add(self->projects, self->workspace, canonical,
                         &error)) {
        GString *msg = g_string_new("==> Cannot open project: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        g_free(canonical);
        return;
    }
    save_workspace_projects(self);
    sync_project_selector(self, TRUE);
    set_active_project(self, canonical, auto_sync);
    char *msg = g_strdup_printf("==> Opened project %s",
                                rh_path_basename(canonical));
    append_output(self, msg);
    g_free(msg);
    g_free(canonical);
}

static char *find_first_java_file(const RhNode *node) {
    if (node == NULL) {
        return NULL;
    }
    if (rh_node_kind(node) == RH_NODE_DIR) {
        GPtrArray *children = rh_node_children(node);
        if (children == NULL) {
            return NULL;
        }
        for (guint i = 0; i < children->len; i++) {
            char *found = find_first_java_file(g_ptr_array_index(children, i));
            if (found != NULL) {
                return found;
            }
        }
        return NULL;
    }
    if (rh_node_kind(node) == RH_NODE_FILE &&
        g_str_has_suffix(rh_node_name(node), ".java")) {
        return g_strdup(rh_node_path(node));
    }
    return NULL;
}

static void on_new_project_created(const char *project_dir,
                                   const char *location,
                                   gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || project_dir == NULL || location == NULL) {
        return;
    }
    char *loc = g_canonicalize_filename(location, NULL);
    gboolean keep_workspace = self->workspace != NULL &&
                              rh_fileops_path_within(self->workspace, loc);
    if (!keep_workspace) {
        open_workspace_project(self, loc, NULL, FALSE);
    }
    if (self->projects != NULL && self->workspace != NULL &&
        rh_fileops_path_within(self->workspace, project_dir)) {
        GError *error = NULL;
        if (!rh_projects_add(self->projects, self->workspace, project_dir,
                             &error)) {
            GString *msg = g_string_new("==> Cannot register project: ");
            g_string_append(msg, error != NULL ? error->message
                                               : "unknown error");
            append_output(self, msg->str);
            g_string_free(msg, TRUE);
            g_clear_error(&error);
        } else {
            save_workspace_projects(self);
            sync_project_selector(self, TRUE);
            set_active_project(self, project_dir, FALSE);
        }
    }
    RhScanOptions scan_opts = rh_scan_options_default();
    GError *scan_error = NULL;
    RhNode *root = rh_workspace_scan(project_dir, &scan_opts, &scan_error);
    if (root != NULL) {
        char *sample = find_first_java_file(root);
        rh_workspace_free(root);
        if (sample != NULL) {
            open_file(self, sample);
            g_free(sample);
        }
    }
    g_clear_error(&scan_error);
    char *msg = g_strdup_printf("==> Created project %s",
                                rh_path_basename(project_dir));
    append_output(self, msg);
    g_free(msg);
    const char *root_path = project_root(self);
    if (!self->smoke && root_path != NULL &&
        rh_project_is_gradle(root_path)) {
        start_gradle_sync(self);
    }
    g_free(loc);
}

static void on_import_project_imported(const char *project_dir,
                                       gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || project_dir == NULL ||
        self->workspace == NULL) {
        return;
    }
    if (self->projects == NULL) {
        self->projects = rh_projects_new();
    }
    GError *error = NULL;
    if (!rh_projects_add(self->projects, self->workspace, project_dir,
                         &error)) {
        GString *msg = g_string_new("==> Cannot register imported project: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        return;
    }
    save_workspace_projects(self);
    sync_project_selector(self, TRUE);
    set_active_project(self, project_dir, FALSE);
    char *msg = g_strdup_printf("==> Imported project %s",
                                rh_path_basename(project_dir));
    append_output(self, msg);
    g_free(msg);
    const char *root = project_root(self);
    if (!self->smoke && root != NULL && rh_project_is_gradle(root)) {
        start_gradle_sync(self);
    }
}

static void on_open_workspace_chosen(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (path != NULL) {
        open_workspace_project(self, path, NULL, TRUE);
    }
}

static void action_open_folder(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *initial = self->workspace != NULL &&
                                  g_file_test(self->workspace,
                                              G_FILE_TEST_IS_DIR)
                              ? self->workspace
                              : NULL;
    RhFileChooserOptions opts = {
        .title = "Open Workspace",
        .accept_label = "Open Workspace",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_open_workspace_chosen,
                            self);
}

static void on_open_project_chosen(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (path != NULL) {
        open_project_folder(self, path, TRUE);
    }
}

static void action_open_project(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *initial = self->workspace != NULL &&
                                  g_file_test(self->workspace,
                                              G_FILE_TEST_IS_DIR)
                              ? self->workspace
                              : NULL;
    RhFileChooserOptions opts = {
        .title = "Open Project",
        .accept_label = "Open Project",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(self->window, &opts, on_open_project_chosen,
                            self);
}

static void action_new_project(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *default_location = self->workspace;
    rh_new_project_dialog_present(self->window, default_location,
                                  on_new_project_created, self);
}

static void action_import_project(GSimpleAction *action,
                                  GVariant *parameter, gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (self->workspace == NULL) {
        append_output(self,
                      "==> Open or create a workspace before importing a project");
        show_workspace_launcher(self);
        return;
    }
    rh_import_project_dialog_present(self->window, self->workspace,
                                     on_import_project_imported, self);
}

static void on_launcher_open_workspace(const char *folder, gpointer user_data) {
    open_workspace_project(user_data, folder, NULL, TRUE);
}

static void on_launcher_new_project(const char *initial_location,
                                    gpointer user_data) {
    RhApp *self = user_data;
    rh_new_project_dialog_present(self->window, initial_location,
                                  on_new_project_created, self);
}

static void on_launcher_open_project(const char *folder, gpointer user_data) {
    open_project_folder(user_data, folder, TRUE);
}

static gboolean on_show_launcher_timeout(gpointer user_data) {
    RhApp *self = user_data;
    if (self->window != NULL) {
        show_workspace_launcher(self);
    }
    return G_SOURCE_REMOVE;
}

static void show_workspace_launcher(RhApp *self) {
    if (self == NULL || self->window == NULL) {
        return;
    }
    char *recent = NULL;
    const char *candidate = self->workspace != NULL
                                ? self->workspace
                                : rh_settings_get_last_workspace(self->settings);
    if (candidate != NULL && candidate[0] != '\0' &&
        g_file_test(candidate, G_FILE_TEST_IS_DIR)) {
        recent = g_strdup(candidate);
    }
    RhWorkspaceLauncherCallbacks callbacks = {
        .open_workspace = on_launcher_open_workspace,
        .new_project = on_launcher_new_project,
        .open_project = on_launcher_open_project,
    };
    rh_workspace_launcher_present(self->window, recent, &callbacks, self);
    g_free(recent);
}

static void action_switch_workspace(GSimpleAction *action,
                                    GVariant *parameter, gpointer user_data) {
    (void)action;
    (void)parameter;
    show_workspace_launcher(user_data);
}

static void on_project_selected(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (path == NULL) {
        return;
    }
    if (g_strcmp0(path, self->active_project) == 0) {
        return;
    }
    set_active_project(self, path, FALSE);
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

static void action_terminal(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (self->bottom_notebook == NULL || self->terminal_panel == NULL) {
        return;
    }
    gtk_widget_set_visible(self->output_panel, TRUE);
    GAction *toggle = g_action_map_lookup_action(
        G_ACTION_MAP(self->gtk_app), "toggle-output");
    if (toggle != NULL && G_IS_SIMPLE_ACTION(toggle)) {
        g_simple_action_set_state(G_SIMPLE_ACTION(toggle),
                                  g_variant_new_boolean(TRUE));
    }
    gtk_notebook_set_current_page(GTK_NOTEBOOK(self->bottom_notebook), 1);
    rh_terminal_panel_start(self->terminal_panel);
    rh_terminal_panel_focus(self->terminal_panel);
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

typedef struct {
    RhApp *app;
    GtkWindow *window;
    GtkEntry *tasks_entry;
    GtkEntry *args_entry;
    GtkLabel *error_label;
} GradleTaskDialog;

static void on_run_task_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    GradleTaskDialog *dlg = user_data;
    const char *tasks_text = gtk_editable_get_text(GTK_EDITABLE(dlg->tasks_entry));
    const char *args_text = gtk_editable_get_text(GTK_EDITABLE(dlg->args_entry));
    GError *error = NULL;
    GPtrArray *task_tokens = rh_argv_split(tasks_text, &error);
    if (task_tokens == NULL) {
        char *msg = g_strdup_printf("Invalid Gradle tasks: %s",
                                    error != NULL ? error->message : "parse error");
        gtk_label_set_text(dlg->error_label, msg);
        g_free(msg);
        g_clear_error(&error);
        return;
    }
    if (task_tokens->len == 0) {
        g_ptr_array_unref(task_tokens);
        gtk_label_set_text(dlg->error_label,
                           "Enter at least one Gradle task.");
        gtk_widget_grab_focus(GTK_WIDGET(dlg->tasks_entry));
        return;
    }
    g_ptr_array_unref(task_tokens);
    GPtrArray *arg_tokens = rh_argv_split(args_text, &error);
    if (arg_tokens == NULL) {
        char *msg = g_strdup_printf("Invalid Gradle arguments: %s",
                                    error != NULL ? error->message : "parse error");
        gtk_label_set_text(dlg->error_label, msg);
        g_free(msg);
        g_clear_error(&error);
        return;
    }
    g_ptr_array_unref(arg_tokens);
    char *tasks_copy = g_strdup(tasks_text);
    char *args_copy = g_strdup(args_text);
    RhApp *app = dlg->app;
    gtk_window_destroy(dlg->window);
    start_gradle_task(app, tasks_copy, args_copy);
    g_free(tasks_copy);
    g_free(args_copy);
}

static void show_gradle_custom_task_dialog(RhApp *self) {
    GradleTaskDialog *dlg = g_new0(GradleTaskDialog, 1);
    dlg->app = self;
    GtkWidget *dialog = gtk_window_new();
    dlg->window = GTK_WINDOW(dialog);
    gtk_window_set_title(dlg->window, "Run Gradle Task");
    gtk_window_set_transient_for(dlg->window, self->window);
    gtk_window_set_modal(dlg->window, TRUE);
    gtk_window_set_default_size(dlg->window, 540, 190);
    g_object_set_data_full(G_OBJECT(dialog), "rh-task-dialog", dlg, g_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);

    GtkWidget *tasks_label = gtk_label_new("Tasks");
    gtk_label_set_xalign(GTK_LABEL(tasks_label), 0.0f);
    dlg->tasks_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(dlg->tasks_entry), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(dlg->tasks_entry), "build");
    gtk_entry_set_placeholder_text(dlg->tasks_entry,
                                   "e.g. build, test, :app:hello");
    gtk_grid_attach(GTK_GRID(grid), tasks_label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(dlg->tasks_entry), 1, 0, 1, 1);

    GtkWidget *args_label = gtk_label_new("Gradle arguments");
    gtk_label_set_xalign(GTK_LABEL(args_label), 0.0f);
    dlg->args_entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(dlg->args_entry), TRUE);
    gtk_entry_set_placeholder_text(
        dlg->args_entry, "e.g. --info --stacktrace -Pkey=value");
    gtk_grid_attach(GTK_GRID(grid), args_label, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(dlg->args_entry), 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);

    dlg->error_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(dlg->error_label, 0.0f);
    gtk_label_set_wrap(dlg->error_label, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(dlg->error_label),
                             "rh-dialog-error");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(dlg->error_label));

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             dialog);
    GtkWidget *run = gtk_button_new_with_label("Run");
    gtk_widget_add_css_class(run, "suggested-action");
    g_signal_connect(run, "clicked", G_CALLBACK(on_run_task_submit), dlg);
    g_signal_connect(dlg->tasks_entry, "activate",
                     G_CALLBACK(on_run_task_submit), dlg);
    g_signal_connect(dlg->args_entry, "activate",
                     G_CALLBACK(on_run_task_submit), dlg);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), run);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(dlg->window, box);
    gtk_window_present(dlg->window);
    gtk_widget_grab_focus(GTK_WIDGET(dlg->tasks_entry));
}

static void on_gradle_task_activated(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (id == NULL) {
        return;
    }
    if (g_strcmp0(id, "@custom") == 0) {
        show_gradle_custom_task_dialog(self);
        return;
    }
    if (g_strcmp0(id, "@last") == 0) {
        start_gradle_task(self,
                          rh_settings_get_gradle_last_task(self->settings),
                          rh_settings_get_gradle_last_args(self->settings));
        return;
    }
    start_gradle_task(self, id, "");
}

static void present_gradle_task_picker(RhApp *self) {
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Run Gradle Task";
    opts.placeholder = "Search Gradle tasks";
    opts.empty_text = "No matching Gradle tasks";
    opts.width = 640;
    opts.height = 460;
    opts.max_results = 300;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    const char *last_task = rh_settings_get_gradle_last_task(self->settings);
    const char *last_args = rh_settings_get_gradle_last_args(self->settings);
    if (last_task != NULL && last_task[0] != '\0') {
        char *command = last_args != NULL && last_args[0] != '\0'
                            ? g_strdup_printf("%s %s", last_task, last_args)
                            : g_strdup(last_task);
        char *last_title = g_strdup_printf("Re-run: %s", command);
        rh_quick_pick_add(picker, "@last", last_title, "Last Gradle task",
                          last_title);
        g_free(last_title);
        g_free(command);
    }
    if (self->gradle_tasks != NULL) {
        for (guint i = 0; i < self->gradle_tasks->len; i++) {
            RhGradleTask *task = g_ptr_array_index(self->gradle_tasks, i);
            const char *detail =
                task->description != NULL && task->description[0] != '\0'
                    ? task->description
                    : (task->group != NULL ? task->group : "");
            char *search = g_strdup_printf("%s %s %s %s", task->path,
                                           task->name, task->description,
                                           task->group);
            rh_quick_pick_add(picker, task->path, task->path, detail, search);
            g_free(search);
        }
    }
    rh_quick_pick_add(picker, "@custom", "Custom task / arguments\xE2\x80\xA6",
                      "Tasks and Gradle args (e.g. --info)",
                      "custom manual entry task arguments --info");
    rh_quick_pick_present(picker, on_gradle_task_activated, self, NULL, NULL);
}

static void action_gradle_run(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Gradle");
        return;
    }
    if (self->gradle_tasks == NULL || self->gradle_tasks->len == 0) {
        if (self->syncing) {
            append_output(self,
                          "==> Gradle sync is already running; retry shortly");
            return;
        }
        self->open_task_picker_after_sync = TRUE;
        if (!start_gradle_sync(self)) {
            self->open_task_picker_after_sync = FALSE;
        }
        return;
    }
    present_gradle_task_picker(self);
}

static void action_gradle_rerun(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Gradle");
        return;
    }
    const char *last = rh_settings_get_gradle_last_task(self->settings);
    if (last == NULL || last[0] == '\0') {
        append_output(self,
                      "==> No previous Gradle task; use Gradle \xE2\x86\x92 "
                      "Run Task\xE2\x80\xA6");
        return;
    }
    start_gradle_task(self, last,
                      rh_settings_get_gradle_last_args(self->settings));
}

static void action_gradle_custom(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Gradle");
        return;
    }
    show_gradle_custom_task_dialog(self);
}

static void on_run_configs_saved(const RhRunConfigs *configs,
                                 gpointer user_data) {
    RhApp *self = user_data;
    RhRunConfigs *copy = rh_run_configs_clone(configs);
    rh_run_configs_free(self->run_configs);
    self->run_configs = copy;
    save_run_configs_file(self);
    append_output(self, "==> Run configurations saved");
}

static void open_run_configs_manager(RhApp *self) {
    rh_run_configs_dialog_present(self->window, self->run_configs,
                                  on_run_configs_saved, self);
}

static void on_run_config_activated(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (id == NULL) {
        return;
    }
    if (g_strcmp0(id, "@manage") == 0) {
        open_run_configs_manager(self);
        return;
    }
    guint index = 0;
    if (!rh_run_configs_find(self->run_configs, id, &index)) {
        char *msg = g_strdup_printf("==> Unknown run configuration: %s", id);
        append_output(self, msg);
        g_free(msg);
        return;
    }
    RhRunConfigView view = {0};
    if (rh_run_configs_get(self->run_configs, index, &view)) {
        start_gradle_task(self, view.tasks, view.args);
    }
}

static void present_run_config_picker(RhApp *self) {
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Run Gradle Configuration";
    opts.placeholder = "Search saved run configurations";
    opts.empty_text = "No saved run configurations";
    opts.width = 640;
    opts.height = 440;
    opts.max_results = 200;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    guint count = rh_run_configs_count(self->run_configs);
    for (guint i = 0; i < count; i++) {
        RhRunConfigView view = {0};
        if (!rh_run_configs_get(self->run_configs, i, &view)) {
            continue;
        }
        char *detail = view.args != NULL && view.args[0] != '\0'
                           ? g_strdup_printf("%s %s", view.tasks, view.args)
                           : g_strdup(view.tasks);
        char *search = g_strdup_printf("%s %s %s", view.name, view.tasks,
                                       view.args);
        rh_quick_pick_add(picker, view.name, view.name, detail, search);
        g_free(search);
        g_free(detail);
    }
    rh_quick_pick_add(picker, "@manage",
                      "Manage run configurations\xE2\x80\xA6",
                      "Create, edit or delete saved configurations",
                      "manage edit delete new run configurations");
    rh_quick_pick_present(picker, on_run_config_activated, self, NULL, NULL);
}

static void action_gradle_configs(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Gradle");
        return;
    }
    if (rh_run_configs_count(self->run_configs) == 0) {
        open_run_configs_manager(self);
        return;
    }
    present_run_config_picker(self);
}

static void action_gradle_manage_configs(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    open_run_configs_manager(self);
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
    gboolean agent_was_active = self->agent_ready || self->agent_starting;
    gboolean hidden_changed = rh_settings_get_show_hidden_files(copy) !=
                              rh_settings_get_show_hidden_files(self->settings);
    rh_settings_free(self->settings);
    self->settings = copy;
    rh_theme_apply_css(self->settings);
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        rh_editor_apply_settings(tab->editor, self->settings);
    }
    if (hidden_changed && project_root(self) != NULL) {
        reload_project_tree(self);
    }
    refresh_editor_panels(self);
    refresh_tasks_panel(self);
    const char *settings_root = project_root(self);
    if (settings_root != NULL && self->lsp != NULL && !self->smoke &&
        ensure_engine(self)) {
        rh_lsp_bridge_restart(self->lsp, settings_root, self->settings);
    }
    if (agent_was_active && settings_root != NULL &&
        self->agent_panel != NULL) {
        agent_stop(self);
        rh_agent_panel_clear(self->agent_panel);
        agent_start(self);
    }
    append_output(self, "==> Settings applied");
}

typedef struct {
    RhApp *app;
    guint generation;
} DiscoveryCtx;

static void settings_discovery_reset(RhApp *self) {
    self->settings_gradle_done = FALSE;
    self->settings_gradle_ok = FALSE;
    self->settings_gradle_count = 0;
    self->settings_jdk_done = FALSE;
    self->settings_jdk_ok = FALSE;
    self->settings_jdk_count = 0;
    g_clear_pointer(&self->settings_gradle_error, g_free);
    g_clear_pointer(&self->settings_jdk_error, g_free);
}

static void update_settings_discovery_status(RhApp *self) {
    if (self->settings_dialog == NULL) {
        return;
    }
    if (self->settings_gradle_done && self->settings_jdk_done) {
        if (self->settings_gradle_ok && self->settings_jdk_ok) {
            char text[192];
            g_snprintf(text, sizeof(text),
                       "Detected %u Gradle installation%s and %u JDK runtime%s; "
                       "choose a detected entry or enter a custom path.",
                       self->settings_gradle_count,
                       self->settings_gradle_count == 1 ? "" : "s",
                       self->settings_jdk_count,
                       self->settings_jdk_count == 1 ? "" : "s");
            rh_settings_dialog_set_discovery_status(self->settings_dialog, text);
        } else {
            GString *message = g_string_new("Discovery: ");
            if (!self->settings_gradle_ok) {
                g_string_append_printf(message, "Gradle failed: %s",
                    self->settings_gradle_error != NULL
                        ? self->settings_gradle_error : "unknown error");
            }
            if (!self->settings_jdk_ok) {
                if (message->len > strlen("Discovery: ")) {
                    g_string_append(message, "; ");
                }
                g_string_append_printf(message, "JDK failed: %s",
                    self->settings_jdk_error != NULL
                        ? self->settings_jdk_error : "unknown error");
            }
            g_string_append(message, ". Enter or browse paths manually.");
            rh_settings_dialog_set_discovery_status(self->settings_dialog,
                                                    message->str);
            g_string_free(message, TRUE);
        }
        return;
    }
    const char *partial = self->settings_gradle_done
        ? self->settings_gradle_error
        : self->settings_jdk_error;
    if (self->settings_gradle_done && !self->settings_gradle_ok) {
        char *text = g_strdup_printf("Gradle discovery failed: %s",
                                     partial != NULL ? partial : "unknown error");
        rh_settings_dialog_set_discovery_status(self->settings_dialog, text);
        g_free(text);
    } else if (self->settings_jdk_done && !self->settings_jdk_ok) {
        char *text = g_strdup_printf("JDK discovery failed: %s",
                                     partial != NULL ? partial : "unknown error");
        rh_settings_dialog_set_discovery_status(self->settings_dialog, text);
        g_free(text);
    }
}

static void on_gradle_discovered(RhEngine *engine, gboolean ok,
                                 JsonNode *result, const char *error_message,
                                 gpointer user_data) {
    (void)engine;
    DiscoveryCtx *ctx = user_data;
    RhApp *self = ctx->app;
    gboolean live = self->settings_dialog != NULL &&
                    ctx->generation == self->settings_discovery_generation;
    g_free(ctx);
    if (!live) {
        return;
    }
    self->settings_gradle_done = TRUE;
    self->settings_gradle_ok = FALSE;
    if (!ok) {
        self->settings_gradle_error = g_strdup(
            error_message != NULL ? error_message : "engine error");
        update_settings_discovery_status(self);
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
        self->settings_gradle_error = g_strdup("malformed result");
        update_settings_discovery_status(self);
        return;
    }
    JsonObject *obj = json_node_get_object(result);
    GArray *choices = g_array_new(FALSE, FALSE, sizeof(RhSettingsGradleChoice));
    if (json_object_has_member(obj, "installations")) {
        JsonNode *array_node = json_object_get_member(obj, "installations");
        if (JSON_NODE_HOLDS_ARRAY(array_node)) {
            JsonArray *array = json_node_get_array(array_node);
            guint length = json_array_get_length(array);
            for (guint i = 0; i < length; i++) {
                JsonNode *item = json_array_get_element(array, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *entry = json_node_get_object(item);
                const char *home = json_object_get_string_member_with_default(
                    entry, "home", "");
                if (home[0] == '\0') {
                    continue;
                }
                RhSettingsGradleChoice choice = {
                    .home = home,
                    .version = json_object_get_string_member_with_default(
                        entry, "version", ""),
                    .source = json_object_get_string_member_with_default(
                        entry, "source", ""),
                };
                g_array_append_val(choices, choice);
            }
        }
    }
    guint count = choices->len;
    rh_settings_dialog_set_gradle_choices(
        self->settings_dialog,
        count > 0 ? (const RhSettingsGradleChoice *)choices->data : NULL,
        count);
    g_array_free(choices, TRUE);
    self->settings_gradle_ok = TRUE;
    self->settings_gradle_count = count;
    update_settings_discovery_status(self);
}

static void on_jdk_discovered(RhEngine *engine, gboolean ok, JsonNode *result,
                              const char *error_message, gpointer user_data) {
    (void)engine;
    DiscoveryCtx *ctx = user_data;
    RhApp *self = ctx->app;
    gboolean live = self->settings_dialog != NULL &&
                    ctx->generation == self->settings_discovery_generation;
    g_free(ctx);
    if (!live) {
        return;
    }
    self->settings_jdk_done = TRUE;
    self->settings_jdk_ok = FALSE;
    if (!ok) {
        self->settings_jdk_error = g_strdup(
            error_message != NULL ? error_message : "engine error");
        update_settings_discovery_status(self);
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
        self->settings_jdk_error = g_strdup("malformed result");
        update_settings_discovery_status(self);
        return;
    }
    JsonObject *obj = json_node_get_object(result);
    const char *recommended =
        json_object_has_member(obj, "recommended_compiler")
            ? json_object_get_string_member_with_default(
                  obj, "recommended_compiler", "")
            : "";
    GArray *choices = g_array_new(FALSE, FALSE, sizeof(RhSettingsJdkChoice));
    if (json_object_has_member(obj, "jdks")) {
        JsonNode *array_node = json_object_get_member(obj, "jdks");
        if (JSON_NODE_HOLDS_ARRAY(array_node)) {
            JsonArray *array = json_node_get_array(array_node);
            guint length = json_array_get_length(array);
            for (guint i = 0; i < length; i++) {
                JsonNode *item = json_array_get_element(array, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *entry = json_node_get_object(item);
                const char *home = json_object_get_string_member_with_default(
                    entry, "home", "");
                if (home[0] == '\0') {
                    continue;
                }
                RhSettingsJdkChoice choice = {
                    .home = home,
                    .version = json_object_get_string_member_with_default(
                        entry, "version", ""),
                    .major = (int)json_object_get_int_member_with_default(
                        entry, "major", 0),
                    .has_compiler = json_object_get_boolean_member_with_default(
                        entry, "has_compiler", FALSE),
                    .temurin = json_object_get_boolean_member_with_default(
                        entry, "temurin", FALSE),
                    .recommended = g_strcmp0(home, recommended) == 0,
                };
                g_array_append_val(choices, choice);
            }
        }
    }
    guint count = choices->len;
    rh_settings_dialog_set_jdk_choices(
        self->settings_dialog,
        count > 0 ? (const RhSettingsJdkChoice *)choices->data : NULL,
        count);
    g_array_free(choices, TRUE);
    self->settings_jdk_ok = TRUE;
    self->settings_jdk_count = count;
    update_settings_discovery_status(self);
}

static void on_settings_dialog_closed(gpointer user_data) {
    RhApp *self = user_data;
    self->settings_dialog = NULL;
    self->settings_discovery_generation++;
    settings_discovery_reset(self);
}

static void request_settings_discovery(RhApp *self) {
    guint generation = ++self->settings_discovery_generation;
    if (!ensure_engine(self)) {
        rh_settings_dialog_set_discovery_status(
            self->settings_dialog,
            "Engine unavailable; enter or browse Gradle/JDK paths manually.");
        return;
    }
    JsonObject *gradle_params = json_object_new();
    json_object_set_string_member(gradle_params, "gradle_home", "");
    JsonNode *gradle_node = json_node_alloc();
    json_node_init_object(gradle_node, gradle_params);
    json_object_unref(gradle_params);
    DiscoveryCtx *gradle_ctx = g_new0(DiscoveryCtx, 1);
    gradle_ctx->app = self;
    gradle_ctx->generation = generation;
    GError *error = NULL;
    if (rh_engine_call(self->engine, "gradle.discover", gradle_node,
                       on_gradle_discovered, gradle_ctx, &error) == 0) {
        g_free(gradle_ctx);
        self->settings_gradle_done = TRUE;
        self->settings_gradle_error = g_strdup(
            error != NULL ? error->message : "engine call failed");
    }
    g_clear_error(&error);
    json_node_free(gradle_node);

    JsonObject *jdk_params = json_object_new();
    JsonNode *jdk_node = json_node_alloc();
    json_node_init_object(jdk_node, jdk_params);
    json_object_unref(jdk_params);
    DiscoveryCtx *jdk_ctx = g_new0(DiscoveryCtx, 1);
    jdk_ctx->app = self;
    jdk_ctx->generation = generation;
    if (rh_engine_call(self->engine, "jdk.discover", jdk_node,
                       on_jdk_discovered, jdk_ctx, &error) == 0) {
        g_free(jdk_ctx);
        self->settings_jdk_done = TRUE;
        self->settings_jdk_error = g_strdup(
            error != NULL ? error->message : "engine call failed");
    }
    g_clear_error(&error);
    json_node_free(jdk_node);
    update_settings_discovery_status(self);
}

static void show_settings(RhApp *self) {
    if (self->settings_dialog != NULL) {
        return;
    }
    settings_discovery_reset(self);
    self->settings_dialog = rh_settings_dialog_present(
        self->window, self->settings, on_settings_applied, self,
        on_settings_dialog_closed, self);
    if (self->settings_dialog != NULL) {
        request_settings_discovery(self);
    }
}

static void save_session_state(RhApp *self) {
    if (self == NULL || self->smoke) {
        return;
    }
    RhSession *session = rh_session_new();
    if (self->workspace != NULL) {
        rh_session_set_workspace(session, self->workspace);
    }
    int current = self->notebook != NULL
        ? gtk_notebook_get_current_page(GTK_NOTEBOOK(self->notebook)) : -1;
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        const char *path = rh_editor_get_path(tab->editor);
        if (path == NULL || path[0] == '\0') {
            continue;
        }
        int line = 1, column = 1;
        rh_editor_get_cursor(tab->editor, &line, &column);
        rh_session_add_tab(session, path, line, column);
    }
    if (current >= 0) {
        rh_session_set_active(session, (guint)current);
    }
    char *session_path = rh_session_default_path();
    GError *error = NULL;
    if (!rh_session_save(session, session_path, &error)) {
        g_clear_error(&error);
    }
    g_free(session_path);
    rh_session_free(session);
}

static void restore_session_tabs(RhApp *self) {
    if (self == NULL || self->smoke ||
        !rh_settings_get_restore_session(self->settings) ||
        self->workspace == NULL) {
        return;
    }
    RhSession *session = rh_session_new();
    char *path = rh_session_default_path();
    GError *error = NULL;
    if (!rh_session_load(session, path, &error)) {
        g_clear_error(&error);
        g_free(path);
        rh_session_free(session);
        return;
    }
    g_free(path);
    const char *saved_ws = rh_session_get_workspace(session);
    if (saved_ws == NULL || g_strcmp0(saved_ws, self->workspace) != 0) {
        rh_session_free(session);
        return;
    }
    guint count = rh_session_tab_count(session);
    for (guint i = 0; i < count; i++) {
        const char *tab_path = NULL;
        int line = 1, column = 1;
        if (!rh_session_get_tab(session, i, &tab_path, &line, &column) ||
            tab_path == NULL || !g_file_test(tab_path, G_FILE_TEST_IS_REGULAR)) {
            continue;
        }
        open_file(self, tab_path);
        RhEditorTab *tab = active_tab(self);
        if (tab != NULL) {
            int offset = rh_editor_offset_from_lsp(tab->editor,
                                                   MAX(0, line - 1),
                                                   MAX(0, column - 1));
            if (offset >= 0) {
                rh_editor_set_cursor_offset(tab->editor, offset);
            }
        }
    }
    guint active = rh_session_get_active(session);
    if (active < self->tabs->len && self->notebook != NULL) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, active);
        int page = gtk_notebook_page_num(GTK_NOTEBOOK(self->notebook),
                                         tab->page);
        if (page >= 0) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(self->notebook), page);
        }
    }
    rh_session_free(session);
}

/* Close hook to save window state; never cancels closing. */
static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhApp *self = user_data;
    if (self->maximize_timeout != 0) {
        g_source_remove(self->maximize_timeout);
        self->maximize_timeout = 0;
    }
    self->window = NULL;
}

static gboolean on_window_close_request(GtkWindow *window, gpointer user_data) {
    RhApp *self = user_data;
    save_session_state(self);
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

/* ---- LSP callbacks / language actions -------------------------------- */

static RhEditor *active_editor(RhApp *self) {
    RhEditorTab *tab = active_tab(self);
    return tab != NULL ? tab->editor : NULL;
}

static gboolean editor_is_java_source(RhEditor *editor) {
    const char *path = editor != NULL ? rh_editor_get_path(editor) : NULL;
    return path != NULL && g_str_has_suffix(path, ".java");
}

static gboolean editor_char_before_cursor(RhEditor *editor, gunichar *out) {
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int count = (int)g_utf8_strlen(text, -1);
    cursor = MAX(0, MIN(cursor, count));
    if (cursor == 0) {
        g_free(text);
        return FALSE;
    }
    const char *p = g_utf8_offset_to_pointer(text, cursor - 1);
    gunichar ch = g_utf8_get_char(p);
    g_free(text);
    if (out != NULL) {
        *out = ch;
    }
    return TRUE;
}

static gboolean editor_after_new_keyword(RhEditor *editor) {
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int count = (int)g_utf8_strlen(text, -1);
    cursor = MAX(0, MIN(cursor, count));
    const char *end = g_utf8_offset_to_pointer(text, cursor);
    gboolean after = end - text >= 4 && strncmp(end - 4, "new ", 4) == 0;
    g_free(text);
    return after;
}

static gboolean editor_completion_context(RhEditor *editor,
                                          gunichar *prev_out) {
    gunichar prev = 0;
    if (!editor_char_before_cursor(editor, &prev)) {
        return FALSE;
    }
    if (prev_out != NULL) {
        *prev_out = prev;
    }
    if (prev == ' ') {
        return editor_after_new_keyword(editor);
    }
    return prev == '.' || g_unichar_isalnum(prev) || prev == '_' || prev == '$';
}

static void app_cancel_completion_timer(RhApp *self) {
    if (self->completion_trigger_source != 0) {
        g_source_remove(self->completion_trigger_source);
        self->completion_trigger_source = 0;
    }
}

static void app_cancel_signature_timer(RhApp *self) {
    if (self->signature_trigger_source != 0) {
        g_source_remove(self->signature_trigger_source);
        self->signature_trigger_source = 0;
    }
}

static gboolean on_signature_trigger_timeout(gpointer user_data) {
    RhApp *self = user_data;
    self->signature_trigger_source = 0;
    RhEditor *editor = active_editor(self);
    if (editor == NULL || editor != active_editor(self) ||
        !rh_lsp_bridge_is_ready(self->lsp) ||
        !editor_is_java_source(editor)) {
        return G_SOURCE_REMOVE;
    }
    gunichar prev = 0;
    if (!editor_char_before_cursor(editor, &prev) ||
        (prev != '(' && prev != ',' && prev != '<')) {
        return G_SOURCE_REMOVE;
    }
    if (!rh_settings_get_signature_help(self->settings)) {
        return G_SOURCE_REMOVE;
    }
    rh_lsp_bridge_signature_help(self->lsp, editor);
    return G_SOURCE_REMOVE;
}

static void schedule_auto_signature(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    app_cancel_signature_timer(self);
    if (!rh_lsp_bridge_is_ready(self->lsp) ||
        !editor_is_java_source(editor)) {
        return;
    }
    if (!rh_settings_get_signature_help(self->settings)) {
        return;
    }
    gunichar prev = 0;
    if (!editor_char_before_cursor(editor, &prev)) {
        return;
    }
    if (prev != '(' && prev != ',' && prev != '<') {
        return;
    }
    self->signature_trigger_source = g_timeout_add(
        60, on_signature_trigger_timeout, self);
}

static void app_clear_completion_result(RhApp *self) {
    if (self == NULL) {
        return;
    }
    if (self->completion_items != NULL) {
        g_ptr_array_unref(self->completion_items);
        self->completion_items = NULL;
    }
    if (self->completion_result != NULL) {
        json_node_free(self->completion_result);
        self->completion_result = NULL;
    }
    g_clear_pointer(&self->completion_resolve_pending, g_free);
    self->completion_selected_editor = NULL;
    self->completion_selected_index = -1;
    if (self->completion_docs != NULL) {
        g_hash_table_remove_all(self->completion_docs);
    }
}

static void app_dismiss_editor_popups(RhApp *self) {
    app_cancel_completion_timer(self);
    app_cancel_signature_timer(self);
    if (self->tabs != NULL) {
        for (guint i = 0; i < self->tabs->len; i++) {
            RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
            if (tab != NULL && tab->editor != NULL) {
                rh_editor_hide_completions(tab->editor);
                rh_editor_hide_popup(tab->editor);
                rh_editor_hide_signature(tab->editor);
            }
        }
    }
    self->completion_pending_editor = NULL;
    self->completion_pending_offset = -1;
    self->completion_manual_request = FALSE;
}

static gboolean on_completion_trigger_timeout(gpointer user_data);

static void schedule_auto_completion(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    app_cancel_completion_timer(self);
    if (!rh_settings_get_completion_enabled(self->settings)) {
        return;
    }
    gunichar prev = 0;
    if (!editor_completion_context(editor, &prev)) {
        rh_editor_hide_completions(editor);
        if (self->completion_pending_editor == editor) {
            self->completion_pending_editor = NULL;
            self->completion_pending_offset = -1;
            self->completion_manual_request = FALSE;
        }
        return;
    }
    if (!editor_is_java_source(editor) || !rh_lsp_bridge_is_ready(self->lsp)) {
        if (!rh_settings_get_word_completion(self->settings)) {
            return;
        }
        if (rh_editor_completion_visible(editor)) {
            return;
        }
        self->completion_trigger_source = g_timeout_add(
            180, on_completion_trigger_timeout, self);
        return;
    }
    /* Once the popup is open, typed identifier characters are filtered
     * locally by the editor; only a new '.' needs a fresh server request.
     * This avoids flooding jdtls with a completion RPC on every keystroke. */
    if (prev != '.' && rh_editor_completion_visible(editor)) {
        return;
    }
    int delay = prev == '.' ? 30 : 180;
    self->completion_trigger_source = g_timeout_add(
        (guint)delay, on_completion_trigger_timeout, self);
}

static void on_editor_edit(RhEditor *editor, gpointer user_data) {
    RhEditorTab *tab = user_data;
    if (tab == NULL || tab->app == NULL) {
        return;
    }
    RhApp *self = tab->app;
    const char *path = rh_editor_get_path(editor);
    if (path != NULL && path[0] != '\0') {
        g_free(self->last_edit_path);
        self->last_edit_path = g_strdup(path);
        self->last_edit_offset = rh_editor_get_cursor_offset(editor);
    }
    schedule_auto_completion(self, editor);
    schedule_auto_signature(self, editor);
    if (rh_lsp_bridge_is_ready(self->lsp) && editor_is_java_source(editor)) {
        gunichar prev = 0;
        if (editor_char_before_cursor(editor, &prev) &&
            (prev == ';' || prev == '}' || prev == '\n')) {
            rh_lsp_bridge_format_on_type(self->lsp, editor,
                                         prev == ';' ? ";"
                                         : prev == '}' ? "}" : "\n");
        }
    }
}

static JsonNode *find_diagnostic_at(RhApp *self, RhEditor *editor,
                                    int offset, int *out_line,
                                    int *out_character, int *out_end_line,
                                    int *out_end_character) {
    if (self == NULL || editor == NULL || self->diagnostics_by_path == NULL ||
        offset < 0) {
        return NULL;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    JsonNode *array_node = g_hash_table_lookup(self->diagnostics_by_path,
                                               canonical);
    g_free(canonical);
    if (array_node == NULL || !JSON_NODE_HOLDS_ARRAY(array_node)) {
        return NULL;
    }
    JsonArray *array = json_node_get_array(array_node);
    guint n = json_array_get_length(array);
    JsonNode *best = NULL;
    int best_len = INT_MAX;
    int best_severity = 99;
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(array, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        if (!json_object_has_member(obj, "range")) {
            continue;
        }
        JsonNode *range_node = json_object_get_member(obj, "range");
        if (range_node == NULL || !JSON_NODE_HOLDS_OBJECT(range_node)) {
            continue;
        }
        JsonObject *range = json_node_get_object(range_node);
        JsonObject *start = json_object_has_member(range, "start")
            ? json_object_get_object_member(range, "start") : NULL;
        JsonObject *end = json_object_has_member(range, "end")
            ? json_object_get_object_member(range, "end") : start;
        if (start == NULL || end == NULL) {
            continue;
        }
        int sl = (int)json_object_get_int_member_with_default(start, "line", 0);
        int sc = (int)json_object_get_int_member_with_default(start,
                                                              "character", 0);
        int el = (int)json_object_get_int_member_with_default(end, "line", sl);
        int ec = (int)json_object_get_int_member_with_default(end, "character",
                                                              sc);
        int start_offset = rh_editor_offset_from_lsp(editor, sl, sc);
        int end_offset = rh_editor_offset_from_lsp(editor, el, ec);
        if (start_offset < 0 || end_offset < start_offset) {
            continue;
        }
        if (offset < start_offset || offset > end_offset) {
            continue;
        }
        int length = end_offset - start_offset;
        int severity = (int)json_object_get_int_member_with_default(
            obj, "severity", 1);
        if (best == NULL || length < best_len ||
            (length == best_len && severity < best_severity)) {
            best = node;
            best_len = length;
            best_severity = severity;
            if (out_line != NULL) {
                *out_line = sl;
            }
            if (out_character != NULL) {
                *out_character = sc;
            }
            if (out_end_line != NULL) {
                *out_end_line = el;
            }
            if (out_end_character != NULL) {
                *out_end_character = ec;
            }
        }
    }
    return best;
}

static char *json_value_to_text(JsonNode *node) {
    if (node == NULL || !JSON_NODE_HOLDS_VALUE(node)) {
        return NULL;
    }
    GType type = json_node_get_value_type(node);
    if (type == G_TYPE_STRING) {
        return g_strdup(json_node_get_string(node));
    }
    if (type == G_TYPE_INT64) {
        return g_strdup_printf("%" G_GINT64_FORMAT, json_node_get_int(node));
    }
    if (type == G_TYPE_DOUBLE) {
        return g_strdup_printf("%g", json_node_get_double(node));
    }
    return NULL;
}

static char *build_diagnostic_markup(JsonNode *diagnostic) {
    if (diagnostic == NULL || !JSON_NODE_HOLDS_OBJECT(diagnostic)) {
        return g_strdup("");
    }
    JsonObject *obj = json_node_get_object(diagnostic);
    int severity = (int)json_object_get_int_member_with_default(obj, "severity",
                                                                 1);
    const char *label = severity == 1 ? "Error" :
                        severity == 2 ? "Warning" :
                        severity == 3 ? "Info" : "Hint";
    const char *color = severity == 1 ? "#e05a5a" :
                        severity == 2 ? "#e0a53a" :
                        severity == 3 ? "#6fa8ff" : "#c9ffdd";
    const char *message = json_object_get_string_member_with_default(
        obj, "message", "");
    const char *source = json_object_get_string_member_with_default(
        obj, "source", "");
    char *code = NULL;
    if (json_object_has_member(obj, "code")) {
        code = json_value_to_text(json_object_get_member(obj, "code"));
    }
    char *escaped_message = g_markup_escape_text(message, -1);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out,
                           "<span foreground=\"%s\" weight=\"bold\">%s</span>",
                           color, label);
    if (source[0] != '\0' || (code != NULL && code[0] != '\0')) {
        g_string_append(out, " <span foreground=\"#7f9b8c\">");
        if (source[0] != '\0') {
            char *esc_source = g_markup_escape_text(source, -1);
            g_string_append(out, esc_source);
            g_free(esc_source);
        }
        if (code != NULL && code[0] != '\0') {
            char *esc_code = g_markup_escape_text(code, -1);
            if (source[0] != '\0') {
                g_string_append(out, " ");
            }
            g_string_append_printf(out, "[%s]", esc_code);
            g_free(esc_code);
        }
        g_string_append(out, "</span>");
    }
    if (escaped_message[0] != '\0') {
        g_string_append(out, "\n");
        g_string_append(out, escaped_message);
    }
    if (json_object_has_member(obj, "relatedInformation")) {
        JsonNode *rel_node = json_object_get_member(obj, "relatedInformation");
        if (rel_node != NULL && JSON_NODE_HOLDS_ARRAY(rel_node)) {
            JsonArray *rel = json_node_get_array(rel_node);
            guint rn = json_array_get_length(rel);
            for (guint i = 0; i < rn && i < 4; i++) {
                JsonNode *item = json_array_get_element(rel, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                const char *rm = json_object_get_string_member_with_default(
                    json_node_get_object(item), "message", "");
                if (rm[0] != '\0') {
                    char *esc = g_markup_escape_text(rm, -1);
                    g_string_append_printf(out, "\n↳ %s", esc);
                    g_free(esc);
                }
            }
        }
    }
    g_free(escaped_message);
    g_free(code);
    return g_string_free(out, FALSE);
}

static gboolean show_diagnostic_hover(RhApp *self, RhEditor *editor,
                                      int offset) {
    JsonNode *diag = find_diagnostic_at(self, editor, offset, NULL, NULL,
                                        NULL, NULL);
    if (diag == NULL) {
        return FALSE;
    }
    char *markup = build_diagnostic_markup(diag);
    rh_editor_show_quickfix_popup_at(editor, offset, markup);
    g_free(markup);
    return TRUE;
}

static void on_editor_hover(RhEditor *editor, int char_offset,
                            gpointer user_data) {
    RhEditorTab *tab = user_data;
    RhApp *self = tab != NULL ? tab->app : NULL;
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    if (show_diagnostic_hover(self, editor, char_offset)) {
        return;
    }
    if (!rh_lsp_bridge_is_ready(self->lsp)) {
        return;
    }
    self->hover_from_mouse = TRUE;
    rh_lsp_bridge_hover_at(self->lsp, editor, char_offset);
}

static gboolean on_completion_trigger_timeout(gpointer user_data) {
    RhApp *self = user_data;
    self->completion_trigger_source = 0;
    RhEditor *editor = active_editor(self);
    if (editor == NULL || editor != active_editor(self)) {
        return G_SOURCE_REMOVE;
    }
    if (!editor_is_java_source(editor) ||
        !rh_lsp_bridge_is_ready(self->lsp)) {
        if (rh_settings_get_word_completion(self->settings)) {
            show_word_completions(self, editor, FALSE);
        }
        return G_SOURCE_REMOVE;
    }
    gunichar prev = 0;
    if (!editor_completion_context(editor, &prev)) {
        rh_editor_hide_completions(editor);
        return G_SOURCE_REMOVE;
    }
    if (prev != '.' && rh_editor_completion_visible(editor)) {
        return G_SOURCE_REMOVE;
    }
    int offset = rh_editor_get_cursor_offset(editor);
    int trigger_kind = 1;
    const char *trigger_char = NULL;
    if (prev == '.') {
        trigger_kind = 2;
        trigger_char = ".";
    } else if (rh_editor_completion_visible(editor)) {
        trigger_kind = 3;
    }
    self->completion_pending_editor = editor;
    self->completion_pending_offset = offset;
    self->completion_manual_request = FALSE;
    rh_lsp_bridge_complete_with_context(self->lsp, editor, trigger_kind,
                                        trigger_char);
    return G_SOURCE_REMOVE;
}

static void request_manual_completion(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    app_cancel_completion_timer(self);
    rh_editor_hide_popup(editor);
    if (!rh_lsp_bridge_is_ready(self->lsp) ||
        !editor_is_java_source(editor)) {
        if (rh_settings_get_word_completion(self->settings)) {
            show_word_completions(self, editor, TRUE);
        }
        return;
    }
    int offset = rh_editor_get_cursor_offset(editor);
    self->completion_pending_editor = editor;
    self->completion_pending_offset = offset;
    self->completion_manual_request = TRUE;
    rh_lsp_bridge_complete_with_context(self->lsp, editor, 1, NULL);
}

static gboolean on_toast_timeout(gpointer user_data) {
    RhApp *self = user_data;
    self->toast_timeout = 0;
    if (self->toast_revealer != NULL) {
        gtk_revealer_set_reveal_child(GTK_REVEALER(self->toast_revealer), FALSE);
    }
    return G_SOURCE_REMOVE;
}

static void show_toast(RhApp *self, const char *message) {
    if (self == NULL || self->toast_revealer == NULL ||
        self->toast_label == NULL || message == NULL || message[0] == '\0' ||
        self->smoke) {
        return;
    }
    gtk_label_set_text(GTK_LABEL(self->toast_label), message);
    gtk_revealer_set_reveal_child(GTK_REVEALER(self->toast_revealer), TRUE);
    if (self->toast_timeout != 0) {
        g_source_remove(self->toast_timeout);
    }
    self->toast_timeout = g_timeout_add(3200, on_toast_timeout, self);
}

static void on_jdtls_alert_response(GObject *source, GAsyncResult *result,
                                    gpointer user_data) {
    RhApp *self = user_data;
    GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                result, &error);
    g_clear_error(&error);
    if (choice == 0) {
        const char *root = project_root(self);
        if (root != NULL && ensure_engine(self)) {
            rh_lsp_bridge_restart(self->lsp, root, self->settings);
        }
    } else if (choice == 1) {
        show_settings(self);
    }
}

static void refresh_lsp_progress(RhApp *self) {
    if (self == NULL || self->status_progress == NULL) {
        return;
    }
    if (self->lsp_progress == NULL || self->lsp_progress_token == NULL ||
        g_hash_table_size(self->lsp_progress) == 0) {
        gtk_label_set_text(GTK_LABEL(self->status_progress), "");
        gtk_widget_set_tooltip_text(self->status_progress, NULL);
        gtk_widget_set_visible(self->status_progress, FALSE);
        return;
    }
    LspProgressInfo *info = g_hash_table_lookup(self->lsp_progress,
                                                self->lsp_progress_token);
    if (info == NULL) {
        g_clear_pointer(&self->lsp_progress_token, g_free);
        GHashTableIter iter;
        gpointer key = NULL;
        g_hash_table_iter_init(&iter, self->lsp_progress);
        if (g_hash_table_iter_next(&iter, &key, NULL)) {
            self->lsp_progress_token = g_strdup(key);
            info = g_hash_table_lookup(self->lsp_progress, key);
        }
    }
    if (info == NULL) {
        gtk_widget_set_visible(self->status_progress, FALSE);
        return;
    }
    const char *label = info->message != NULL && info->message[0] != '\0'
        ? info->message : (info->title != NULL ? info->title : "");
    GString *text = g_string_new("Java: ");
    gsize bytes = 0;
    while (label[bytes] != '\0' && bytes < 44) {
        bytes++;
    }
    while (bytes > 0 && ((unsigned char)label[bytes] & 0xC0) == 0x80) {
        bytes--;
    }
    g_string_append_len(text, label, (gssize)bytes);
    if (label[bytes] != '\0') {
        g_string_append(text, "…");
    }
    if (info->percentage >= 0) {
        g_string_append_printf(text, " %d%%", info->percentage);
    }
    gtk_label_set_text(GTK_LABEL(self->status_progress), text->str);
    char *tooltip = info->title != NULL && info->title[0] != '\0'
        ? g_strdup_printf("%s%s%s", info->title,
                           info->message != NULL && info->message[0] != '\0'
                               ? " — " : "",
                           info->message != NULL ? info->message : "")
        : g_strdup(label);
    gtk_widget_set_tooltip_text(self->status_progress, tooltip);
    g_free(tooltip);
    gtk_widget_set_visible(self->status_progress, TRUE);
    g_string_free(text, TRUE);
}

static void clear_lsp_progress(RhApp *self) {
    if (self == NULL) {
        return;
    }
    if (self->lsp_progress != NULL) {
        g_hash_table_remove_all(self->lsp_progress);
    }
    g_clear_pointer(&self->lsp_progress_token, g_free);
    refresh_lsp_progress(self);
}

static void on_lsp_progress(const char *token, const char *kind,
                            const char *title, const char *message,
                            int percentage, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || self->lsp_progress == NULL) {
        return;
    }
    const char *key = token != NULL && token[0] != '\0' ? token : "progress";
    if (g_strcmp0(kind, "end") == 0) {
        g_hash_table_remove(self->lsp_progress, key);
        if (g_strcmp0(self->lsp_progress_token, key) == 0) {
            g_clear_pointer(&self->lsp_progress_token, g_free);
        }
        refresh_lsp_progress(self);
        return;
    }
    LspProgressInfo *info = g_hash_table_lookup(self->lsp_progress, key);
    if (info == NULL) {
        info = g_new0(LspProgressInfo, 1);
        info->percentage = -1;
        g_hash_table_insert(self->lsp_progress, g_strdup(key), info);
    }
    if (title != NULL && title[0] != '\0') {
        g_free(info->title);
        info->title = g_strdup(title);
    }
    if (message != NULL && message[0] != '\0') {
        g_free(info->message);
        info->message = g_strdup(message);
    }
    if (percentage >= 0) {
        info->percentage = percentage;
    }
    g_free(self->lsp_progress_token);
    self->lsp_progress_token = g_strdup(key);
    refresh_lsp_progress(self);
}

static void on_lsp_actionable(const char *type, const char *message,
                              gpointer user_data) {
    (void)type;
    RhApp *self = user_data;
    if (self != NULL && message != NULL && message[0] != '\0') {
        show_toast(self, message);
    }
}

static void on_lsp_status(const char *message, gboolean ready,
                          gpointer user_data) {
    RhApp *self = user_data;
    if (self->status_lsp == NULL) {
        return;
    }
    if (ready) {
        self->jdtls_error_shown = FALSE;
        clear_lsp_progress(self);
        gtk_label_set_text(GTK_LABEL(self->status_lsp), "Java: ready");
        show_toast(self, "Java language server ready");
        return;
    }
    if (message == NULL) {
        message = "off";
    }
    if (g_str_has_prefix(message, "Java language server starting")) {
        gtk_label_set_text(GTK_LABEL(self->status_lsp), "Java: starting…");
    } else if (g_str_has_prefix(message, "Java language server stopped")) {
        clear_lsp_progress(self);
        gtk_label_set_text(GTK_LABEL(self->status_lsp), "Java: stopped");
    } else {
        GString *text = g_string_new("Java: ");
        const char *p = message;
        for (int i = 0; i < 48 && p[i] != '\0'; i++) {
            g_string_append_c(text, p[i]);
        }
        gtk_label_set_text(GTK_LABEL(self->status_lsp), text->str);
        g_string_free(text, TRUE);
        show_toast(self, message);
        if (!self->smoke && !self->jdtls_error_shown &&
            (strstr(message, "failed") != NULL ||
             strstr(message, "Failed") != NULL ||
             strstr(message, "Cannot") != NULL ||
             strstr(message, "not found") != NULL ||
             strstr(message, "No executable") != NULL)) {
            self->jdtls_error_shown = TRUE;
            GtkAlertDialog *dialog = gtk_alert_dialog_new(
                "Java language server failed");
            gtk_alert_dialog_set_detail(dialog, message);
            const char *buttons[] = {"Restart", "Settings…", "Dismiss", NULL};
            gtk_alert_dialog_set_buttons(dialog, buttons);
            gtk_alert_dialog_set_default_button(dialog, 0);
            gtk_alert_dialog_set_cancel_button(dialog, 2);
            gtk_alert_dialog_choose(dialog, self->window, NULL,
                                    on_jdtls_alert_response, self);
            g_object_unref(dialog);
        }
    }
}

static void on_lsp_log(const char *message, gpointer user_data) {
    RhApp *self = user_data;
    if (message != NULL && message[0] != '\0') {
        append_output(self, message);
    }
}

static void on_lsp_signature(RhEditor *editor, const char *text,
                             int anchor_offset, gpointer user_data) {
    RhApp *self = user_data;
    if (editor == NULL || editor != active_editor(self)) {
        return;
    }
    if (text == NULL || text[0] == '\0') {
        rh_editor_hide_signature(editor);
        return;
    }
    rh_editor_show_signature_at(editor, anchor_offset, text);
}

static void on_lsp_hover(RhEditor *editor, const char *text,
                         int anchor_offset, gpointer user_data) {
    RhApp *self = user_data;
    if (editor == NULL || text == NULL || text[0] == '\0' ||
        editor != active_editor(self)) {
        return;
    }
    if (self->hover_from_mouse &&
        !rh_editor_hover_active_at(editor, anchor_offset)) {
        return;
    }
    int offset = anchor_offset >= 0 ? anchor_offset
                                    : rh_editor_get_cursor_offset(editor);
    rh_editor_show_popup_at(editor, offset, text);
}

typedef struct {
    RhApp *app;
    char *path;
    int line;
    int character;
} LspOpenLocation;

static gboolean open_location_idle(gpointer user_data) {
    LspOpenLocation *loc = user_data;
    RhApp *self = loc->app;
    if (g_file_test(loc->path, G_FILE_TEST_IS_REGULAR)) {
        open_file(self, loc->path);
        RhEditor *editor = active_editor(self);
        if (editor != NULL) {
            int offset = rh_editor_offset_from_lsp(editor, loc->line,
                                                   loc->character);
            if (offset >= 0) {
                rh_editor_set_cursor_offset(editor, offset);
            }
            rh_editor_focus(editor);
            nav_record(self, loc->path, rh_editor_get_cursor_offset(editor));
        }
    } else {
        GString *msg = g_string_new("==> File not found: ");
        g_string_append(msg, loc->path);
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
    }
    g_free(loc->path);
    g_free(loc);
    return G_SOURCE_REMOVE;
}

static void lsp_open_location_free(gpointer data) {
    LspOpenLocation *loc = data;
    if (loc == NULL) {
        return;
    }
    g_free(loc->path);
    g_free(loc);
}

static GPtrArray *collect_locations(JsonNode *node) {
    GPtrArray *out = g_ptr_array_new_with_free_func(lsp_open_location_free);
    if (node == NULL || JSON_NODE_HOLDS_NULL(node)) {
        return out;
    }
    JsonArray *array = NULL;
    guint n = 0;
    JsonNode *one = NULL;
    if (JSON_NODE_HOLDS_ARRAY(node)) {
        array = json_node_get_array(node);
        n = json_array_get_length(array);
    } else if (JSON_NODE_HOLDS_OBJECT(node)) {
        one = node;
        n = 1;
    }
    for (guint i = 0; i < n; i++) {
        JsonNode *item = array != NULL ? json_array_get_element(array, i) : one;
        if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(item);
        const char *uri = json_object_get_string_member_with_default(obj, "uri", "");
        if (uri[0] == '\0') {
            continue;
        }
        GError *error = NULL;
        char *path = g_filename_from_uri(uri, NULL, &error);
        g_clear_error(&error);
        if (path == NULL) {
            continue;
        }
        int line = 0;
        int character = 0;
        if (json_object_has_member(obj, "range")) {
            JsonNode *rnode = json_object_get_member(obj, "range");
            if (JSON_NODE_HOLDS_OBJECT(rnode)) {
                JsonObject *range = json_node_get_object(rnode);
                JsonObject *s = json_object_get_object_member(range, "start");
                if (s != NULL) {
                    line = (int)json_object_get_int_member_with_default(s, "line", 0);
                    character = (int)json_object_get_int_member_with_default(
                        s, "character", 0);
                }
            }
        }
        LspOpenLocation *loc = g_new0(LspOpenLocation, 1);
        loc->path = path;
        loc->line = line;
        loc->character = character;
        g_ptr_array_add(out, loc);
    }
    return out;
}

typedef struct {
    RhApp *app;
    GtkWidget *window;
    GtkWidget *list;
    GtkWidget *search;
    GPtrArray *entries; /* LspOpenLocation* */
} LocationsDialog;

static void locations_dialog_free(LocationsDialog *dlg) {
    if (dlg == NULL) {
        return;
    }
    if (dlg->entries != NULL) {
        g_ptr_array_unref(dlg->entries);
    }
    g_free(dlg);
}

static void on_locations_dialog_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    locations_dialog_free(user_data);
}

static void open_location_dialog_row(LocationsDialog *dlg, GtkListBoxRow *row) {
    if (dlg == NULL || row == NULL) {
        return;
    }
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "rh-idx")) - 1;
    if (idx < 0 || (guint)idx >= dlg->entries->len) {
        return;
    }
    LspOpenLocation *src = g_ptr_array_index(dlg->entries, idx);
    LspOpenLocation *copy = g_new0(LspOpenLocation, 1);
    copy->app = dlg->app;
    copy->path = g_strdup(src->path);
    copy->line = src->line;
    copy->character = src->character;
    gtk_window_destroy(GTK_WINDOW(dlg->window));
    g_idle_add(open_location_idle, copy);
}

static void on_location_dialog_row_activated(GtkListBox *list,
                                             GtkListBoxRow *row,
                                             gpointer user_data) {
    (void)list;
    open_location_dialog_row(user_data, row);
}

static void on_location_dialog_filter_changed(GtkEditable *editable,
                                              gpointer user_data) {
    LocationsDialog *dlg = user_data;
    filter_chooser_rows(dlg->list, gtk_editable_get_text(editable));
}

static void on_location_dialog_filter_activate(GtkSearchEntry *entry,
                                               gpointer user_data) {
    (void)entry;
    LocationsDialog *dlg = user_data;
    for (GtkWidget *row = gtk_widget_get_first_child(dlg->list); row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        if (gtk_widget_get_visible(row)) {
            open_location_dialog_row(dlg, GTK_LIST_BOX_ROW(row));
            return;
        }
    }
}

static void on_lsp_locations(RhEditor *source, JsonNode *locations,
                             gpointer user_data) {
    (void)source;
    RhApp *self = user_data;
    GPtrArray *entries = collect_locations(locations);
    if (entries->len == 0) {
        append_output(self, "==> No locations found");
        g_ptr_array_unref(entries);
        return;
    }
    if (entries->len == 1) {
        LspOpenLocation *loc = g_ptr_array_steal_index(entries, 0);
        loc->app = self;
        g_ptr_array_unref(entries);
        g_idle_add(open_location_idle, loc);
        return;
    }
    LocationsDialog *dlg = g_new0(LocationsDialog, 1);
    dlg->app = self;
    dlg->entries = entries;
    dlg->window = chooser_dialog_shell(self, "Locations",
                                       "Filter locations", 600, 420,
                                       &dlg->search, &dlg->list);
    const char *root = project_root(self);
    for (guint i = 0; i < entries->len; i++) {
        LspOpenLocation *loc = g_ptr_array_index(entries, i);
        const char *display = loc->path;
        if (root != NULL && loc->path != NULL &&
            g_str_has_prefix(loc->path, root) &&
            loc->path[strlen(root)] == '/') {
            display = loc->path + strlen(root) + 1;
        }
        char *position = g_strdup_printf("%d:%d", loc->line + 1,
                                         loc->character + 1);
        char *searchable = g_strdup_printf("%s %s", display, position);
        chooser_row(GTK_LIST_BOX(dlg->list), display, position, 0,
                    searchable, (int)i);
        g_free(searchable);
        g_free(position);
    }
    g_signal_connect(dlg->list, "row-activated",
                     G_CALLBACK(on_location_dialog_row_activated), dlg);
    g_signal_connect(dlg->search, "changed",
                     G_CALLBACK(on_location_dialog_filter_changed), dlg);
    g_signal_connect(dlg->search, "activate",
                     G_CALLBACK(on_location_dialog_filter_activate), dlg);
    g_signal_connect(dlg->window, "destroy",
                     G_CALLBACK(on_locations_dialog_destroy), dlg);
    gtk_window_present(GTK_WINDOW(dlg->window));
    gtk_widget_grab_focus(dlg->search);
}

static void action_java_hover(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    int offset = rh_editor_get_cursor_offset(editor);
    if (show_diagnostic_hover(self, editor, offset)) {
        return;
    }
    self->hover_from_mouse = FALSE;
    rh_editor_hide_popup(editor);
    rh_lsp_bridge_hover(self->lsp, editor);
}

static void action_java_definition(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_definition(self->lsp, editor);
    }
}

static void action_java_references(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_references(self->lsp, editor);
    }
}

static void action_java_format(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_format(self->lsp, editor);
    }
}

static void action_java_complete(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        request_manual_completion(self, editor);
    }
}

typedef struct {
    RhApp *app;
    GtkWidget *window;
    GtkWidget *entry;
} RenameDialog;

static void on_rename_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RenameDialog *rd = user_data;
    RhEditor *editor = active_editor(rd->app);
    const char *name = gtk_editable_get_text(GTK_EDITABLE(rd->entry));
    if (editor != NULL && name != NULL && name[0] != '\0') {
        rh_lsp_bridge_rename(rd->app->lsp, editor, name);
    }
    gtk_window_destroy(GTK_WINDOW(rd->window));
}

static void on_rename_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RenameDialog *rd = user_data;
    g_free(rd);
}

static void action_java_rename(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    RenameDialog *rd = g_new0(RenameDialog, 1);
    rd->app = self;
    rd->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(rd->window), "Rename Symbol");
    gtk_window_set_transient_for(GTK_WINDOW(rd->window), self->window);
    gtk_window_set_modal(GTK_WINDOW(rd->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(rd->window), 380, 100);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_box_append(GTK_BOX(box), gtk_label_new("New symbol name:"));
    rd->entry = gtk_entry_new();
    gtk_widget_set_hexpand(rd->entry, TRUE);
    int sel_start = 0;
    int sel_end = 0;
    if (rh_editor_get_selection(editor, &sel_start, &sel_end) &&
        sel_end > sel_start) {
        char *text = rh_editor_get_text(editor, NULL);
        /* Buffer character offsets match g_utf8 offsets (GTK counts Unicode
         * codepoints), so slicing the full UTF-8 text is exact. */
        const char *pa = g_utf8_offset_to_pointer(text, sel_start);
        const char *pb = g_utf8_offset_to_pointer(text, sel_end);
        char *selected = g_strndup(pa, (gsize)(pb - pa));
        gtk_editable_set_text(GTK_EDITABLE(rd->entry), selected);
        g_free(selected);
        g_free(text);
    }
    g_signal_connect(rd->entry, "activate", G_CALLBACK(on_rename_submit), rd);
    GtkWidget *button = gtk_button_new_with_label("Rename");
    gtk_widget_add_css_class(button, "suggested-action");
    g_signal_connect(button, "clicked", G_CALLBACK(on_rename_submit), rd);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), button);
    gtk_box_append(GTK_BOX(box), rd->entry);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(rd->window), box);
    g_signal_connect(rd->window, "destroy", G_CALLBACK(on_rename_destroy), rd);
    gtk_window_present(GTK_WINDOW(rd->window));
}

static void action_java_restart(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root != NULL && ensure_engine(self)) {
        rh_lsp_bridge_restart(self->lsp, root, self->settings);
    }
}



static void action_java_declaration(GSimpleAction *action,
                                    GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_declaration(self->lsp, editor);
    }
}

static void action_java_implementation(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_implementation(self->lsp, editor);
    }
}

static void action_java_type_definition(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_type_definition(self->lsp, editor);
    }
}

static void action_java_smart_select(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_selection_range(self->lsp, editor);
    }
}

static void action_java_highlight(GSimpleAction *action,
                                  GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_document_highlights(self->lsp, editor);
    }
}

static void action_java_matching_bracket(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_go_to_matching_bracket(editor);
    }
}

static void action_java_peek_definition(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_peek(self->lsp, editor, FALSE);
    }
}

static void action_java_peek_references(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_peek(self->lsp, editor, TRUE);
    }
}

static void action_java_call_hierarchy_in(GSimpleAction *action,
                                          GVariant *parameter,
                                          gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_call_hierarchy(self->lsp, editor, TRUE);
    }
}

static void action_java_call_hierarchy_out(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_call_hierarchy(self->lsp, editor, FALSE);
    }
}

static void action_java_type_hierarchy_super(GSimpleAction *action,
                                             GVariant *parameter,
                                             gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_type_hierarchy(self->lsp, editor, TRUE);
    }
}

static void action_java_type_hierarchy_sub(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_type_hierarchy(self->lsp, editor, FALSE);
    }
}

static void action_java_format_range(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_format_range(self->lsp, editor);
    }
}

static int text_line_start_offset(const char *text, int offset) {
    int count = (int)g_utf8_strlen(text, -1);
    offset = MAX(0, MIN(offset, count));
    const char *point = g_utf8_offset_to_pointer(text, offset);
    const char *start = point;
    while (start > text && start[-1] != '\n') {
        start--;
    }
    return (int)g_utf8_pointer_to_offset(text, start);
}

static int text_line_end_offset(const char *text, int offset) {
    int count = (int)g_utf8_strlen(text, -1);
    offset = MAX(0, MIN(offset, count));
    const char *point = g_utf8_offset_to_pointer(text, offset);
    const char *end = point;
    while (*end != '\0' && *end != '\n') {
        end++;
    }
    if (end > point && end[-1] == '\r') {
        end--;
    }
    return (int)g_utf8_pointer_to_offset(text, end);
}

static void apply_surround_template(RhApp *self, const char *template_id) {
    RhEditor *editor = active_editor(self);
    if (self == NULL || editor == NULL || template_id == NULL) {
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int sel_start = cursor;
    int sel_end = cursor;
    gboolean has_selection = rh_editor_get_selection(editor, &sel_start,
                                                     &sel_end) &&
                             sel_end > sel_start;
    int block_start = 0;
    int block_end = 0;
    if (!has_selection) {
        block_start = text_line_start_offset(text, cursor);
        block_end = text_line_end_offset(text, cursor);
    } else {
        block_start = text_line_start_offset(text, sel_start);
        const char *end_point = g_utf8_offset_to_pointer(text, sel_end);
        if (sel_end > sel_start && end_point > text &&
            end_point[-1] == '\n') {
            /* Selection ended at the start of the next line: keep the
             * previous line's content only. */
            const char *newline = end_point - 1;
            const char *line_start = newline;
            while (line_start > text && line_start[-1] != '\n') {
                line_start--;
            }
            const char *line_end = newline;
            if (line_end > line_start && line_end[-1] == '\r') {
                line_end--;
            }
            block_end = (int)g_utf8_pointer_to_offset(text, line_end);
        } else {
            block_end = text_line_end_offset(text, sel_end);
        }
    }
    if (block_end < block_start) {
        block_end = block_start;
    }
    const char *start_ptr = g_utf8_offset_to_pointer(text, block_start);
    const char *end_ptr = g_utf8_offset_to_pointer(text, block_end);
    char *selected = g_strndup(start_ptr, (gsize)(end_ptr - start_ptr));
    gboolean blank = TRUE;
    for (const char *p = selected; *p != '\0'; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            blank = FALSE;
            break;
        }
    }
    GString *indent = g_string_new(NULL);
    for (const char *p = start_ptr;
         p < end_ptr && (*p == ' ' || *p == '\t'); p++) {
        g_string_append_c(indent, *p);
    }
    char *unit = NULL;
    if (rh_settings_get_insert_spaces(self->settings)) {
        int width = rh_settings_get_tab_width(self->settings);
        unit = g_strnfill((gsize)MAX(1, width), ' ');
    } else {
        unit = g_strdup("\t");
    }
    RhSnippetResult result = {0};
    gboolean built = rh_surround_build(template_id, blank ? "" : selected,
                                       indent->str, unit, &result);
    g_free(unit);
    g_string_free(indent, TRUE);
    g_free(selected);
    g_free(text);
    if (!built) {
        append_output(self, "==> Unknown surround template");
        return;
    }
    guint nstops = result.stops != NULL ? result.stops->len : 0;
    RhEditorSnippetStop *stops = nstops > 0
        ? g_new0(RhEditorSnippetStop, nstops) : NULL;
    for (guint i = 0; i < nstops; i++) {
        RhSnippetStop *rel = &g_array_index(result.stops, RhSnippetStop, i);
        stops[i].start_char = block_start + rel->start;
        stops[i].end_char = block_start + rel->end;
    }
    rh_editor_replace_range(editor, block_start, block_end, result.text);
    rh_editor_select_range(editor, block_start + result.sel_start,
                           block_start + result.sel_end);
    if (nstops > 0) {
        rh_editor_begin_snippet(editor, stops, nstops,
                                block_start + result.exit_pos);
    } else {
        rh_editor_end_snippet(editor);
    }
    g_free(stops);
    rh_snippet_result_clear(&result);
    rh_editor_focus(editor);
}

static void on_surround_pick_activate(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (id != NULL) {
        apply_surround_template(self, id);
    }
}

static void action_java_surround(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (active_editor(self) == NULL) {
        append_output(self, "==> Open an editor to surround code");
        return;
    }
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Surround With";
    opts.placeholder = "Select a surround template";
    opts.empty_text = "No surround templates";
    opts.width = 480;
    opts.height = 360;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    guint count = rh_surround_template_count();
    for (guint i = 0; i < count; i++) {
        const char *id = rh_surround_template_id(i);
        const char *label = rh_surround_template_label(i);
        const char *detail = rh_surround_template_detail(i);
        if (id != NULL && label != NULL) {
            rh_quick_pick_add(picker, id, label, detail, NULL);
        }
    }
    rh_quick_pick_present(picker, on_surround_pick_activate, self, NULL, NULL);
}

static void run_filtered_code_actions(RhApp *self, const char *kind) {
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_code_actions_filtered(self->lsp, editor, kind);
    }
}

static void action_java_source_actions(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    run_filtered_code_actions(user_data, "source");
}

static void action_java_refactor_actions(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data) {
    (void)action; (void)parameter;
    run_filtered_code_actions(user_data, "refactor");
}

static void action_java_quick_assist(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    run_filtered_code_actions(user_data, "quickfix,quickassist");
}

static void action_java_fold_toggle(GSimpleAction *action,
                                    GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_toggle_fold_at_cursor(editor);
    }
}

static void action_java_fold_all(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_fold_all(editor);
    }
}

static void action_java_unfold_all(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_unfold_all(editor);
    }
}

static void nav_go(RhApp *self, int delta) {
    if (self == NULL || self->nav_history == NULL ||
        self->nav_history->len == 0) {
        append_output(self, "==> No navigation history");
        return;
    }
    int target = self->nav_index + delta;
    while (target >= 0 && (guint)target < self->nav_history->len) {
        NavEntry *entry = g_ptr_array_index(self->nav_history, (guint)target);
        if (g_file_test(entry->path, G_FILE_TEST_IS_REGULAR)) {
            open_file(self, entry->path);
            RhEditor *editor = active_editor(self);
            if (editor != NULL) {
                rh_editor_set_cursor_offset(editor, entry->offset);
                rh_editor_focus(editor);
            }
            self->nav_index = target;
            return;
        }
        target += delta;
    }
    append_output(self, delta < 0 ? "==> No earlier navigation location"
                                  : "==> No later navigation location");
}

static void action_nav_back(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action; (void)parameter;
    nav_go(user_data, -1);
}

static void action_nav_forward(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action; (void)parameter;
    nav_go(user_data, 1);
}

static void action_last_edit(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    if (self->last_edit_path == NULL ||
        !g_file_test(self->last_edit_path, G_FILE_TEST_IS_REGULAR)) {
        append_output(self, "==> No last edit location");
        return;
    }
    nav_record_editor(self, active_editor(self));
    open_file(self, self->last_edit_path);
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_set_cursor_offset(editor, self->last_edit_offset);
        rh_editor_focus(editor);
        nav_record(self, self->last_edit_path,
                   rh_editor_get_cursor_offset(editor));
    }
}

static void on_quick_pick_location(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || id == NULL) {
        return;
    }
    char **parts = g_strsplit(id, "\t", 3);
    if (parts[0] != NULL && parts[1] != NULL && parts[2] != NULL) {
        navigate_to_path(self, parts[0], atoi(parts[1]), atoi(parts[2]), TRUE);
    }
    g_strfreev(parts);
}

static void collect_open_entries(RhApp *self, RhQuickPick *picker,
                                 const char *dir, gboolean types_only,
                                 guint *count) {
    if (dir == NULL || picker == NULL || count == NULL || *count >= 4000) {
        return;
    }
    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle == NULL) {
        return;
    }
    const char *name = NULL;
    while (*count < 4000 && (name = g_dir_read_name(handle)) != NULL) {
        if (name[0] == '.') {
            continue;
        }
        char *child = g_build_filename(dir, name, NULL);
        GStatBuf st;
        if (g_lstat(child, &st) != 0) {
            g_free(child);
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            g_free(child);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!rh_workspace_is_ignored_dir(name)) {
                collect_open_entries(self, picker, child, types_only, count);
            }
            g_free(child);
            continue;
        }
        if (!S_ISREG(st.st_mode)) {
            g_free(child);
            continue;
        }
        const char *root = project_root(self);
        const char *relative = child;
        if (root != NULL && g_str_has_prefix(child, root) &&
            child[strlen(root)] == '/') {
            relative = child + strlen(root) + 1;
        }
        if (types_only) {
            if (!g_str_has_suffix(name, ".java")) {
                g_free(child);
                continue;
            }
            char *content = NULL;
            gsize len = 0;
            gboolean added = FALSE;
            if (g_file_get_contents(child, &content, &len, NULL)) {
                GPtrArray *symbols = rh_java_outline(content);
                for (guint i = 0; i < symbols->len && *count < 4000; i++) {
                    RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
                    if (sym->kind == RH_JAVA_KIND_CLASS ||
                        sym->kind == RH_JAVA_KIND_INTERFACE ||
                        sym->kind == RH_JAVA_KIND_ENUM ||
                        sym->kind == RH_JAVA_KIND_RECORD ||
                        sym->kind == RH_JAVA_KIND_ANNOTATION) {
                        char *id = g_strdup_printf("%s\t%d\t0", child,
                                                   MAX(0, sym->line - 1));
                        rh_quick_pick_add(picker, id, sym->name, relative,
                                          NULL);
                        g_free(id);
                        (*count)++;
                        added = TRUE;
                    }
                }
                rh_java_outline_free(symbols);
                g_free(content);
            }
            if (!added) {
                char *stem = g_strndup(name, strlen(name) - 5);
                char *id = g_strdup_printf("%s\t0\t0", child);
                rh_quick_pick_add(picker, id, stem, relative, NULL);
                g_free(id);
                g_free(stem);
                (*count)++;
            }
        } else {
            char *id = g_strdup_printf("%s\t0\t0", child);
            rh_quick_pick_add(picker, id, name, relative, NULL);
            g_free(id);
            (*count)++;
        }
        g_free(child);
    }
    g_dir_close(handle);
}

static void present_workspace_picker(RhApp *self, const char *title,
                                     const char *placeholder,
                                     gboolean types_only) {
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = title;
    opts.placeholder = placeholder;
    opts.empty_text = types_only ? "No matching Java types"
                                 : "No matching resources";
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    guint count = 0;
    collect_open_entries(self, picker, root, types_only, &count);
    rh_quick_pick_refresh(picker);
    rh_quick_pick_present(picker, on_quick_pick_location, self, NULL, NULL);
}

static void action_open_type(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action; (void)parameter;
    present_workspace_picker(user_data, "Open Type", "Type name (e.g. App)",
                             TRUE);
}

static void action_open_resource(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action; (void)parameter;
    present_workspace_picker(user_data, "Open Resource",
                             "File name or path", FALSE);
}

typedef struct {
    RhApp *app;
    char *path;
} ComparePickCtx;

static void on_history_pick_activate(const char *id, gpointer user_data) {
    ComparePickCtx *ctx = user_data;
    if (ctx == NULL || ctx->app == NULL || id == NULL) {
        return;
    }
    GError *error = NULL;
    char *old_text = rh_history_read(id, &error);
    g_clear_error(&error);
    if (old_text == NULL) {
        append_output(ctx->app, "==> Cannot read local history snapshot");
        return;
    }
    open_file(ctx->app, ctx->path);
    RhEditor *editor = active_editor(ctx->app);
    char *current = editor != NULL ? rh_editor_get_text(editor, NULL)
                                   : g_strdup("");
    char *label = g_path_get_basename(id);
    if (strlen(label) > 20) {
        label[20] = '\0';
    }
    rh_diff_dialog_present(ctx->app->window, "Compare with Local History",
                           "Previous snapshot", old_text, "Current",
                           current != NULL ? current : "");
    g_free(label);
    g_free(old_text);
    g_free(current);
}

static void on_compare_pick_destroy(gpointer data) {
    ComparePickCtx *ctx = data;
    if (ctx == NULL) {
        return;
    }
    g_free(ctx->path);
    g_free(ctx);
}

static void action_compare_history(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        append_output(self, "==> Save the file before comparing history");
        return;
    }
    GPtrArray *snapshots = rh_history_list(path);
    if (snapshots->len == 0) {
        g_ptr_array_unref(snapshots);
        append_output(self, "==> No local history snapshots for this file yet");
        return;
    }
    ComparePickCtx *ctx = g_new0(ComparePickCtx, 1);
    ctx->app = self;
    ctx->path = g_strdup(path);
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Local History";
    opts.placeholder = "Select a snapshot";
    opts.empty_text = "No snapshots";
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    for (guint i = 0; i < snapshots->len; i++) {
        const char *snap = g_ptr_array_index(snapshots, i);
        char *base = g_path_get_basename(snap);
        gint64 us = g_ascii_strtoll(base, NULL, 10);
        GDateTime *dt = g_date_time_new_from_unix_local(us / 1000000);
        char *when = dt != NULL
            ? g_date_time_format(dt, "%Y-%m-%d %H:%M:%S") : g_strdup(base);
        char *detail = i == 0 ? "Newest snapshot" : "Snapshot";
        rh_quick_pick_add(picker, snap, when, detail, NULL);
        g_free(when);
        if (dt != NULL) {
            g_date_time_unref(dt);
        }
        g_free(base);
    }
    g_ptr_array_unref(snapshots);
    rh_quick_pick_refresh(picker);
    rh_quick_pick_present(picker, on_history_pick_activate, ctx,
                          on_compare_pick_destroy, ctx);
}

static void replace_editor_text_keep_cursor(RhEditor *editor,
                                            const char *next) {
    char *old = rh_editor_get_text(editor, NULL);
    if (old == NULL || next == NULL || g_strcmp0(old, next) == 0) {
        g_free(old);
        return;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int old_count = (int)g_utf8_strlen(old, -1);
    int new_count = (int)g_utf8_strlen(next, -1);
    rh_editor_replace_range(editor, 0, old_count, next);
    rh_editor_set_cursor_offset(editor, MIN(cursor, new_count));
    g_free(old);
}

static void action_trim_whitespace(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor == NULL) {
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    char *trimmed = rh_cleanup_trim_trailing_whitespace(text);
    replace_editor_text_keep_cursor(editor, trimmed);
    g_free(text);
    g_free(trimmed);
}

static void action_cleanup_document(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    const char *profile = rh_settings_get_cleanup_profile(self->settings);
    const char *profile_label = "Eclipse [built-in]";
    guint count = rh_cleanup_profile_count();
    for (guint i = 0; i < count; i++) {
        if (g_strcmp0(rh_cleanup_profile_id(i), profile) == 0) {
            profile_label = rh_cleanup_profile_label(i);
            break;
        }
    }
    char *text = rh_editor_get_text(editor, NULL);
    char *next = rh_cleanup_apply_profile(text, profile);
    replace_editor_text_keep_cursor(editor, next);
    g_free(text);
    g_free(next);
    char *msg = g_strdup_printf("==> Clean Up applied (%s)", profile_label);
    append_output(self, msg);
    g_free(msg);
    if (editor_is_java_source(editor) && rh_lsp_bridge_is_ready(self->lsp)) {
        rh_lsp_bridge_organize_imports(self->lsp, editor);
    }
}

static void on_java_wizard_done(const char *path, gboolean is_dir,
                                gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || path == NULL) {
        return;
    }
    reload_project_tree(self);
    if (is_dir) {
        rh_project_tree_expand(self->project_tree, path);
        char *msg = g_strdup_printf("==> Created folder %s", path);
        append_output(self, msg);
        g_free(msg);
        refresh_tasks_panel(self);
    } else {
        refresh_tasks_panel(self);
        refresh_tests_panel(self);
        rh_lsp_bridge_notify_file_changed(self->lsp, path, 1);
        open_file(self, path);
    }
}

static void action_new_java_type(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    rh_java_type_wizard_present(self->window, root, on_java_wizard_done, self);
}

static void action_new_java_package(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    rh_java_package_wizard_present(self->window, root, on_java_wizard_done,
                                   self);
}

static void action_new_junit_test(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    rh_java_junit_wizard_present(self->window, root, on_java_wizard_done,
                                 self);
}

static void action_new_source_folder(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    rh_java_source_folder_wizard_present(self->window, root,
                                         on_java_wizard_done, self);
}

static void undo_file_free(gpointer data) {
    UndoFile *file = data;
    if (file == NULL) {
        return;
    }
    g_free(file->path);
    g_free(file->content);
    g_free(file);
}

static void refactor_edit_free(gpointer data) {
    RefactorEdit *edit = data;
    if (edit == NULL) {
        return;
    }
    if (edit->files != NULL) {
        g_ptr_array_unref(edit->files);
    }
    g_free(edit);
}

static void add_undo_uri(RhApp *self, const char *uri, GHashTable *seen,
                         GPtrArray *files) {
    if (uri == NULL || uri[0] == '\0' || !g_str_has_prefix(uri, "file://")) {
        return;
    }
    GError *error = NULL;
    char *path = g_filename_from_uri(uri, NULL, &error);
    g_clear_error(&error);
    if (path == NULL) {
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    g_free(path);
    if (g_hash_table_contains(seen, canonical)) {
        g_free(canonical);
        return;
    }
    g_hash_table_add(seen, canonical);
    char *content = NULL;
    RhEditorTab *tab = find_tab_by_path(self, canonical);
    if (tab != NULL) {
        content = rh_editor_get_text(tab->editor, NULL);
    } else if (g_file_test(canonical, G_FILE_TEST_IS_REGULAR)) {
        gsize len = 0;
        if (!g_file_get_contents(canonical, &content, &len, NULL)) {
            content = NULL;
        }
    }
    if (content == NULL) {
        return;
    }
    UndoFile *file = g_new0(UndoFile, 1);
    file->path = g_strdup(canonical);
    file->content = content;
    g_ptr_array_add(files, file);
}

static void collect_edit_uris(RhApp *self, JsonNode *node, GHashTable *seen,
                              GPtrArray *files, int depth) {
    if (node == NULL || depth > 6) {
        return;
    }
    if (!JSON_NODE_HOLDS_OBJECT(node)) {
        return;
    }
    JsonObject *obj = json_node_get_object(node);
    if (json_object_has_member(obj, "changes")) {
        JsonNode *changes = json_object_get_member(obj, "changes");
        if (JSON_NODE_HOLDS_OBJECT(changes)) {
            GList *members = json_object_get_members(
                json_node_get_object(changes));
            for (GList *l = members; l != NULL; l = l->next) {
                add_undo_uri(self, l->data, seen, files);
            }
            g_list_free(members);
        }
    }
    if (json_object_has_member(obj, "documentChanges")) {
        JsonNode *dc = json_object_get_member(obj, "documentChanges");
        if (JSON_NODE_HOLDS_ARRAY(dc)) {
            JsonArray *arr = json_node_get_array(dc);
            guint n = json_array_get_length(arr);
            for (guint i = 0; i < n; i++) {
                JsonNode *item = json_array_get_element(arr, i);
                if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
                    continue;
                }
                JsonObject *io = json_node_get_object(item);
                if (json_object_has_member(io, "textDocument")) {
                    JsonNode *td = json_object_get_member(io, "textDocument");
                    if (td != NULL && JSON_NODE_HOLDS_OBJECT(td)) {
                        add_undo_uri(self, json_object_get_string_member_with_default(
                            json_node_get_object(td), "uri", ""), seen, files);
                    }
                }
                if (json_object_has_member(io, "oldUri")) {
                    add_undo_uri(self, json_object_get_string_member_with_default(
                        io, "oldUri", ""), seen, files);
                }
                if (json_object_has_member(io, "newUri")) {
                    add_undo_uri(self, json_object_get_string_member_with_default(
                        io, "newUri", ""), seen, files);
                }
                if (json_object_has_member(io, "uri")) {
                    add_undo_uri(self, json_object_get_string_member_with_default(
                        io, "uri", ""), seen, files);
                }
            }
        }
    }
}

static void on_workspace_edit_before(JsonNode *edit, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || edit == NULL) {
        return;
    }
    if (self->pending_refactor_undo != NULL) {
        refactor_edit_free(self->pending_refactor_undo);
        self->pending_refactor_undo = NULL;
    }
    RefactorEdit *undo = g_new0(RefactorEdit, 1);
    undo->files = g_ptr_array_new_with_free_func(undo_file_free);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    collect_edit_uris(self, edit, seen, undo->files, 0);
    g_hash_table_destroy(seen);
    if (undo->files->len == 0) {
        refactor_edit_free(undo);
        return;
    }
    self->pending_refactor_undo = undo;
}

static void on_workspace_edit_after(JsonNode *edit, gpointer user_data) {
    (void)edit;
    RhApp *self = user_data;
    if (self == NULL || self->pending_refactor_undo == NULL) {
        return;
    }
    RefactorEdit *undo = self->pending_refactor_undo;
    self->pending_refactor_undo = NULL;
    if (self->refactor_undo_stack->len >= 10) {
        g_ptr_array_remove_index(self->refactor_undo_stack, 0);
    }
    g_ptr_array_add(self->refactor_undo_stack, undo);
    show_toast(self, "Refactoring applied — Undo Last Refactoring can revert it");
}

static void action_undo_refactoring(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    if (self->refactor_undo_stack == NULL ||
        self->refactor_undo_stack->len == 0) {
        append_output(self, "==> No refactoring to undo");
        return;
    }
    guint index = self->refactor_undo_stack->len - 1;
    RefactorEdit *undo = g_ptr_array_steal_index(self->refactor_undo_stack,
                                                 index);
    guint restored = 0;
    for (guint i = 0; i < undo->files->len; i++) {
        UndoFile *file = g_ptr_array_index(undo->files, i);
        RhEditorTab *tab = find_tab_by_path(self, file->path);
        if (tab != NULL) {
            char *old = rh_editor_get_text(tab->editor, NULL);
            int count = old != NULL ? (int)g_utf8_strlen(old, -1) : 0;
            g_free(old);
            rh_editor_replace_range(tab->editor, 0, count, file->content);
            rh_editor_set_cursor_offset(tab->editor, 0);
            if (self->lsp != NULL) {
                rh_lsp_bridge_document_changed(self->lsp, tab->editor);
            }
            refresh_tab_label(self, tab);
            restored++;
        } else {
            GError *error = NULL;
            if (rh_write_file_atomic(file->path, file->content,
                                     strlen(file->content), &error)) {
                if (self->lsp != NULL) {
                    rh_lsp_bridge_notify_file_changed(self->lsp, file->path, 2);
                }
                restored++;
            } else {
                g_clear_error(&error);
            }
        }
    }
    refactor_edit_free(undo);
    char *msg = g_strdup_printf("==> Undid last refactoring (%u file%s)",
                                restored, restored == 1 ? "" : "s");
    append_output(self, msg);
    g_free(msg);
    show_toast(self, "Refactoring undone");
}

static void app_breakpoint_free(gpointer data) {
    AppBreakpoint *bp = data;
    if (bp == NULL) {
        return;
    }
    g_free(bp->path);
    g_free(bp->class_name);
    g_free(bp);
}

static AppBreakpoint *find_breakpoint(RhApp *self, const char *path,
                                      int line) {
    if (self == NULL || self->breakpoints == NULL) {
        return NULL;
    }
    for (guint i = 0; i < self->breakpoints->len; i++) {
        AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, i);
        if (bp->line == line && g_strcmp0(bp->path, path) == 0) {
            return bp;
        }
    }
    return NULL;
}

static void refresh_editor_breakpoint_markers(RhApp *self, RhEditor *editor) {
    if (self == NULL || editor == NULL) {
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        rh_editor_set_breakpoints(editor, NULL, 0);
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    GArray *lines = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < self->breakpoints->len; i++) {
        AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, i);
        if (g_strcmp0(bp->path, canonical) == 0) {
            g_array_append_val(lines, bp->line);
        }
    }
    rh_editor_set_breakpoints(editor, (const int *)lines->data, lines->len);
    g_array_free(lines, TRUE);
    g_free(canonical);
}

static void refresh_all_breakpoint_markers(RhApp *self) {
    if (self == NULL) {
        return;
    }
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        refresh_editor_breakpoint_markers(self, tab->editor);
    }
}

static void refresh_debug_breakpoints_panel(RhApp *self) {
    if (self == NULL || self->debug_panel == NULL) {
        return;
    }
    JsonArray *arr = json_array_new();
    for (guint i = 0; i < self->breakpoints->len; i++) {
        AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, i);
        JsonObject *obj = json_object_new();
        json_object_set_int_member(obj, "id", bp->id);
        json_object_set_string_member(obj, "class_name",
                                      bp->class_name != NULL ? bp->class_name : "");
        json_object_set_int_member(obj, "line", bp->line + 1);
        json_array_add_object_element(arr, obj);
    }
    JsonNode *node = json_node_new(JSON_NODE_ARRAY);
    json_node_init_array(node, arr);
    json_array_unref(arr);
    rh_debug_panel_set_breakpoints(self->debug_panel, node);
    json_node_free(node);
}

static char *debug_class_name_for_editor(RhEditor *editor) {
    if (editor == NULL) {
        return NULL;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || !g_str_has_suffix(path, ".java")) {
        return NULL;
    }
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return NULL;
    }
    char *pkg = rh_java_package_name(text);
    g_free(text);
    const char *base = rh_path_basename(path);
    char *stem = base != NULL && strlen(base) > 5
        ? g_strndup(base, strlen(base) - 5) : g_strdup("Unknown");
    char *fqcn = pkg[0] != '\0' ? g_strdup_printf("%s.%s", pkg, stem)
                                 : g_strdup(stem);
    g_free(pkg);
    g_free(stem);
    return fqcn;
}

static void debug_call(RhApp *self, const char *method, JsonObject *params,
                       RhEngineResponseFunc callback, gpointer user_data) {
    if (!ensure_engine(self)) {
        if (params != NULL) {
            json_object_unref(params);
        }
        if (callback != NULL) {
            callback(self->engine, FALSE, NULL, "engine unavailable",
                     user_data);
        }
        return;
    }
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    GError *error = NULL;
    guint64 id = rh_engine_call(self->engine, method, node, callback,
                                user_data, &error);
    if (id == 0) {
        const char *message = error != NULL ? error->message
                                            : "debugger call failed";
        append_output(self, message);
        if (callback != NULL) {
            callback(self->engine, FALSE, NULL, message, user_data);
        }
        g_clear_error(&error);
    }
    json_node_free(node);
}

typedef struct {
    RhApp *app;
    char *path;
    int line;
} BreakpointCtx;

static void on_set_breakpoint_response(RhEngine *engine, gboolean ok,
                                       JsonNode *result,
                                       const char *error_message,
                                       gpointer user_data) {
    (void)engine;
    BreakpointCtx *ctx = user_data;
    RhApp *self = ctx != NULL ? ctx->app : NULL;
    if (self != NULL) {
        if (ok && result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
            JsonObject *obj = json_node_get_object(result);
            long id = json_object_get_int_member_with_default(obj, "id", 0);
            AppBreakpoint *bp = find_breakpoint(self, ctx->path, ctx->line);
            if (bp != NULL) {
                bp->id = id;
            }
            refresh_debug_breakpoints_panel(self);
        } else if (!ok) {
            char *msg = g_strdup_printf("==> Cannot set breakpoint: %s",
                                        error_message != NULL ? error_message
                                                              : "unknown error");
            append_output(self, msg);
            g_free(msg);
        }
    }
    if (ctx != NULL) {
        g_free(ctx->path);
        g_free(ctx);
    }
}

static void debug_install_breakpoints(RhApp *self) {
    if (self == NULL || !self->debug_active) {
        return;
    }
    for (guint i = 0; i < self->breakpoints->len; i++) {
        AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, i);
        JsonObject *params = json_object_new();
        json_object_set_string_member(params, "class_name",
                                      bp->class_name != NULL ? bp->class_name : "");
        json_object_set_int_member(params, "line", bp->line + 1);
        BreakpointCtx *ctx = g_new0(BreakpointCtx, 1);
        ctx->app = self;
        ctx->path = g_strdup(bp->path);
        ctx->line = bp->line;
        debug_call(self, "debug.setBreakpoint", params,
                   on_set_breakpoint_response, ctx);
    }
}

static void on_debug_eval_response(RhEngine *engine, gboolean ok,
                                   JsonNode *result, const char *error_message,
                                   gpointer user_data) {
    (void)engine;
    RhApp *self = user_data;
    if (self == NULL || self->debug_panel == NULL) {
        return;
    }
    if (!ok) {
        char *msg = g_strdup_printf("Error: %s",
                                    error_message != NULL ? error_message
                                                          : "evaluation failed");
        rh_debug_panel_set_evaluation(self->debug_panel, msg);
        g_free(msg);
        return;
    }
    if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        JsonObject *obj = json_node_get_object(result);
        const char *value = json_object_get_string_member_with_default(
            obj, "value", "");
        const char *type = json_object_get_string_member_with_default(
            obj, "type", "");
        char *text = type[0] != '\0' ? g_strdup_printf("= %s  (%s)", value, type)
                                     : g_strdup_printf("= %s", value);
        rh_debug_panel_set_evaluation(self->debug_panel, text);
        g_free(text);
    }
}

static void on_debug_variables_response(RhEngine *engine, gboolean ok,
                                        JsonNode *result,
                                        const char *error_message,
                                        gpointer user_data) {
    (void)engine;
    (void)error_message;
    RhApp *self = user_data;
    if (self == NULL || self->debug_panel == NULL || !ok || result == NULL) {
        return;
    }
    if (JSON_NODE_HOLDS_OBJECT(result)) {
        JsonObject *obj = json_node_get_object(result);
        if (json_object_has_member(obj, "variables")) {
            rh_debug_panel_set_variables(
                self->debug_panel, json_object_get_member(obj, "variables"));
        }
    }
}

static void on_debug_panel_command(const char *command, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || command == NULL) {
        return;
    }
    JsonObject *params = json_object_new();
    if (g_strcmp0(command, "resume") == 0) {
        debug_call(self, "debug.resume", params, NULL, NULL);
        if (self->debug_panel != NULL) {
            rh_debug_panel_set_status(self->debug_panel, "Running");
        }
    } else if (g_strcmp0(command, "suspend") == 0) {
        debug_call(self, "debug.suspend", params, NULL, NULL);
    } else if (g_strcmp0(command, "step_over") == 0 ||
               g_strcmp0(command, "step_into") == 0 ||
               g_strcmp0(command, "step_out") == 0) {
        const char *kind = g_strcmp0(command, "step_into") == 0 ? "into"
                          : g_strcmp0(command, "step_out") == 0 ? "out" : "over";
        json_object_set_string_member(params, "kind", kind);
        debug_call(self, "debug.step", params, NULL, NULL);
        if (self->debug_panel != NULL) {
            rh_debug_panel_set_status(self->debug_panel, "Stepping…");
        }
    } else if (g_strcmp0(command, "stop") == 0) {
        debug_call(self, "debug.disconnect", params, NULL, NULL);
    } else {
        json_object_unref(params);
    }
}

static void on_debug_panel_eval(const char *expression, int frame,
                                gpointer user_data) {
    RhApp *self = user_data;
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "expression", expression);
    json_object_set_int_member(params, "frame", frame);
    debug_call(self, "debug.evaluate", params, on_debug_eval_response, self);
}

static void on_debug_panel_frame(int frame, gpointer user_data) {
    RhApp *self = user_data;
    JsonObject *params = json_object_new();
    json_object_set_int_member(params, "frame", frame);
    debug_call(self, "debug.variables", params, on_debug_variables_response,
               self);
}

static void on_debug_panel_remove_bp(long id, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL) {
        return;
    }
    if (self->debug_active && id > 0) {
        JsonObject *params = json_object_new();
        json_object_set_int_member(params, "id", id);
        debug_call(self, "debug.removeBreakpoint", params, NULL, NULL);
    }
    for (gint i = (gint)self->breakpoints->len - 1; i >= 0; i--) {
        AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, (guint)i);
        if (bp->id == id) {
            g_ptr_array_remove_index(self->breakpoints, (guint)i);
        }
    }
    refresh_all_breakpoint_markers(self);
    refresh_debug_breakpoints_panel(self);
}

static void on_debug_launch_response(RhEngine *engine, gboolean ok,
                                     JsonNode *result,
                                     const char *error_message,
                                     gpointer user_data) {
    (void)engine;
    (void)result;
    RhApp *self = user_data;
    if (self == NULL) {
        return;
    }
    self->debug_starting = FALSE;
    if (!ok) {
        char *msg = g_strdup_printf("==> Cannot start debuggee: %s",
                                    error_message != NULL ? error_message
                                                          : "unknown error");
        append_output(self, msg);
        g_free(msg);
        if (self->debug_panel != NULL) {
            rh_debug_panel_clear_session(self->debug_panel, "Launch failed");
        }
        return;
    }
    self->debug_active = TRUE;
    if (self->debug_install_bps) {
        debug_install_breakpoints(self);
    }
    if (self->debug_run_mode) {
        /* Running without debug: let the program run freely; breakpoints
         * remain visually recorded for the next debug session. */
    }
}

static void handle_debug_event(RhApp *self, const char *event,
                               JsonNode *data) {
    JsonObject *obj = (data != NULL && JSON_NODE_HOLDS_OBJECT(data))
                          ? json_node_get_object(data) : NULL;
    if (g_strcmp0(event, "debug.started") == 0) {
        self->debug_active = TRUE;
        if (self->debug_panel != NULL) {
            rh_debug_panel_clear_session(self->debug_panel, "Running");
        }
        if (self->bottom_notebook != NULL && self->debug_page != NULL) {
            int page = gtk_notebook_page_num(GTK_NOTEBOOK(self->bottom_notebook),
                                             self->debug_page);
            if (page >= 0 &&
                gtk_notebook_get_current_page(GTK_NOTEBOOK(self->bottom_notebook)) ==
                    (int)gtk_notebook_get_n_pages(GTK_NOTEBOOK(self->bottom_notebook)) - 1) {
                gtk_notebook_set_current_page(GTK_NOTEBOOK(self->bottom_notebook),
                                              (int)page);
            }
        }
    } else if (g_strcmp0(event, "debug.output") == 0 && obj != NULL) {
        const char *stream = json_object_get_string_member_with_default(
            obj, "stream", "stdout");
        const char *line = json_object_get_string_member_with_default(
            obj, "line", "");
        char *text = g_strcmp0(stream, "stderr") == 0
            ? g_strdup_printf("[stderr] %s", line) : g_strdup(line);
        append_output(self, text);
        g_free(text);
    } else if (g_strcmp0(event, "debug.suspended") == 0 && obj != NULL) {
        const char *reason = json_object_get_string_member_with_default(
            obj, "reason", "breakpoint");
        const char *file = json_object_get_string_member_with_default(
            obj, "file", "");
        const char *thread = json_object_get_string_member_with_default(
            obj, "thread_name", "");
        int line = (int)json_object_get_int_member_with_default(obj, "line", 0);
        GString *summary = g_string_new(NULL);
        if (g_strcmp0(reason, "breakpoint") == 0) {
            g_string_append(summary, "Paused at breakpoint");
        } else if (g_strcmp0(reason, "step") == 0) {
            g_string_append(summary, "Paused after step");
        } else if (g_strcmp0(reason, "exception") == 0) {
            g_string_append(summary, "Paused on exception");
        } else {
            g_string_append(summary, "Paused");
        }
        if (file[0] != '\0') {
            g_string_append_printf(summary, " at %s:%d", file, line);
        }
        if (thread[0] != '\0') {
            g_string_append_printf(summary, " [%s]", thread);
        }
        JsonNode *stack = json_object_has_member(obj, "stack")
            ? json_object_get_member(obj, "stack") : NULL;
        JsonNode *variables = json_object_has_member(obj, "variables")
            ? json_object_get_member(obj, "variables") : NULL;
        if (self->debug_panel != NULL) {
            rh_debug_panel_set_suspended(self->debug_panel, summary->str,
                                         stack, variables);
        }
        g_string_free(summary, TRUE);
        append_output(self, "==> Debugger paused");
        if (self->bottom_notebook != NULL && self->debug_page != NULL) {
            int page = gtk_notebook_page_num(GTK_NOTEBOOK(self->bottom_notebook),
                                             self->debug_page);
            if (page >= 0) {
                gtk_notebook_set_current_page(GTK_NOTEBOOK(self->bottom_notebook),
                                              (int)page);
            }
            gtk_widget_set_visible(self->output_panel, TRUE);
        }
    } else if (g_strcmp0(event, "debug.exception") == 0 && obj != NULL) {
        const char *exc = json_object_get_string_member_with_default(
            obj, "exception", "");
        if (exc[0] != '\0') {
            char *text = g_strdup_printf("==> Exception: %s", exc);
            append_output(self, text);
            g_free(text);
        }
    } else if (g_strcmp0(event, "debug.terminated") == 0) {
        self->debug_active = FALSE;
        int exit_code = obj != NULL
            ? (int)json_object_get_int_member_with_default(obj, "exit_code", -1)
            : -1;
        if (self->debug_panel != NULL) {
            rh_debug_panel_clear_session(self->debug_panel, "Terminated");
        }
        char *msg = g_strdup_printf("==> Debug session terminated (exit %d)",
                                    exit_code);
        append_output(self, msg);
        g_free(msg);
        for (guint i = 0; i < self->breakpoints->len; i++) {
            AppBreakpoint *bp = g_ptr_array_index(self->breakpoints, i);
            bp->id = 0;
        }
        refresh_debug_breakpoints_panel(self);
    }
}

static void action_debug_toggle_breakpoint(GSimpleAction *action,
                                           GVariant *parameter,
                                           gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL || !editor_is_java_source(editor)) {
        append_output(self, "==> Open a Java file to toggle a breakpoint");
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    int line1 = 1, col1 = 1;
    rh_editor_get_cursor(editor, &line1, &col1);
    int line0 = MAX(0, line1 - 1);
    AppBreakpoint *existing = find_breakpoint(self, canonical, line0);
    if (existing != NULL) {
        if (self->debug_active && existing->id > 0) {
            JsonObject *params = json_object_new();
            json_object_set_int_member(params, "id", existing->id);
            debug_call(self, "debug.removeBreakpoint", params, NULL, NULL);
        }
        for (guint i = 0; i < self->breakpoints->len; i++) {
            if (g_ptr_array_index(self->breakpoints, i) == existing) {
                g_ptr_array_remove_index(self->breakpoints, i);
                break;
            }
        }
        append_output(self, "==> Breakpoint removed");
    } else {
        char *class_name = debug_class_name_for_editor(editor);
        if (class_name == NULL) {
            g_free(canonical);
            return;
        }
        AppBreakpoint *bp = g_new0(AppBreakpoint, 1);
        bp->path = g_strdup(canonical);
        bp->class_name = class_name;
        bp->line = line0;
        g_ptr_array_add(self->breakpoints, bp);
        if (self->debug_active) {
            JsonObject *params = json_object_new();
            json_object_set_string_member(params, "class_name", bp->class_name);
            json_object_set_int_member(params, "line", bp->line + 1);
            BreakpointCtx *ctx = g_new0(BreakpointCtx, 1);
            ctx->app = self;
            ctx->path = g_strdup(bp->path);
            ctx->line = bp->line;
            debug_call(self, "debug.setBreakpoint", params,
                       on_set_breakpoint_response, ctx);
        }
        char *msg = g_strdup_printf("==> Breakpoint added at %s:%d",
                                    bp->class_name, bp->line + 1);
        append_output(self, msg);
        g_free(msg);
    }
    g_free(canonical);
    refresh_all_breakpoint_markers(self);
    refresh_debug_breakpoints_panel(self);
}

static void collect_debug_jars(JsonArray *cp, const char *dir, guint *count) {
    if (dir == NULL || cp == NULL || count == NULL || *count >= 200) {
        return;
    }
    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle == NULL) {
        return;
    }
    const char *name = NULL;
    while (*count < 200 && (name = g_dir_read_name(handle)) != NULL) {
        if (name[0] == '.') {
            continue;
        }
        char *child = g_build_filename(dir, name, NULL);
        GStatBuf st;
        if (g_lstat(child, &st) == 0) {
            if (S_ISDIR(st.st_mode) && !rh_workspace_is_ignored_dir(name)) {
                collect_debug_jars(cp, child, count);
            } else if (S_ISREG(st.st_mode) && g_str_has_suffix(name, ".jar")) {
                json_array_add_string(cp, child);
                (*count)++;
            }
        }
        g_free(child);
    }
    g_dir_close(handle);
}

static void remember_last_launch(RhApp *self, const char *main_class,
                                 const char *args, const char *vm_args,
                                 const char *working_dir, const char *env,
                                 gboolean debug_mode) {
    g_free(self->last_launch_main);
    self->last_launch_main = g_strdup(main_class);
    g_free(self->last_launch_args);
    self->last_launch_args = g_strdup(args != NULL ? args : "");
    g_free(self->last_launch_vm_args);
    self->last_launch_vm_args = g_strdup(vm_args != NULL ? vm_args : "");
    g_free(self->last_launch_dir);
    self->last_launch_dir = g_strdup(working_dir != NULL ? working_dir : "");
    g_free(self->last_launch_env);
    self->last_launch_env = g_strdup(env != NULL ? env : "");
    self->last_launch_debug = debug_mode;
}

static void launch_java_application(RhApp *self, const char *main_class,
                                    const char *program_args,
                                    const char *vm_args,
                                    const char *working_dir,
                                    const char *env_text,
                                    gboolean debug_mode) {
    if (main_class == NULL || main_class[0] == '\0') {
        append_output(self, "==> Main class is required");
        return;
    }
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder before running Java");
        return;
    }
    char *resolved_dir = NULL;
    if (working_dir != NULL && working_dir[0] != '\0') {
        resolved_dir = g_path_is_absolute(working_dir)
            ? g_strdup(working_dir)
            : g_build_filename(root, working_dir, NULL);
    } else {
        resolved_dir = g_strdup(root);
    }
    if (!g_file_test(resolved_dir, G_FILE_TEST_IS_DIR)) {
        char *msg = g_strdup_printf("==> Working directory does not exist: %s",
                                    resolved_dir);
        append_output(self, msg);
        g_free(msg);
        g_free(resolved_dir);
        return;
    }
    char **env_keys = NULL;
    char **env_values = NULL;
    GError *env_error = NULL;
    if (!rh_java_runs_parse_env(env_text, &env_keys, &env_values,
                                &env_error)) {
        char *msg = g_strdup_printf("==> Invalid environment: %s",
            env_error != NULL ? env_error->message : "parse error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&env_error);
        g_free(resolved_dir);
        return;
    }
    if (!ensure_engine(self)) {
        g_strfreev(env_keys);
        g_strfreev(env_values);
        g_free(resolved_dir);
        return;
    }
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "workspace", root);
    json_object_set_string_member(params, "main_class", main_class);
    const char *project_jdk = rh_settings_get_project_jdk(self->settings);
    if (project_jdk != NULL && project_jdk[0] != '\0') {
        json_object_set_string_member(params, "java_home", project_jdk);
    }
    JsonArray *cp = json_array_new();
    static const char *const class_dirs[] = {
        "build/classes/java/main", "build/resources/main",
        "build/classes/java/test", "build/resources/test",
        "out/production/classes", "out/classes", "target/classes", "bin",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(class_dirs); i++) {
        char *dir = g_build_filename(root, class_dirs[i], NULL);
        if (g_file_test(dir, G_FILE_TEST_IS_DIR)) {
            json_array_add_string(cp, dir);
        }
        g_free(dir);
    }
    guint jar_count = 0;
    char *libs = g_build_filename(root, "build", "libs", NULL);
    collect_debug_jars(cp, libs, &jar_count);
    g_free(libs);
    libs = g_build_filename(root, "libs", NULL);
    collect_debug_jars(cp, libs, &jar_count);
    g_free(libs);
    json_object_set_array_member(params, "classpath", cp);
    json_object_set_string_member(params, "args",
                                  program_args != NULL ? program_args : "");
    json_object_set_string_member(params, "vm_args",
                                  vm_args != NULL ? vm_args : "");
    json_object_set_string_member(params, "working_dir", resolved_dir);
    JsonObject *env_obj = json_object_new();
    for (guint i = 0; env_keys != NULL && env_keys[i] != NULL; i++) {
        json_object_set_string_member(env_obj, env_keys[i],
                                      env_values[i] != NULL ? env_values[i] : "");
    }
    json_object_set_object_member(params, "env", env_obj);
    g_strfreev(env_keys);
    g_strfreev(env_values);

    self->debug_starting = TRUE;
    self->debug_run_mode = !debug_mode;
    self->debug_install_bps = debug_mode;
    remember_last_launch(self, main_class, program_args, vm_args,
                         resolved_dir, env_text, debug_mode);
    char *msg = debug_mode
        ? g_strdup_printf("==> Starting debugger for %s", main_class)
        : g_strdup_printf("==> Running %s", main_class);
    append_output(self, msg);
    g_free(msg);
    debug_call(self, "debug.launch", params, on_debug_launch_response, self);
    g_free(resolved_dir);
}

static void debug_launch_java(RhApp *self, gboolean debug_mode) {
    RhEditor *editor = active_editor(self);
    if (editor == NULL || !editor_is_java_source(editor)) {
        append_output(self, "==> Open a Java file with a main method first");
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    char *main_class = text != NULL ? rh_java_find_main_class(text) : NULL;
    g_free(text);
    if (main_class == NULL) {
        append_output(self, "==> No static void main(String[] args) method found");
        return;
    }
    launch_java_application(self, main_class, "", "", NULL, NULL, debug_mode);
    g_free(main_class);
}

static void on_java_runs_saved(const RhJavaRuns *runs, gpointer user_data) {
    RhApp *self = user_data;
    RhJavaRuns *copy = rh_java_runs_clone(runs);
    rh_java_runs_free(self->java_runs);
    self->java_runs = copy;
    char *path = rh_java_runs_default_path();
    GError *error = NULL;
    if (!rh_java_runs_save(self->java_runs, path, &error)) {
        char *msg = g_strdup_printf("==> Cannot save Java run configurations: %s",
            error != NULL ? error->message : "unknown error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&error);
    } else {
        append_output(self, "==> Java run configurations saved");
    }
    g_free(path);
}

static void open_java_runs_manager(RhApp *self) {
    rh_java_runs_dialog_present(self->window, self->java_runs,
                                on_java_runs_saved, self);
}

typedef struct {
    RhApp *app;
    gboolean debug_mode;
} JavaConfigPickCtx;

static void on_java_config_picked(const char *id, gpointer user_data) {
    JavaConfigPickCtx *ctx = user_data;
    RhApp *self = ctx->app;
    if (id == NULL) {
        return;
    }
    if (g_strcmp0(id, "@manage") == 0) {
        open_java_runs_manager(self);
        return;
    }
    guint index = 0;
    if (!rh_java_runs_find(self->java_runs, id, &index)) {
        char *msg = g_strdup_printf("==> Unknown Java configuration: %s", id);
        append_output(self, msg);
        g_free(msg);
        return;
    }
    RhJavaRunView view = {0};
    if (rh_java_runs_get(self->java_runs, index, &view)) {
        launch_java_application(self, view.main_class, view.args,
                                view.vm_args, view.working_dir, view.env,
                                ctx->debug_mode);
    }
}

static void present_java_config_picker(RhApp *self, gboolean debug_mode) {
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = debug_mode ? "Debug Java Configuration"
                            : "Run Java Configuration";
    opts.placeholder = "Search saved Java run configurations";
    opts.empty_text = "No saved Java run configurations";
    opts.width = 660;
    opts.height = 440;
    opts.max_results = 200;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    guint count = rh_java_runs_count(self->java_runs);
    for (guint i = 0; i < count; i++) {
        RhJavaRunView view = {0};
        if (!rh_java_runs_get(self->java_runs, i, &view)) {
            continue;
        }
        GString *detail = g_string_new(view.main_class);
        if (view.args != NULL && view.args[0] != '\0') {
            g_string_append_c(detail, ' ');
            g_string_append(detail, view.args);
        }
        char *search = g_strdup_printf("%s %s %s %s", view.name,
                                       view.main_class, view.args, view.vm_args);
        rh_quick_pick_add(picker, view.name, view.name, detail->str, search);
        g_free(search);
        g_string_free(detail, TRUE);
    }
    rh_quick_pick_add(picker, "@manage",
                      "Manage Java run configurations\xE2\x80\xA6",
                      "Create, edit or delete saved Java configurations",
                      "manage edit delete new java run configurations");
    JavaConfigPickCtx *ctx = g_new0(JavaConfigPickCtx, 1);
    ctx->app = self;
    ctx->debug_mode = debug_mode;
    rh_quick_pick_present(picker, on_java_config_picked, ctx, g_free, ctx);
}

static void action_java_run_configs(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Java");
        return;
    }
    if (rh_java_runs_count(self->java_runs) == 0) {
        open_java_runs_manager(self);
        return;
    }
    present_java_config_picker(self, FALSE);
}

static void action_java_debug_configs(GSimpleAction *action,
                                      GVariant *parameter, gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before running Java");
        return;
    }
    if (rh_java_runs_count(self->java_runs) == 0) {
        open_java_runs_manager(self);
        return;
    }
    present_java_config_picker(self, TRUE);
}

static void action_java_manage_configs(GSimpleAction *action,
                                       GVariant *parameter, gpointer user_data) {
    (void)action;
    (void)parameter;
    open_java_runs_manager(user_data);
}

static void action_run_last_launch(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (self->last_launch_main == NULL ||
        self->last_launch_main[0] == '\0') {
        append_output(self, "==> No previous Java launch to rerun");
        return;
    }
    launch_java_application(self, self->last_launch_main,
                            self->last_launch_args,
                            self->last_launch_vm_args,
                            self->last_launch_dir,
                            self->last_launch_env,
                            self->last_launch_debug);
}

typedef struct {
    RhApp *app;
    GtkWidget *window;
    GtkWidget *host;
    GtkWidget *port;
    GtkLabel *error;
} AttachDialog;

static void on_attach_dialog_destroy(gpointer user_data) {
    g_free(user_data);
}

static void on_attach_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    AttachDialog *dlg = user_data;
    RhApp *self = dlg->app;
    const char *host = gtk_editable_get_text(GTK_EDITABLE(dlg->host));
    const char *port_text = gtk_editable_get_text(GTK_EDITABLE(dlg->port));
    int port = atoi(port_text);
    if (host == NULL || host[0] == '\0' || port <= 0 || port > 65535) {
        gtk_label_set_text(dlg->error,
            "Enter a valid host and port (1-65535)");
        return;
    }
    if (!ensure_engine(self)) {
        return;
    }
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "host", host);
    json_object_set_int_member(params, "port", port);
    self->debug_starting = TRUE;
    self->debug_run_mode = FALSE;
    self->debug_install_bps = TRUE;
    gtk_window_destroy(GTK_WINDOW(dlg->window));
    char *msg = g_strdup_printf("==> Attaching debugger to %s:%d", host, port);
    append_output(self, msg);
    g_free(msg);
    debug_call(self, "debug.attach", params, on_debug_launch_response, self);
}

static void action_debug_attach(GSimpleAction *action, GVariant *parameter,
                                gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    AttachDialog *dlg = g_new0(AttachDialog, 1);
    dlg->app = self;
    dlg->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg->window), "Attach Debugger (JDWP)");
    gtk_window_set_transient_for(GTK_WINDOW(dlg->window), self->window);
    gtk_window_set_modal(GTK_WINDOW(dlg->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dlg->window), 360, 170);
    g_object_set_data_full(G_OBJECT(dlg->window), "rh-attach", dlg,
                           on_attach_dialog_destroy);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    GtkWidget *host_label = gtk_label_new("Host");
    gtk_label_set_xalign(GTK_LABEL(host_label), 0.0f);
    dlg->host = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(dlg->host), "127.0.0.1");
    gtk_widget_set_hexpand(dlg->host, TRUE);
    gtk_grid_attach(GTK_GRID(grid), host_label, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), dlg->host, 1, 0, 1, 1);
    GtkWidget *port_label = gtk_label_new("Port");
    gtk_label_set_xalign(GTK_LABEL(port_label), 0.0f);
    dlg->port = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(dlg->port), "5005");
    gtk_widget_set_hexpand(dlg->port, TRUE);
    gtk_grid_attach(GTK_GRID(grid), port_label, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), dlg->port, 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);
    GtkWidget *hint = gtk_label_new(
        "Start the target JVM with -agentlib:jdwp=transport=dt_socket,"
        "server=y,suspend=n,address=127.0.0.1:5005");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);
    dlg->error = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(dlg->error, 0.0f);
    gtk_widget_add_css_class(GTK_WIDGET(dlg->error), "rh-dialog-error");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(dlg->error));
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             dlg->window);
    GtkWidget *attach = gtk_button_new_with_label("Attach");
    gtk_widget_add_css_class(attach, "suggested-action");
    g_signal_connect(attach, "clicked", G_CALLBACK(on_attach_submit), dlg);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), attach);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dlg->window), box);
    g_signal_connect(dlg->port, "activate", G_CALLBACK(on_attach_submit), dlg);
    gtk_window_present(GTK_WINDOW(dlg->window));
}

static void action_debug_java(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data) {
    (void)action; (void)parameter;
    debug_launch_java(user_data, TRUE);
}

static void action_run_java(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action; (void)parameter;
    debug_launch_java(user_data, FALSE);
}

static void editor_zoom_by(RhApp *self, int delta) {
    int size = rh_settings_get_font_size(self->settings);
    int next = MAX(8, MIN(32, size + delta));
    if (next == size) {
        return;
    }
    rh_settings_set_font_size(self->settings, next);
    rh_theme_apply_css(self->settings);
    save_settings_file(self);
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        rh_editor_apply_settings(tab->editor, self->settings);
    }
    update_status(self);
}

static void action_editor_zoom_in(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action; (void)parameter;
    editor_zoom_by(user_data, 1);
}

static void action_editor_zoom_out(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    editor_zoom_by(user_data, -1);
}

static void action_editor_zoom_reset(GSimpleAction *action,
                                     GVariant *parameter, gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    editor_zoom_by(self, 12 - rh_settings_get_font_size(self->settings));
}

static void on_formatter_profile_chosen(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    char *dir = rh_config_dir();
    char *target = g_build_filename(dir, "formatter-profile.xml", NULL);
    g_free(dir);
    char *profile = NULL;
    GError *error = NULL;
    if (!rh_formatter_import_file(path, target, &profile, &error)) {
        char *msg = g_strdup_printf("==> Cannot import formatter profile: %s",
            error != NULL ? error->message : "unknown error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&error);
        g_free(target);
        return;
    }
    rh_settings_set_formatter_url(self->settings, target);
    rh_settings_set_formatter_profile(
        self->settings, profile != NULL ? profile : "ReichIDE Imported");
    save_settings_file(self);
    char *msg = g_strdup_printf(
        "==> Imported Eclipse formatter profile '%s' from %s",
        profile != NULL ? profile : "ReichIDE Imported", path);
    append_output(self, msg);
    g_free(msg);
    show_toast(self, "Formatter profile imported");
    const char *root = project_root(self);
    if (root != NULL && self->lsp != NULL && !self->smoke &&
        ensure_engine(self)) {
        rh_lsp_bridge_restart(self->lsp, root, self->settings);
    }
    g_free(profile);
    g_free(target);
}

static void action_import_formatter_profile(GSimpleAction *action,
                                            GVariant *parameter,
                                            gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhFileChooserOptions opts = {
        .title = "Import Eclipse Formatter Profile",
        .accept_label = "Import",
        .mode = RH_FILE_CHOOSER_OPEN_FILE,
        .initial_folder = project_root(self) != NULL ? project_root(self) : NULL,
        .initial_name = NULL,
    };
    rh_file_chooser_present(self->window, &opts,
                            on_formatter_profile_chosen, self);
}

static void append_escaped(GString *out, const char *text) {
    char *escaped = g_markup_escape_text(text != NULL ? text : "", -1);
    g_string_append(out, escaped);
    g_free(escaped);
}

static void append_build_path_model(RhApp *self, GString *info) {
    if (self == NULL || self->project_model == NULL ||
        !JSON_NODE_HOLDS_OBJECT(self->project_model)) {
        return;
    }
    JsonObject *project = json_node_get_object(self->project_model);
    if (!json_object_has_member(project, "eclipse") ||
        !JSON_NODE_HOLDS_OBJECT(json_object_get_member(project, "eclipse"))) {
        g_string_append(info,
            "\nRun Gradle sync to populate resolved source folders, "
            "classpath libraries, source/Javadoc attachments and access rules.\n");
        return;
    }
    JsonObject *eclipse = json_object_get_object_member(project, "eclipse");
    const char *output = json_object_get_string_member_with_default(
        eclipse, "output", "");
    GString *sources = g_string_new(NULL);
    if (json_object_has_member(eclipse, "source_dirs")) {
        JsonArray *arr = json_node_get_array(
            json_object_get_member(eclipse, "source_dirs"));
        guint n = json_array_get_length(arr);
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(arr, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *dir = json_node_get_object(node);
            const char *path = json_object_get_string_member_with_default(
                dir, "path", "");
            if (path[0] == '\0') {
                continue;
            }
            g_string_append_printf(sources, "  • ");
            append_escaped(sources, path);
            const char *dir_output = json_object_get_string_member_with_default(
                dir, "output", "");
            if (dir_output[0] != '\0') {
                g_string_append(sources, "  →  ");
                append_escaped(sources, dir_output);
            }
            if (json_object_has_member(dir, "excludes")) {
                JsonNode *excludes = json_object_get_member(dir, "excludes");
                if (excludes != NULL && JSON_NODE_HOLDS_ARRAY(excludes)) {
                    JsonArray *ex = json_node_get_array(excludes);
                    guint ex_n = json_array_get_length(ex);
                    if (ex_n > 0) {
                        g_string_append(sources, "  (excludes: ");
                        for (guint j = 0; j < ex_n; j++) {
                            const char *pattern = json_array_get_string_element(
                                ex, j);
                            if (j > 0) {
                                g_string_append(sources, ", ");
                            }
                            append_escaped(sources, pattern);
                        }
                        g_string_append(sources, ")");
                    }
                }
            }
            g_string_append_c(sources, '\n');
        }
    }
    if (sources->len == 0) {
        g_string_append(sources, "  (Gradle reported no source folders)\n");
    }
    g_string_append(info, "\n<b>Gradle Eclipse model — source folders</b>\n");
    g_string_append(info, sources->str);
    if (output[0] != '\0') {
        g_string_append(info, "  output: ");
        append_escaped(info, output);
        g_string_append_c(info, '\n');
    }
    g_string_free(sources, TRUE);

    g_string_append(info, "\n<b>Resolved classpath</b>\n");
    guint lib_count = 0;
    if (json_object_has_member(eclipse, "classpath")) {
        JsonArray *cp = json_node_get_array(
            json_object_get_member(eclipse, "classpath"));
        guint n = json_array_get_length(cp);
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(cp, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *dep = json_node_get_object(node);
            const char *kind = json_object_get_string_member_with_default(
                dep, "kind", "");
            if (g_strcmp0(kind, "container") == 0) {
                const char *path = json_object_get_string_member_with_default(
                    dep, "path", "");
                g_string_append(info, "  • <i>container</i> ");
                append_escaped(info, path);
                g_string_append_c(info, '\n');
                continue;
            }
            if (g_strcmp0(kind, "library") != 0) {
                continue;
            }
            lib_count++;
            const char *module = json_object_get_string_member_with_default(
                dep, "module", "");
            const char *file = json_object_get_string_member_with_default(
                dep, "file", "");
            const char *source = json_object_get_string_member_with_default(
                dep, "source", "");
            const char *javadoc = json_object_get_string_member_with_default(
                dep, "javadoc", "");
            gboolean resolved = json_object_get_boolean_member_with_default(
                dep, "resolved", TRUE);
            g_string_append(info, "  • <b>");
            if (module[0] != '\0') {
                append_escaped(info, module);
            } else {
                const char *base = strrchr(file, '/');
                append_escaped(info, base != NULL ? base + 1 : file);
            }
            g_string_append(info, "</b>");
            if (!resolved) {
                g_string_append(info, " <i>(unresolved)</i>");
            }
            if (file[0] != '\0') {
                g_string_append(info, "\n      jar: ");
                append_escaped(info, file);
            }
            g_string_append(info, "\n      sources: ");
            if (source[0] != '\0') {
                append_escaped(info, source);
            } else {
                g_string_append(info, "<i>not attached</i>");
            }
            g_string_append(info, "\n      javadoc: ");
            if (javadoc[0] != '\0') {
                append_escaped(info, javadoc);
            } else {
                g_string_append(info, "<i>not attached</i>");
            }
            if (json_object_has_member(dep, "access_rules")) {
                JsonNode *rules_node = json_object_get_member(dep, "access_rules");
                if (rules_node != NULL && JSON_NODE_HOLDS_ARRAY(rules_node)) {
                    JsonArray *rules = json_node_get_array(rules_node);
                    guint rn = json_array_get_length(rules);
                    for (guint ri = 0; ri < rn; ri++) {
                        JsonNode *rnode = json_array_get_element(rules, ri);
                        if (rnode == NULL || !JSON_NODE_HOLDS_OBJECT(rnode)) {
                            continue;
                        }
                        JsonObject *rule = json_node_get_object(rnode);
                        int rk = (int)json_object_get_int_member_with_default(
                            rule, "kind", 0);
                        const char *pattern =
                            json_object_get_string_member_with_default(
                                rule, "pattern", "");
                        const char *label = rk == 1 ? "accessible"
                                          : rk == 2 ? "forbidden"
                                          : rk == 4 ? "discouraged"
                                          : NULL;
                        if (label != NULL) {
                            g_string_append(info, "\n      access rule: ");
                            g_string_append(info, label);
                            g_string_append(info, " ");
                            append_escaped(info, pattern);
                        }
                    }
                }
            }
            g_string_append_c(info, '\n');
        }
    }
    if (lib_count == 0) {
        g_string_append(info, "  (no library dependencies resolved)\n");
    }
    if (json_object_has_member(eclipse, "project_dependencies")) {
        JsonNode *pdeps = json_object_get_member(eclipse,
                                                 "project_dependencies");
        if (pdeps != NULL && JSON_NODE_HOLDS_ARRAY(pdeps)) {
            JsonArray *arr = json_node_get_array(pdeps);
            guint n = json_array_get_length(arr);
            if (n > 0) {
                g_string_append(info, "\n<b>Project dependencies</b>\n");
                for (guint i = 0; i < n; i++) {
                    JsonNode *node = json_array_get_element(arr, i);
                    if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                        continue;
                    }
                    const char *path = json_object_get_string_member_with_default(
                        json_node_get_object(node), "path", "");
                    g_string_append(info, "  • ");
                    append_escaped(info, path);
                    g_string_append_c(info, '\n');
                }
            }
        }
    }
    if (json_object_has_member(eclipse, "java")) {
        JsonNode *jnode = json_object_get_member(eclipse, "java");
        if (jnode != NULL && JSON_NODE_HOLDS_OBJECT(jnode)) {
            JsonObject *java = json_node_get_object(jnode);
            const char *src = json_object_get_string_member_with_default(
                java, "source", "");
            const char *tgt = json_object_get_string_member_with_default(
                java, "target", "");
            const char *jdk = json_object_get_string_member_with_default(
                java, "jdk", "");
            if (src[0] != '\0' || tgt[0] != '\0' || jdk[0] != '\0') {
                g_string_append(info, "\n<b>Gradle Java settings</b>\n  source: ");
                append_escaped(info, src[0] != '\0' ? src : "?");
                g_string_append(info, "  target: ");
                append_escaped(info, tgt[0] != '\0' ? tgt : "?");
                if (jdk[0] != '\0') {
                    g_string_append(info, "  jdk: ");
                    append_escaped(info, jdk);
                }
                g_string_append_c(info, '\n');
            }
        }
    }
}

static void action_java_build_path(GSimpleAction *action, GVariant *parameter,
                                   gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    GString *info = g_string_new(NULL);
    const char *configured_jdk = rh_settings_get_project_jdk(self->settings);
    if (configured_jdk == NULL || configured_jdk[0] == '\0') {
        configured_jdk = rh_settings_get_java_home(self->settings);
    }
    g_string_append_printf(info,
        "<b>Project:</b> %s\n"
        "<b>JRE System Library:</b> %s\n"
        "<b>Java compliance:</b> %s\n"
        "<b>Annotation processing:</b> %s\n"
        "<b>Javadoc location:</b> %s\n"
        "<b>Null analysis:</b> %s\n\n",
        root,
        configured_jdk != NULL && configured_jdk[0] != '\0'
            ? configured_jdk : "Auto-detected project JDK",
        rh_settings_get_java_compliance(self->settings),
        rh_settings_get_annotation_processing(self->settings) ? "enabled" : "disabled",
        rh_settings_get_javadoc_location(self->settings)[0] != '\0'
            ? rh_settings_get_javadoc_location(self->settings)
            : "Not configured",
        rh_settings_get_null_analysis(self->settings) ? "automatic" : "disabled");
    g_string_append(info, "<b>Source folders</b>\n");
    static const char *const sources[] = {
        "src/main/java", "src/test/java", "src/main/kotlin", "src",
    };
    gboolean any_source = FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(sources); i++) {
        char *dir = g_build_filename(root, sources[i], NULL);
        if (g_file_test(dir, G_FILE_TEST_IS_DIR)) {
            g_string_append_printf(info, "  • %s\n", dir);
            any_source = TRUE;
        }
        g_free(dir);
    }
    if (!any_source) {
        g_string_append_printf(info, "  • %s\n", root);
    }
    g_string_append(info, "\n<b>Output folders</b>\n");
    static const char *const outputs[] = {
        "build/classes/java/main", "build/resources/main",
        "build/classes/java/test", "build/resources/test",
        "out/production/classes", "target/classes", "bin",
    };
    gboolean any_out = FALSE;
    for (size_t i = 0; i < G_N_ELEMENTS(outputs); i++) {
        char *dir = g_build_filename(root, outputs[i], NULL);
        if (g_file_test(dir, G_FILE_TEST_IS_DIR)) {
            g_string_append_printf(info, "  • %s\n", dir);
            any_out = TRUE;
        }
        g_free(dir);
    }
    if (!any_out) {
        g_string_append(info, "  (none built yet)\n");
    }
    g_string_append(info, "\n<b>Libraries (JARs / class folders)</b>\n");
    JsonArray *jars = json_array_new();
    guint jar_count = 0;
    char *libs = g_build_filename(root, "build", "libs", NULL);
    collect_debug_jars(jars, libs, &jar_count);
    g_free(libs);
    libs = g_build_filename(root, "libs", NULL);
    collect_debug_jars(jars, libs, &jar_count);
    g_free(libs);
    libs = g_build_filename(root, "lib", NULL);
    collect_debug_jars(jars, libs, &jar_count);
    g_free(libs);
    if (jar_count == 0) {
        g_string_append(info, "  (no JARs found under build/libs, libs, lib)\n");
    }
    for (guint i = 0; i < json_array_get_length(jars); i++) {
        const char *jar = json_array_get_string_element(jars, i);
        if (jar != NULL) {
            g_string_append_printf(info, "  • %s\n", jar);
        }
    }
    json_array_unref(jars);
    g_string_append(info,
        "\nPreferred build configuration is managed by Gradle; source "
        "attachments and resolved dependencies follow the project's build "
        "tool configuration.");
    append_build_path_model(self, info);
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), "Java Build Path & Dependencies");
    gtk_window_set_transient_for(GTK_WINDOW(window), self->window);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 720, 520);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), info->str);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    g_string_free(info, TRUE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(holder, 8);
    gtk_widget_set_margin_start(holder, 8);
    gtk_widget_set_margin_end(holder, 8);
    gtk_box_append(GTK_BOX(holder), label);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), holder);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *settings = gtk_button_new_with_label("Open Settings…");
    g_signal_connect_swapped(settings, "clicked", G_CALLBACK(show_settings),
                             self);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                             window);
    gtk_box_append(GTK_BOX(buttons), settings);
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
}

static void on_keybindings_saved(const RhKeymap *saved, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || saved == NULL) {
        return;
    }
    RhKeymap *copy = rh_keymap_clone(saved);
    rh_keymap_free(self->keymap);
    self->keymap = copy;
    apply_app_accels(self, FALSE);
    show_toast(self, "Keyboard shortcuts saved");
    append_output(self, "==> Keyboard shortcuts updated");
}

static void action_keybindings(GSimpleAction *action, GVariant *parameter,
                               gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    rh_keybindings_dialog_present(self->window, self->keymap,
                                  on_keybindings_saved, self);
}

static void action_preview_markdown(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action; (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    char *markup = rh_markdown_to_pango(text != NULL ? text : "");
    g_free(text);
    GtkWidget *window = gtk_window_new();
    const char *title = rh_editor_get_title(editor);
    char *full_title = g_strdup_printf("Markdown Preview — %s",
                                       title != NULL ? title : "Document");
    gtk_window_set_title(GTK_WINDOW(window), full_title);
    g_free(full_title);
    gtk_window_set_transient_for(GTK_WINDOW(window), self->window);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 760, 600);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 100);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    g_free(markup);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), label);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                             window);
    gtk_box_append(GTK_BOX(box), close);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
}

static void action_convert_eol(RhApp *self, const char *eol) {
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    char *text = rh_editor_get_text(editor, NULL);
    char *next = rh_cleanup_convert_eol(text, eol);
    replace_editor_text_keep_cursor(editor, next);
    g_free(text);
    g_free(next);
    update_status(self);
    show_toast(self, g_strcmp0(eol, "\r\n") == 0
                         ? "Line endings converted to CRLF"
                         : "Line endings converted to LF");
}

static void action_eol_lf(GSimpleAction *action, GVariant *parameter,
                          gpointer user_data) {
    (void)action; (void)parameter;
    action_convert_eol(user_data, "\n");
}

static void action_eol_crlf(GSimpleAction *action, GVariant *parameter,
                            gpointer user_data) {
    (void)action; (void)parameter;
    action_convert_eol(user_data, "\r\n");
}

/* ---- Sidebar pages and project search/problems glue ------------------- */

enum {
    SIDEBAR_PAGE_FILES = 0,
    SIDEBAR_PAGE_SEARCH = 1,
    SIDEBAR_PAGE_PROBLEMS = 2,
    SIDEBAR_PAGE_OUTLINE = 3,
    SIDEBAR_PAGE_TASKS = 4,
    SIDEBAR_PAGE_TESTS = 5,
};

static void set_sidebar_visible(RhApp *self, gboolean visible) {
    if (self == NULL) {
        return;
    }
    if (self->sidebar != NULL) {
        gtk_widget_set_visible(self->sidebar, visible);
    }
    if (self->gtk_app != NULL) {
        GAction *action = g_action_map_lookup_action(
            G_ACTION_MAP(self->gtk_app), "toggle-sidebar");
        if (action != NULL && G_IS_SIMPLE_ACTION(action)) {
            g_simple_action_set_state(G_SIMPLE_ACTION(action),
                                      g_variant_new_boolean(visible));
        }
    }
}

static void show_sidebar_page(RhApp *self, int page) {
    if (self == NULL) {
        return;
    }
    set_sidebar_visible(self, TRUE);
    if (self->sidebar_notebook != NULL) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(self->sidebar_notebook),
                                      page);
    }
}

static void refresh_tasks_panel(RhApp *self) {
    if (self == NULL || self->tasks_panel == NULL) {
        return;
    }
    const char *root = project_root(self);
    rh_tasks_panel_set_root(self->tasks_panel, root);
    if (root == NULL) {
        rh_tasks_panel_set_markers(self->tasks_panel, NULL);
        return;
    }
    GError *error = NULL;
    GPtrArray *markers = rh_tasks_scan_root(
        root, rh_settings_get_show_hidden_files(self->settings), 2000, &error);
    if (markers == NULL) {
        g_clear_error(&error);
        rh_tasks_panel_set_markers(self->tasks_panel, NULL);
        return;
    }
    rh_tasks_panel_set_markers(self->tasks_panel, markers);
}

static void collect_tests_in_dir(RhApp *self, GPtrArray *entries,
                                 const char *dir, guint *scanned) {
    (void)self;
    if (dir == NULL || entries == NULL || scanned == NULL || *scanned > 3000) {
        return;
    }
    GDir *handle = g_dir_open(dir, 0, NULL);
    if (handle == NULL) {
        return;
    }
    const char *name = NULL;
    while (*scanned <= 3000 && (name = g_dir_read_name(handle)) != NULL) {
        if (name[0] == '.') {
            continue;
        }
        char *child = g_build_filename(dir, name, NULL);
        GStatBuf st;
        if (g_lstat(child, &st) != 0) {
            g_free(child);
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            g_free(child);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!rh_workspace_is_ignored_dir(name)) {
                collect_tests_in_dir(self, entries, child, scanned);
            }
            g_free(child);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !g_str_has_suffix(name, ".java")) {
            g_free(child);
            continue;
        }
        (*scanned)++;
        char *content = NULL;
        gsize len = 0;
        if (!g_file_get_contents(child, &content, &len, NULL)) {
            g_free(child);
            continue;
        }
        char *pkg = rh_java_package_name(content);
        char *stem = g_strndup(name, strlen(name) - 5);
        char *fqcn = pkg[0] != '\0' ? g_strdup_printf("%s.%s", pkg, stem)
                                     : g_strdup(stem);
        GPtrArray *tests = rh_java_find_tests(content, fqcn);
        for (guint i = 0; i < tests->len; i++) {
            RhJavaTest *t = g_ptr_array_index(tests, i);
            RhTestEntry *entry = g_new0(RhTestEntry, 1);
            entry->path = g_strdup(child);
            entry->class_name = g_strdup(t->class_name);
            entry->method_name = g_strdup(t->method_name);
            entry->framework = g_strdup(t->framework);
            entry->line = t->line;
            g_ptr_array_add(entries, entry);
        }
        rh_java_tests_free(tests);
        g_free(fqcn);
        g_free(stem);
        g_free(pkg);
        g_free(content);
        g_free(child);
    }
    g_dir_close(handle);
}

static void refresh_tests_panel(RhApp *self) {
    if (self == NULL || self->tests_panel == NULL) {
        return;
    }
    const char *root = project_root(self);
    rh_tests_panel_set_root(self->tests_panel, root);
    GPtrArray *entries = g_ptr_array_new_with_free_func(rh_test_entry_free);
    if (root != NULL && self->workspace != NULL) {
        guint scanned = 0;
        collect_tests_in_dir(self, entries, root, &scanned);
    }
    rh_tests_panel_set_tests(self->tests_panel, entries);
}

static void on_panel_location_open(const char *path, int line, int character,
                                   gpointer user_data) {
    RhApp *self = user_data;
    if (path != NULL && path[0] != '\0') {
        navigate_to_path(self, path, line, character, TRUE);
    }
}

static void on_tasks_refresh(gpointer user_data) {
    refresh_tasks_panel(user_data);
}

static void on_tests_refresh(gpointer user_data) {
    refresh_tests_panel(user_data);
}

static void on_junit_rerun(GPtrArray *filters, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || filters == NULL || filters->len == 0) {
        return;
    }
    GString *task = g_string_new("test");
    for (guint i = 0; i < filters->len && i < 30; i++) {
        const char *filter = g_ptr_array_index(filters, i);
        if (filter != NULL && filter[0] != '\0') {
            g_string_append_printf(task, " --tests %s", filter);
        }
    }
    self->test_run_active = TRUE;
    g_free(self->test_status_text);
    self->test_status_text = g_strdup("Tests: running");
    update_status(self);
    append_output(self, "==> Re-running failed tests");
    start_gradle_task(self, task->str, "");
    g_string_free(task, TRUE);
}

static void present_junit_failures(RhApp *self) {
    const char *root = project_root(self);
    if (root == NULL) {
        return;
    }
    char *dir_path = g_build_filename(root, "build", "test-results", "test",
                                      NULL);
    GPtrArray *failures = g_ptr_array_new_with_free_func(rh_junit_failure_free);
    GDir *dir = g_dir_open(dir_path, 0, NULL);
    if (dir != NULL) {
        const char *name = NULL;
        while ((name = g_dir_read_name(dir)) != NULL) {
            if (!g_str_has_suffix(name, ".xml")) {
                continue;
            }
            char *path = g_build_filename(dir_path, name, NULL);
            GError *error = NULL;
            GPtrArray *parsed = rh_junit_failures_parse_path(path, &error);
            if (parsed != NULL) {
                for (guint i = 0; i < parsed->len; i++) {
                    RhJunitFailure *f = g_ptr_array_index(parsed, i);
                    g_ptr_array_add(failures, f);
                    g_ptr_array_index(parsed, i) = NULL;
                }
                g_ptr_array_unref(parsed);
            }
            g_clear_error(&error);
            g_free(path);
        }
        g_dir_close(dir);
    }
    g_free(dir_path);
    if (failures->len == 0) {
        g_ptr_array_unref(failures);
        return;
    }
    char *msg = g_strdup_printf("==> %u JUnit failure%s reported", failures->len,
                                failures->len == 1 ? "" : "s");
    append_output(self, msg);
    g_free(msg);
    rh_junit_results_dialog_present(self->window, "Test Failures", failures,
                                    on_junit_rerun, self);
}

typedef struct {
    RhApp *self;
    int attempts;
} TestAttachRetry;
static gboolean resume_after_test_attach(gpointer user_data);

static void test_attach_try(TestAttachRetry *retry);

static gboolean test_attach_retry_cb(gpointer user_data) {
    TestAttachRetry *retry = user_data;
    retry->attempts++;
    test_attach_try(retry);
    return G_SOURCE_REMOVE;
}

static void on_test_attach_response(RhEngine *engine, gboolean ok,
                                    JsonNode *result,
                                    const char *error_message,
                                    gpointer user_data) {
    (void)engine; (void)result; (void)error_message;
    TestAttachRetry *retry = user_data;
    RhApp *self = retry->self;
    if (ok) {
        self->debug_active = TRUE;
        self->debug_install_bps = TRUE;
        debug_install_breakpoints(self);
        g_timeout_add(300, resume_after_test_attach, self);
        g_free(retry);
        return;
    }
    if (retry->attempts < 30) {
        g_timeout_add(500, test_attach_retry_cb, retry);
    } else {
        append_output(self, "==> Could not attach debugger to test JVM on port 5005");
        g_free(retry);
    }
}

static gboolean resume_after_test_attach(gpointer user_data) {
    RhApp *self = user_data;
    if (self != NULL && self->debug_active) {
        JsonObject *params = json_object_new();
        debug_call(self, "debug.resume", params, NULL, NULL);
        if (self->debug_panel != NULL) {
            rh_debug_panel_set_status(self->debug_panel, "Running tests");
        }
    }
    return G_SOURCE_REMOVE;
}

static void test_attach_try(TestAttachRetry *retry) {
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "host", "127.0.0.1");
    json_object_set_int_member(params, "port", 5005);
    json_object_set_boolean_member(params, "resume", FALSE);
    debug_call(retry->self, "debug.attach", params, on_test_attach_response,
               retry);
}

static gboolean schedule_test_attach(gpointer user_data) {
    RhApp *self = user_data;
    TestAttachRetry *retry = g_new0(TestAttachRetry, 1);
    retry->self = self;
    test_attach_try(retry);
    return G_SOURCE_REMOVE;
}

static void on_test_run(const char *path, const char *class_name,
                        const char *method, gboolean debug,
                        gpointer user_data) {
    RhApp *self = user_data;
    (void)path;
    if (self == NULL || class_name == NULL) {
        return;
    }
    const char *root = project_root(self);
    if (root == NULL || !rh_project_is_gradle(root)) {
        append_output(self, "==> JUnit tests require a Gradle project in "
                            "this version");
        return;
    }
    if (debug) {
        append_output(self, "==> Starting JUnit test with --debug-jvm "
                            "(JDWP port 5005)");
        self->debug_install_bps = TRUE;
        self->debug_run_mode = FALSE;
    }
    char *filter = method != NULL && method[0] != '\0'
        ? g_strdup_printf("%s.%s", class_name, method)
        : g_strdup(class_name);
    char *task = g_strdup_printf("test --tests %s", filter);
    if (!debug) {
        char *msg = g_strdup_printf("==> Running JUnit test: %s", filter);
        append_output(self, msg);
        g_free(msg);
    }
    self->test_run_active = TRUE;
    g_free(self->test_status_text);
    self->test_status_text = g_strdup(debug ? "Tests: debugging" : "Tests: running");
    update_status(self);
    start_gradle_task(self, task, debug ? "--debug-jvm" : "");
    if (debug) {
        g_timeout_add(700, schedule_test_attach, self);
    }
    g_free(task);
    g_free(filter);
}

static void start_test_filter_task(RhApp *self, const char *filter,
                                   gboolean debug) {
    const char *root = project_root(self);
    if (root == NULL || !rh_project_is_gradle(root)) {
        append_output(self, "==> JUnit tests require a Gradle project in "
                            "this version");
        return;
    }
    if (debug) {
        append_output(self, "==> Starting JUnit test with --debug-jvm "
                            "(JDWP port 5005)");
        self->debug_install_bps = TRUE;
        self->debug_run_mode = FALSE;
    }
    char *task = filter != NULL && filter[0] != '\0'
        ? g_strdup_printf("test --tests %s", filter) : g_strdup("test");
    if (!debug) {
        char *msg = filter != NULL && filter[0] != '\0'
            ? g_strdup_printf("==> Running JUnit test: %s", filter)
            : g_strdup("==> Running all project tests");
        append_output(self, msg);
        g_free(msg);
    }
    self->test_run_active = TRUE;
    g_free(self->test_status_text);
    self->test_status_text =
        g_strdup(debug ? "Tests: debugging" : "Tests: running");
    update_status(self);
    start_gradle_task(self, task, debug ? "--debug-jvm" : "");
    if (debug) {
        g_timeout_add(700, schedule_test_attach, self);
    }
    g_free(task);
}

static void run_test_at_cursor_action(RhApp *self, gboolean debug) {
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        append_output(self, "==> Open a Java editor to run a test");
        return;
    }
    const char *path = rh_editor_get_path(editor);
    if (path == NULL || path[0] == '\0') {
        append_output(self, "==> Save the file before running JUnit tests");
        return;
    }
    char *content = rh_editor_get_text(editor, NULL);
    if (content == NULL) {
        return;
    }
    char *pkg = rh_java_package_name(content);
    const char *base = rh_path_basename((char *)path);
    char *stem = g_strdup(base != NULL ? base : "Test");
    char *dot = strrchr(stem, '.');
    if (dot != NULL) {
        *dot = '\0';
    }
    char *fqcn = pkg[0] != '\0' ? g_strdup_printf("%s.%s", pkg, stem)
                                : g_strdup(stem);
    int cursor = rh_editor_get_cursor_offset(editor);
    char *method = rh_java_test_method_at(content, fqcn, cursor);
    if (method == NULL) {
        append_output(self, "==> No JUnit test method at cursor "
                            "(place the cursor inside a @Test method)");
    } else {
        on_test_run(path, fqcn, method, debug, self);
    }
    g_free(method);
    g_free(fqcn);
    g_free(stem);
    g_free(pkg);
    g_free(content);
}

static void action_run_test_at_cursor(GSimpleAction *action,
                                      GVariant *parameter, gpointer user_data) {
    (void)action;
    (void)parameter;
    run_test_at_cursor_action(user_data, FALSE);
}

static void action_debug_test_at_cursor(GSimpleAction *action,
                                        GVariant *parameter,
                                        gpointer user_data) {
    (void)action;
    (void)parameter;
    run_test_at_cursor_action(user_data, TRUE);
}

static void on_tree_run_tests(const char *path, gboolean is_dir,
                              gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    char *root_canonical = g_canonicalize_filename(root, NULL);
    if (is_dir) {
        if (g_strcmp0(canonical, root_canonical) == 0) {
            start_test_filter_task(self, NULL, FALSE);
        } else {
            static const char *const markers[] = {
                "/src/test/java/", "/src/main/java/",
            };
            const char *pkg_start = NULL;
            for (size_t i = 0; i < G_N_ELEMENTS(markers); i++) {
                const char *m = strstr(canonical, markers[i]);
                if (m != NULL) {
                    pkg_start = m + strlen(markers[i]);
                    break;
                }
            }
            if (pkg_start == NULL) {
                append_output(self,
                    "==> Run Tests works on the project root, Java test files, "
                    "or package folders under src/main/java or src/test/java");
            } else if (*pkg_start == '\0') {
                start_test_filter_task(self, NULL, FALSE);
            } else {
                char *pkg = g_strdup(pkg_start);
                for (char *p = pkg; *p != '\0'; p++) {
                    if (*p == '/') {
                        *p = '.';
                    }
                }
                char *filter = g_strdup_printf("%s.*", pkg);
                start_test_filter_task(self, filter, FALSE);
                g_free(filter);
                g_free(pkg);
            }
        }
    } else if (g_str_has_suffix(canonical, ".java")) {
        char *content = NULL;
        gsize len = 0;
        if (!g_file_get_contents(canonical, &content, &len, NULL)) {
            append_output(self, "==> Cannot read Java file for tests");
        } else {
            char *pkg = rh_java_package_name(content);
            const char *base = rh_path_basename(canonical);
            char *stem = g_strdup(base != NULL ? base : "Test");
            char *dot = strrchr(stem, '.');
            if (dot != NULL) {
                *dot = '\0';
            }
            char *fqcn = pkg[0] != '\0' ? g_strdup_printf("%s.%s", pkg, stem)
                                        : g_strdup(stem);
            GPtrArray *tests = rh_java_find_tests(content, fqcn);
            if (tests->len == 0) {
                append_output(self, "==> No JUnit tests found in this file");
            } else {
                start_test_filter_task(self, fqcn, FALSE);
            }
            rh_java_tests_free(tests);
            g_free(fqcn);
            g_free(stem);
            g_free(pkg);
            g_free(content);
        }
    } else {
        append_output(self, "==> Run Tests supports Java files, test "
                            "packages, or the project root");
    }
    g_free(canonical);
    g_free(root_canonical);
}

static void convert_folder_to_gradle(RhApp *self, const char *folder) {
    if (self == NULL || folder == NULL || folder[0] == '\0') {
        return;
    }
    char *canonical = g_canonicalize_filename(folder, NULL);
    GError *error = NULL;
    if (!rh_project_convert_to_gradle(canonical, &error)) {
        char *msg = g_strdup_printf("==> Cannot convert to Gradle: %s",
            error != NULL ? error->message : "unknown error");
        append_output(self, msg);
        g_free(msg);
        g_clear_error(&error);
        g_free(canonical);
        return;
    }
    char *msg = g_strdup_printf("==> Converted to Gradle project: %s",
                                canonical);
    append_output(self, msg);
    g_free(msg);
    show_toast(self, "Project converted to Gradle");
    reload_project_tree(self);
    if (self->projects != NULL && self->workspace != NULL) {
        GError *ignored = NULL;
        rh_projects_add(self->projects, self->workspace, canonical, &ignored);
        g_clear_error(&ignored);
    }
    rh_lsp_bridge_notify_file_changed(self->lsp, canonical, 2);
    if (project_root(self) != NULL &&
        g_strcmp0(canonical, project_root(self)) == 0) {
        start_gradle_sync(self);
    }
    g_free(canonical);
}

static void on_tree_convert_gradle(const char *path, gboolean is_dir,
                                   gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    char *folder = is_dir ? g_strdup(path) : rh_path_dirname(path);
    convert_folder_to_gradle(self, folder);
    g_free(folder);
}

static void action_project_convert_gradle(GSimpleAction *action,
                                          GVariant *parameter,
                                          gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder first");
        return;
    }
    convert_folder_to_gradle(self, root);
}

static void refresh_editor_panels(RhApp *self) {
    if (self == NULL) {
        return;
    }
    RhEditorTab *tab = active_tab(self);
    if (self->outline_panel != NULL) {
        rh_outline_panel_set_editor(self->outline_panel,
                                    tab != NULL ? tab->editor : NULL);
    }
}

static void on_search_open_match(const char *path, int line, int column,
                                 gpointer user_data) {
    RhApp *self = user_data;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    const char *entry_sep = strstr(path, "!/");
    if (entry_sep != NULL) {
        char *archive = g_strndup(path, (gsize)(entry_sep - path));
        const char *entry = entry_sep + 2;
        rh_jar_viewer_present_entry_at(self->window, archive, entry,
                                       line > 0 ? line - 1 : -1);
        g_free(archive);
        return;
    }
    open_file(self, path);
    RhEditorTab *tab = active_tab(self);
    if (tab == NULL) {
        return;
    }
    int line_offset = rh_editor_offset_from_lsp(tab->editor, line - 1, 0);
    if (line_offset >= 0) {
        rh_editor_set_cursor_offset(tab->editor,
                                    line_offset + MAX(0, column - 1));
    }
    rh_editor_focus(tab->editor);
}

static gboolean on_search_prepare_replace(gpointer user_data) {
    RhApp *self = user_data;
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        if (rh_editor_is_dirty(tab->editor)) {
            append_output(self,
                "==> Save or close unsaved files before replacing in project");
            return FALSE;
        }
    }
    return TRUE;
}

static void on_search_replace_finished(GPtrArray *changed_paths,
                                       guint files_changed,
                                       guint replacements,
                                       gpointer user_data) {
    RhApp *self = user_data;
    char *summary = g_strdup_printf(
        "==> Replaced %u match%s in %u file%s", replacements,
        replacements == 1 ? "" : "es", files_changed,
        files_changed == 1 ? "" : "s");
    append_output(self, summary);
    g_free(summary);
    if (changed_paths == NULL) {
        return;
    }
    for (guint i = 0; i < changed_paths->len; i++) {
        const char *path = g_ptr_array_index(changed_paths, i);
        RhEditorTab *tab = find_tab_by_path(self, path);
        if (tab == NULL || rh_editor_is_dirty(tab->editor)) {
            continue;
        }
        GError *error = NULL;
        if (rh_editor_load_file(tab->editor, path, &error)) {
            refresh_tab_label(self, tab);
            if (self->lsp != NULL) {
                rh_lsp_bridge_document_changed(self->lsp, tab->editor);
                rh_lsp_bridge_document_saved(self->lsp, tab->editor);
            }
        }
        g_clear_error(&error);
    }
}

static void update_diagnostic_cache(RhApp *self, const char *uri,
                                    JsonNode *diagnostics) {
    if (self == NULL || self->diagnostics_by_path == NULL) {
        return;
    }
    if (uri == NULL) {
        g_hash_table_remove_all(self->diagnostics_by_path);
        return;
    }
    GError *error = NULL;
    char *path = g_filename_from_uri(uri, NULL, &error);
    g_clear_error(&error);
    if (path == NULL || path[0] == '\0') {
        g_free(path);
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    g_free(path);
    gboolean empty = diagnostics == NULL ||
        (JSON_NODE_HOLDS_ARRAY(diagnostics) &&
         json_array_get_length(json_node_get_array(diagnostics)) == 0);
    if (empty) {
        g_hash_table_remove(self->diagnostics_by_path, canonical);
    } else {
        g_hash_table_replace(self->diagnostics_by_path, g_strdup(canonical),
                             json_node_copy(diagnostics));
    }
    g_free(canonical);
}

static void on_lsp_diagnostics(const char *uri, JsonNode *diagnostics,
                               gpointer user_data) {
    RhApp *self = user_data;
    update_diagnostic_cache(self, uri, diagnostics);
    if (self->problems_panel == NULL) {
        return;
    }
    if (uri == NULL || diagnostics == NULL) {
        rh_problems_panel_clear(self->problems_panel);
    } else {
        rh_problems_panel_set_diagnostics(self->problems_panel, uri,
                                          diagnostics);
    }
}

static void on_problem_open(const char *path, int line, int character,
                            gpointer user_data) {
    RhApp *self = user_data;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    open_file(self, path);
    RhEditorTab *tab = active_tab(self);
    if (tab == NULL) {
        return;
    }
    int offset = rh_editor_offset_from_lsp(tab->editor, line, character);
    if (offset >= 0) {
        rh_editor_set_cursor_offset(tab->editor, offset);
    }
    rh_editor_focus(tab->editor);
}

static void action_find_in_files(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before searching files");
    }
    show_sidebar_page(self, SIDEBAR_PAGE_SEARCH);
    if (self->search_panel != NULL) {
        rh_search_panel_focus(self->search_panel);
    }
}

static void action_show_problems(GSimpleAction *action, GVariant *parameter,
                                 gpointer user_data) {
    (void)action;
    (void)parameter;
    show_sidebar_page(user_data, SIDEBAR_PAGE_PROBLEMS);
}

/* ---- Quick open and command palette ---------------------------------- */

static void on_quick_open_activate(const char *path, gpointer user_data) {
    RhApp *self = user_data;
    if (path != NULL && path[0] != '\0') {
        open_file(self, path);
    }
}

static void action_quick_open(GSimpleAction *action, GVariant *parameter,
                              gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    rh_quick_open_present(self->window, project_root(self),
                          on_quick_open_activate, self);
}

typedef struct {
    const char *action;
    const char *label;
    const char *category;
} CommandDef;

static const CommandDef COMMAND_DEFS[] = {
    {"new-project", "New Project…", "File"},
    {"import-project", "Import Project…", "File"},
    {"project-convert-gradle", "Convert Project to Gradle", "File"},
    {"open-project", "Open Project…", "File"},
    {"open-workspace", "Open Workspace…", "File"},
    {"switch-workspace", "Switch Workspace…", "File"},
    {"open-folder", "Open Workspace…", "File"},
    {"open-file", "Open File…", "File"},
    {"new-file", "New File", "File"},
    {"save", "Save", "File"},
    {"save-as", "Save As…", "File"},
    {"close-tab", "Close Tab", "File"},
    {"undo", "Undo", "Edit"},
    {"redo", "Redo", "Edit"},
    {"find", "Find…", "Edit"},
    {"replace", "Find and Replace…", "Edit"},
    {"goto-line", "Go to Line…", "Edit"},
    {"find-in-files", "Find in Files…", "Edit"},
    {"editor-comment", "Toggle Comment", "Edit"},
    {"editor-duplicate", "Duplicate Line/Selection", "Edit"},
    {"editor-move-up", "Move Lines Up", "Edit"},
    {"editor-move-down", "Move Lines Down", "Edit"},
    {"editor-cursor-above", "Add Cursor Above (Column)", "Edit"},
    {"editor-cursor-below", "Add Cursor Below (Column)", "Edit"},
    {"editor-cursor-clear", "Clear Extra Cursors", "Edit"},
    {"show-problems", "Show Problems", "View"},
    {"terminal", "Toggle Terminal", "View"},
    {"settings", "Open Settings…", "View"},
    {"gradle-sync", "Sync Project", "Gradle"},
    {"gradle-run", "Run Task…", "Gradle"},
    {"gradle-custom", "Run Task with Arguments…", "Gradle"},
    {"gradle-configs", "Run Configuration…", "Gradle"},
    {"gradle-manage-configs", "Manage Run Configurations…", "Gradle"},
    {"gradle-rerun", "Run Last Task", "Gradle"},
    {"gradle-cancel", "Cancel Build", "Gradle"},
    {"java-hover", "Show Hover", "Java"},
    {"java-definition", "Go to Definition", "Java"},
    {"java-references", "Find References", "Java"},
    {"java-format", "Format Document", "Java"},
    {"java-complete", "Code Completion", "Java"},
    {"java-rename", "Rename Symbol", "Java"},
    {"java-signature", "Signature Help", "Java"},
    {"java-code-actions", "Code Actions…", "Java"},
    {"java-organize-imports", "Organize Imports", "Java"},
    {"java-document-symbols", "Document Symbols…", "Java"},
    {"java-workspace-symbols", "Workspace Symbols…", "Java"},
    {"java-restart", "Restart Language Server", "Java"},
    {"java-declaration", "Go to Declaration", "Java"},
    {"java-implementation", "Go to Implementation", "Java"},
    {"java-type-definition", "Go to Type Definition", "Java"},
    {"java-smart-select", "Expand Selection (Smart Select)", "Java"},
    {"java-highlight", "Highlight Occurrences", "Java"},
    {"java-matching-bracket", "Go to Matching Bracket", "Java"},
    {"java-peek-definition", "Peek Definition", "Java"},
    {"java-peek-references", "Peek References", "Java"},
    {"java-call-hierarchy-in", "Call Hierarchy: Incoming Calls", "Java"},
    {"java-call-hierarchy-out", "Call Hierarchy: Outgoing Calls", "Java"},
    {"java-type-hierarchy-super", "Type Hierarchy: Supertypes", "Java"},
    {"java-type-hierarchy-sub", "Type Hierarchy: Subtypes", "Java"},
    {"java-format-range", "Format Selection / Line", "Java"},
    {"java-source-actions", "Source Actions…", "Java"},
    {"java-refactor-actions", "Refactor…", "Java"},
    {"java-quick-assist", "Quick Assist / Quick Fix…", "Java"},
    {"java-surround", "Surround With…", "Java"},
    {"java-fold-toggle", "Toggle Fold at Cursor", "Java"},
    {"java-fold-all", "Fold All", "Java"},
    {"java-unfold-all", "Unfold All", "Java"},
    {"editor-trim-whitespace", "Trim Trailing Whitespace", "Edit"},
    {"editor-cleanup", "Clean Up Document", "Edit"},
    {"compare-history", "Compare with Local History…", "File"},
    {"open-type", "Open Type…", "Navigation"},
    {"open-resource", "Open Resource…", "Navigation"},
    {"nav-back", "Navigate Back", "Navigation"},
    {"nav-forward", "Navigate Forward", "Navigation"},
    {"last-edit", "Last Edit Location", "Navigation"},
    {"debug-toggle-breakpoint", "Toggle Breakpoint", "Run"},
    {"run-java", "Run Java File", "Run"},
    {"debug-java", "Debug Java File", "Run"},
    {"java-run-configs", "Run Java Configuration…", "Run"},
    {"java-debug-configs", "Debug Java Configuration…", "Run"},
    {"java-manage-configs", "Manage Java Run Configurations…", "Run"},
    {"run-last-launch", "Run Last Java Launch", "Run"},
    {"run-test-at-cursor", "Run JUnit Test at Cursor", "Run"},
    {"debug-test-at-cursor", "Debug JUnit Test at Cursor", "Run"},
    {"debug-attach", "Attach Debugger to JVM…", "Run"},
    {"new-java-type", "New Java Type…", "File"},
    {"new-java-package", "New Java Package…", "File"},
    {"new-junit-test", "New JUnit Test Case…", "File"},
    {"new-source-folder", "New Source Folder…", "File"},
    {"java-build-path", "Java Build Path & Dependencies…", "Java"},
    {"import-formatter-profile", "Import Eclipse Formatter Profile…", "Java"},
    {"editor-zoom-in", "Zoom In", "View"},
    {"editor-zoom-out", "Zoom Out", "View"},
    {"editor-zoom-reset", "Reset Zoom", "View"},
    {"keybindings", "Keyboard Shortcuts…", "Edit"},
    {"undo-refactoring", "Undo Last Refactoring", "Java"},
    {"preview-markdown", "Markdown Preview", "View"},
    {"editor-eol-lf", "Line Endings: LF", "Edit"},
    {"editor-eol-crlf", "Line Endings: CRLF", "Edit"},
    {"about", "About ReichIDE", "Help"},
};

static void on_command_palette_activate(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (id == NULL) {
        return;
    }
    for (size_t i = 0; i < G_N_ELEMENTS(COMMAND_DEFS); i++) {
        if (g_strcmp0(COMMAND_DEFS[i].action, id) == 0) {
            g_action_group_activate_action(G_ACTION_GROUP(self->gtk_app),
                                           id, NULL);
            return;
        }
    }
    char *msg = g_strdup_printf("==> Unknown command: %s", id);
    append_output(self, msg);
    g_free(msg);
}

static void action_command_palette(GSimpleAction *action,
                                   GVariant *parameter,
                                   gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "Command Palette";
    opts.placeholder = "Type a command";
    opts.empty_text = "No matching commands";
    opts.width = 560;
    opts.height = 420;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    for (size_t i = 0; i < G_N_ELEMENTS(COMMAND_DEFS); i++) {
        char *search = g_strdup_printf("%s %s", COMMAND_DEFS[i].label,
                                       COMMAND_DEFS[i].category);
        rh_quick_pick_add(picker, COMMAND_DEFS[i].action,
                          COMMAND_DEFS[i].label, COMMAND_DEFS[i].category,
                          search);
        g_free(search);
    }
    rh_quick_pick_present(picker, on_command_palette_activate, self, NULL,
                          NULL);
}

/* ---- Editor line actions --------------------------------------------- */

static void action_editor_comment(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_toggle_comment(editor);
    }
}

static void action_editor_duplicate(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_duplicate(editor);
    }
}

static void action_editor_cursor_above(GSimpleAction *action,
                                       GVariant *parameter,
                                       gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_add_cursor_above(editor);
    }
}

static void action_editor_cursor_below(GSimpleAction *action,
                                       GVariant *parameter,
                                       gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_add_cursor_below(editor);
    }
}

static void action_editor_cursor_clear(GSimpleAction *action,
                                       GVariant *parameter,
                                       gpointer user_data) {
    (void)action; (void)parameter;
    RhEditor *editor = active_editor(user_data);
    if (editor != NULL) {
        rh_editor_clear_extra_cursors(editor);
    }
}

static void action_editor_move_up(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_move_lines(editor, -1);
    }
}

static void action_editor_move_down(GSimpleAction *action, GVariant *parameter,
                                    gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_editor_move_lines(editor, 1);
    }
}

/* ---- Editor find/replace and go-to-line ------------------------------- */

typedef struct {
    RhApp *app;
    RhEditor *editor;
    GtkWidget *window;
    GtkWidget *entry;
    GtkWidget *error_label;
} GotoLineDialog;

static void on_goto_line_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    g_free(user_data);
}

static void goto_line_dialog_close(GotoLineDialog *ctx) {
    gtk_window_destroy(GTK_WINDOW(ctx->window));
}

static void on_goto_line_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    GotoLineDialog *ctx = user_data;
    char *text = g_strstrip(g_strdup(gtk_editable_get_text(
        GTK_EDITABLE(ctx->entry))));
    char *end = NULL;
    long line = 0;
    gboolean valid = FALSE;
    if (text[0] != '\0') {
        line = strtol(text, &end, 10);
        valid = end != NULL && *end == '\0';
    }
    int line_count = rh_editor_get_line_count(ctx->editor);
    if (!valid || line < 1 || line > line_count) {
        char *message = g_strdup_printf("Enter a line between 1 and %d",
                                        line_count);
        gtk_label_set_text(GTK_LABEL(ctx->error_label), message);
        g_free(message);
        g_free(text);
        return;
    }
    g_free(text);
    int offset = rh_editor_offset_from_lsp(ctx->editor, (int)line - 1, 0);
    if (offset >= 0) {
        rh_editor_set_cursor_offset(ctx->editor, offset);
    }
    rh_editor_focus(ctx->editor);
    goto_line_dialog_close(ctx);
}

static void on_goto_line_cancel(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    GotoLineDialog *ctx = user_data;
    rh_editor_focus(ctx->editor);
    goto_line_dialog_close(ctx);
}

static gboolean on_goto_line_key(GtkEventControllerKey *controller,
                                 guint keyval, guint keycode,
                                 GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    if (keyval == GDK_KEY_Escape) {
        on_goto_line_cancel(NULL, user_data);
        return TRUE;
    }
    return FALSE;
}

static void action_goto_line(GSimpleAction *action, GVariant *parameter,
                             gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    GotoLineDialog *ctx = g_new0(GotoLineDialog, 1);
    ctx->app = self;
    ctx->editor = editor;
    ctx->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(ctx->window), "Go to Line");
    gtk_window_set_transient_for(GTK_WINDOW(ctx->window), self->window);
    gtk_window_set_modal(GTK_WINDOW(ctx->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(ctx->window), 340, 150);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    char *prompt = g_strdup_printf("Line number (1 – %d):",
                                   rh_editor_get_line_count(editor));
    gtk_box_append(GTK_BOX(box), gtk_label_new(prompt));
    g_free(prompt);
    ctx->entry = gtk_entry_new();
    gtk_entry_set_input_purpose(GTK_ENTRY(ctx->entry), GTK_INPUT_PURPOSE_DIGITS);
    gtk_widget_set_hexpand(ctx->entry, TRUE);
    gtk_box_append(GTK_BOX(box), ctx->entry);
    ctx->error_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(ctx->error_label), 0.0f);
    gtk_widget_add_css_class(ctx->error_label, "rh-agent-error");
    gtk_box_append(GTK_BOX(box), ctx->error_label);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_goto_line_cancel), ctx);
    GtkWidget *go = gtk_button_new_with_label("Go");
    gtk_widget_add_css_class(go, "suggested-action");
    g_signal_connect(go, "clicked", G_CALLBACK(on_goto_line_submit), ctx);
    g_signal_connect(ctx->entry, "activate", G_CALLBACK(on_goto_line_submit),
                     ctx);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), go);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(ctx->window), box);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_goto_line_key), ctx);
    gtk_widget_add_controller(ctx->window, keys);
    g_signal_connect(ctx->window, "destroy", G_CALLBACK(on_goto_line_destroy),
                     ctx);
    gtk_window_present(GTK_WINDOW(ctx->window));
    gtk_widget_grab_focus(ctx->entry);
}

static void action_find(GSimpleAction *action, GVariant *parameter,
                        gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_find_replace_present(editor, FALSE);
    }
}

static void action_replace(GSimpleAction *action, GVariant *parameter,
                           gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_find_replace_present(editor, TRUE);
    }
}

/* ---- Java language feature dialogs (completion/symbols/code actions) -- */

static void filter_chooser_rows(GtkWidget *list, const char *query) {
    if (list == NULL) {
        return;
    }
    char *folded = g_utf8_casefold(query != NULL ? query : "", -1);
    for (GtkWidget *row = gtk_widget_get_first_child(list); row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        const char *haystack = g_object_get_data(G_OBJECT(row), "rh-search");
        gboolean visible = folded[0] == '\0' ||
            (haystack != NULL && strstr(haystack, folded) != NULL);
        gtk_widget_set_visible(row, visible);
    }
    g_free(folded);
}

static GtkWidget *chooser_row(GtkListBox *list, const char *title,
                              const char *detail, int indent,
                              const char *search_text, int index) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(box, 8 + indent * 14);
    gtk_widget_set_margin_end(box, 8);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    GtkWidget *name = gtk_label_new(title != NULL ? title : "");
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_label_set_selectable(GTK_LABEL(name), FALSE);
    gtk_widget_add_css_class(name, "rh-dialog-title");
    gtk_widget_set_hexpand(name, TRUE);
    gtk_box_append(GTK_BOX(box), name);
    if (detail != NULL && detail[0] != '\0') {
        GtkWidget *detail_label = gtk_label_new(detail);
        gtk_label_set_xalign(GTK_LABEL(detail_label), 1.0f);
        gtk_label_set_ellipsize(GTK_LABEL(detail_label), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(detail_label, "rh-dialog-detail");
        gtk_box_append(GTK_BOX(box), detail_label);
    }
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    if (search_text != NULL) {
        char *folded = g_utf8_casefold(search_text, -1);
        g_object_set_data_full(G_OBJECT(row), "rh-search", folded, g_free);
    }
    g_object_set_data(G_OBJECT(row), "rh-idx", GINT_TO_POINTER(index + 1));
    gtk_list_box_append(list, row);
    return row;
}

static gboolean on_chooser_dialog_key(GtkEventControllerKey *controller,
                                      guint keyval, guint keycode,
                                      GdkModifierType state,
                                      gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    if (keyval == GDK_KEY_Escape) {
        gtk_window_destroy(GTK_WINDOW(user_data));
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *chooser_dialog_shell(RhApp *self, const char *title,
                                       const char *placeholder, int width,
                                       int height, GtkWidget **out_search,
                                       GtkWidget **out_list) {
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_set_transient_for(GTK_WINDOW(window), self->window);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), width, height);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);
    GtkWidget *search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), placeholder);
    gtk_box_append(GTK_BOX(root), search);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    gtk_widget_add_css_class(list, "rh-dialog-list");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_box_append(GTK_BOX(root), scroll);
    gtk_window_set_child(GTK_WINDOW(window), root);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_chooser_dialog_key),
                     window);
    gtk_widget_add_controller(window, keys);
    *out_search = search;
    *out_list = list;
    return window;
}

/* ---- inline completion ------------------------------------------------- */

static void on_editor_completion_accept(RhEditor *editor, int index,
                                        gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || editor != active_editor(self) ||
        self->completion_items == NULL || index < 0 ||
        (guint)index >= self->completion_items->len) {
        return;
    }
    JsonNode *item = g_ptr_array_index(self->completion_items, (guint)index);
    JsonNode *copy = json_node_copy(item);
    rh_lsp_bridge_apply_completion(self->lsp, editor, copy);
    json_node_free(copy);
    app_clear_completion_result(self);
}

static const char *completion_item_label(JsonNode *node) {
    if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
        return "";
    }
    return json_object_get_string_member_with_default(
        json_node_get_object(node), "label", "");
}

/* Group overloads by the method/constructor name before the first '('.
 * Non-callable items (fields, keywords, classes) group by full label. */
static gboolean completion_items_same_group(JsonNode *a, JsonNode *b) {
    const char *la = completion_item_label(a);
    const char *lb = completion_item_label(b);
    const char *oa = strchr(la, '(');
    const char *ob = strchr(lb, '(');
    gsize lena = oa != NULL ? (gsize)(oa - la) : strlen(la);
    gsize lenb = ob != NULL ? (gsize)(ob - lb) : strlen(lb);
    if (lena != lenb) {
        return FALSE;
    }
    return strncmp(la, lb, lena) == 0;
}

/* Within an overload group, prefer a signature whose first parameter is a
 * String (for example println(String x) for System.out.printl), so Enter
 * produces println("") with the caret inside the quotes. */
static gboolean completion_item_prefers_string_arg(JsonNode *node) {
    if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
        return FALSE;
    }
    const char *label = completion_item_label(node);
    const char *open = strchr(label, '(');
    if (open == NULL) {
        return FALSE;
    }
    open++;
    while (*open == ' ') {
        open++;
    }
    return g_str_has_prefix(open, "String ") ||
           g_str_has_prefix(open, "String)") ||
           g_str_has_prefix(open, "String,") ||
           g_str_has_prefix(open, "String...");
}

/* Reorder overload runs so a String-first overload is selected by default. */
static GPtrArray *completion_order_items(GPtrArray *items) {
    if (items == NULL) {
        return NULL;
    }
    GPtrArray *ordered = g_ptr_array_new();
    guint n = items->len;
    guint i = 0;
    while (i < n) {
        JsonNode *first = g_ptr_array_index(items, i);
        guint j = i + 1;
        while (j < n &&
               completion_items_same_group(
                   first, g_ptr_array_index(items, j))) {
            j++;
        }
        for (guint k = i; k < j; k++) {
            JsonNode *item = g_ptr_array_index(items, k);
            if (completion_item_prefers_string_arg(item)) {
                g_ptr_array_add(ordered, item);
            }
        }
        for (guint k = i; k < j; k++) {
            JsonNode *item = g_ptr_array_index(items, k);
            if (!completion_item_prefers_string_arg(item)) {
                g_ptr_array_add(ordered, item);
            }
        }
        i = j;
    }
    return ordered;
}

static char *word_prefix_at_cursor(RhEditor *editor) {
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return g_strdup("");
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int count = (int)g_utf8_strlen(text, -1);
    cursor = MAX(0, MIN(cursor, count));
    const char *end = g_utf8_offset_to_pointer(text, cursor);
    const char *start = end;
    while (start > text) {
        const char *prev = g_utf8_find_prev_char(text, start);
        if (prev == NULL) {
            break;
        }
        gunichar ch = g_utf8_get_char(prev);
        if (!(g_unichar_isalnum(ch) || ch == '_' || ch == '$')) {
            break;
        }
        start = prev;
    }
    char *prefix = g_strndup(start, (gsize)(end - start));
    g_free(text);
    return prefix;
}

static char *java_variable_detail(const RhJavaVariable *var) {
    const char *kind = var->kind == RH_JAVA_VAR_FIELD ? "Field" :
                       var->kind == RH_JAVA_VAR_PARAMETER ? "Parameter" :
                       "Local";
    if (var->type != NULL && var->type[0] != '\0') {
        return g_strdup_printf("%s: %s", kind, var->type);
    }
    return g_strdup(kind);
}

static int java_variable_lsp_kind(const RhJavaVariable *var) {
    if (var->kind == RH_JAVA_VAR_FIELD) {
        return 5; /* CompletionItemKind.Field */
    }
    return 6; /* CompletionItemKind.Variable */
}

static GPtrArray *collect_visible_java_variables(RhEditor *editor) {
    if (editor == NULL) {
        return NULL;
    }
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return NULL;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    GPtrArray *vars = rh_java_variables(text, cursor);
    g_free(text);
    return vars;
}

static gboolean editor_cursor_after_dot(RhEditor *editor) {
    if (editor == NULL) {
        return FALSE;
    }
    char *text = rh_editor_get_text(editor, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int cursor = rh_editor_get_cursor_offset(editor);
    int count = (int)g_utf8_strlen(text, -1);
    gboolean dot = FALSE;
    if (cursor > 0 && cursor <= count) {
        const char *end = g_utf8_offset_to_pointer(text, cursor);
        const char *prev = g_utf8_find_prev_char(text, end);
        if (prev != NULL && *prev == '.') {
            dot = TRUE;
        }
    }
    g_free(text);
    return dot;
}

static JsonObject *make_variable_completion_item(RhJavaVariable *var) {
    char *detail = java_variable_detail(var);
    JsonObject *item = json_object_new();
    json_object_set_string_member(item, "label", var->name);
    json_object_set_string_member(item, "insertText", var->name);
    json_object_set_string_member(item, "filterText", var->name);
    json_object_set_string_member(item, "detail", detail);
    json_object_set_int_member(item, "kind", java_variable_lsp_kind(var));
    g_free(detail);
    return item;
}

static void append_variable_completion_items(RhEditor *editor,
                                              JsonArray *array) {
    if (editor == NULL || array == NULL || !editor_is_java_source(editor) ||
        editor_cursor_after_dot(editor)) {
        return;
    }
    GPtrArray *vars = collect_visible_java_variables(editor);
    if (vars == NULL || vars->len == 0) {
        if (vars != NULL) {
            rh_java_variables_free(vars);
        }
        return;
    }
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    guint n = json_array_get_length(array);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(array, i);
        if (node != NULL && JSON_NODE_HOLDS_OBJECT(node)) {
            const char *label = json_object_get_string_member_with_default(
                json_node_get_object(node), "label", "");
            if (label[0] != '\0') {
                g_hash_table_add(seen, g_strdup(label));
            }
        }
    }
    guint added = 0;
    for (guint i = 0; i < vars->len && added < 100; i++) {
        RhJavaVariable *var = g_ptr_array_index(vars, i);
        if (var == NULL || var->name == NULL || var->name[0] == '\0' ||
            g_hash_table_contains(seen, var->name)) {
            continue;
        }
        g_hash_table_add(seen, g_strdup(var->name));
        json_array_add_object_element(array, make_variable_completion_item(var));
        added++;
    }
    g_hash_table_destroy(seen);
    rh_java_variables_free(vars);
}

static void show_word_completions(RhApp *self, RhEditor *editor,
                                  gboolean manual) {
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    app_clear_completion_result(self);
    GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        char *text = rh_editor_get_text(tab->editor, NULL);
        if (text != NULL) {
            g_ptr_array_add(texts, text);
        }
    }
    char *prefix = word_prefix_at_cursor(editor);
    GPtrArray *candidates = rh_word_completions_collect(
        (const char *const *)texts->pdata, texts->len, prefix, 200);
    g_ptr_array_unref(texts);
    g_free(prefix);
    GPtrArray *vars = editor_is_java_source(editor)
        ? collect_visible_java_variables(editor) : NULL;
    JsonArray *items_arr = json_array_new();
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    guint variable_count = 0;
    if (vars != NULL) {
        for (guint i = 0; i < vars->len && variable_count < 100; i++) {
            RhJavaVariable *var = g_ptr_array_index(vars, i);
            if (var == NULL || var->name == NULL || var->name[0] == '\0' ||
                g_hash_table_contains(seen, var->name)) {
                continue;
            }
            g_hash_table_add(seen, g_strdup(var->name));
            json_array_add_object_element(items_arr,
                                          make_variable_completion_item(var));
            variable_count++;
        }
        rh_java_variables_free(vars);
    }
    guint word_count = 0;
    if (candidates != NULL) {
        for (guint i = 0; i < candidates->len; i++) {
            RhWordCandidate *c = g_ptr_array_index(candidates, i);
            if (g_hash_table_contains(seen, c->word)) {
                continue;
            }
            g_hash_table_add(seen, g_strdup(c->word));
            JsonObject *item = json_object_new();
            json_object_set_string_member(item, "label", c->word);
            json_object_set_string_member(item, "insertText", c->word);
            json_object_set_string_member(item, "filterText", c->word);
            json_object_set_string_member(item, "detail", "Word");
            json_array_add_object_element(items_arr, item);
            word_count++;
        }
        rh_word_completions_free(candidates);
    }
    g_hash_table_destroy(seen);
    if (variable_count == 0 && word_count == 0) {
        json_array_unref(items_arr);
        rh_editor_hide_completions(editor);
        if (manual) {
            append_output(self, "==> No completions available");
        }
        return;
    }
    JsonNode *root = json_node_new(JSON_NODE_ARRAY);
    json_node_init_array(root, items_arr);
    json_array_unref(items_arr);
    self->completion_result = root;
    self->completion_items = g_ptr_array_new();
    JsonArray *array = json_node_get_array(root);
    guint n = json_array_get_length(array);
    for (guint i = 0; i < n; i++) {
        g_ptr_array_add(self->completion_items,
                        json_array_get_element(array, i));
    }
    guint count = MIN(n, 200u);
    RhCompletionEntry *entries = g_new0(RhCompletionEntry, count);
    for (guint i = 0; i < count; i++) {
        JsonNode *item = g_ptr_array_index(self->completion_items, i);
        JsonObject *obj = json_node_get_object(item);
        entries[i].label = json_object_get_string_member_with_default(
            obj, "label", "");
        entries[i].detail = json_object_get_string_member_with_default(
            obj, "detail", "Word");
        entries[i].filter_text = entries[i].label;
        entries[i].index = (int)i;
    }
    rh_editor_show_completions(editor, entries, count,
                               on_editor_completion_accept, self);
    g_free(entries);
}

static void on_completion_select(RhEditor *editor, int index,
                                 gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || self->completion_items == NULL ||
        index < 0 || (guint)index >= self->completion_items->len) {
        return;
    }
    self->completion_selected_editor = editor;
    self->completion_selected_index = index;
    JsonNode *item = g_ptr_array_index(self->completion_items, (guint)index);
    const char *label = completion_item_label(item);
    if (label == NULL || label[0] == '\0') {
        return;
    }
    const char *cached = g_hash_table_lookup(self->completion_docs, label);
    if (cached != NULL) {
        rh_editor_show_completion_doc(editor, cached);
        return;
    }
    if (g_strcmp0(self->completion_resolve_pending, label) == 0) {
        return;
    }
    g_free(self->completion_resolve_pending);
    self->completion_resolve_pending = g_strdup(label);
    rh_lsp_bridge_resolve_completion(self->lsp, editor, item);
}

static void on_lsp_completion_resolved(RhEditor *editor, const char *label,
                                       const char *markup, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || label == NULL || markup == NULL) {
        return;
    }
    if (self->completion_docs != NULL) {
        g_hash_table_replace(self->completion_docs, g_strdup(label),
                             g_strdup(markup));
    }
    if (g_strcmp0(self->completion_resolve_pending, label) == 0) {
        g_clear_pointer(&self->completion_resolve_pending, g_free);
    }
    if (editor == NULL || editor != active_editor(self) ||
        !rh_editor_completion_visible(editor)) {
        return;
    }
    if (self->completion_selected_editor == editor &&
        self->completion_items != NULL &&
        self->completion_selected_index >= 0 &&
        (guint)self->completion_selected_index < self->completion_items->len) {
        JsonNode *item = g_ptr_array_index(
            self->completion_items, (guint)self->completion_selected_index);
        if (g_strcmp0(completion_item_label(item), label) == 0) {
            rh_editor_show_completion_doc(editor, markup);
        }
    }
}

static void on_lsp_inlay_hints(RhEditor *editor, JsonNode *result,
                               gpointer user_data) {
    (void)user_data;
    if (editor == NULL) {
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_ARRAY(result)) {
        rh_editor_clear_inlay_hints(editor);
        return;
    }
    JsonArray *arr = json_node_get_array(result);
    guint n = json_array_get_length(arr);
    GArray *hints = g_array_new(FALSE, FALSE, sizeof(RhEditorInlayHint));
    GPtrArray *labels = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(arr, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        int line = 0, character = 0;
        if (json_object_has_member(obj, "position")) {
            JsonNode *pn = json_object_get_member(obj, "position");
            if (pn != NULL && JSON_NODE_HOLDS_OBJECT(pn)) {
                JsonObject *po = json_node_get_object(pn);
                line = (int)json_object_get_int_member_with_default(po, "line", 0);
                character = (int)json_object_get_int_member_with_default(
                    po, "character", 0);
            }
        }
        int offset = rh_editor_offset_from_lsp(editor, line, character);
        if (offset < 0) {
            continue;
        }
        GString *label = g_string_new(NULL);
        if (json_object_has_member(obj, "label")) {
            JsonNode *ln = json_object_get_member(obj, "label");
            if (JSON_NODE_HOLDS_VALUE(ln) &&
                json_node_get_value_type(ln) == G_TYPE_STRING) {
                g_string_append(label, json_node_get_string(ln));
            } else if (JSON_NODE_HOLDS_ARRAY(ln)) {
                JsonArray *parts = json_node_get_array(ln);
                guint pn = json_array_get_length(parts);
                for (guint p = 0; p < pn; p++) {
                    JsonNode *part = json_array_get_element(parts, p);
                    if (part != NULL && JSON_NODE_HOLDS_OBJECT(part)) {
                        g_string_append(label,
                            json_object_get_string_member_with_default(
                                json_node_get_object(part), "value", ""));
                    }
                }
            }
        }
        if (label->len == 0) {
            g_string_free(label, TRUE);
            continue;
        }
        char *copy = g_string_free(label, FALSE);
        RhEditorInlayHint hint = {.char_offset = offset,
                                  .label = copy};
        g_array_append_val(hints, hint);
        g_ptr_array_add(labels, copy);
    }
    rh_editor_set_inlay_hints(editor,
        (const RhEditorInlayHint *)hints->data, hints->len);
    g_array_free(hints, TRUE);
    g_ptr_array_unref(labels);
}

static void on_lsp_folding_ranges(RhEditor *editor, JsonNode *result,
                                  gpointer user_data) {
    (void)user_data;
    if (editor == NULL) {
        return;
    }
    if (result == NULL || !JSON_NODE_HOLDS_ARRAY(result)) {
        rh_editor_set_folding_ranges(editor, NULL, 0);
        return;
    }
    JsonArray *arr = json_node_get_array(result);
    guint n = json_array_get_length(arr);
    GArray *ranges = g_array_new(FALSE, FALSE, sizeof(RhEditorFoldRange));
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(arr, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        RhEditorFoldRange fr = {0};
        fr.start_line = (int)json_object_get_int_member_with_default(
            obj, "startLine", -1);
        fr.end_line = (int)json_object_get_int_member_with_default(
            obj, "endLine", -1);
        fr.folded = FALSE;
        if (fr.start_line >= 0 && fr.end_line > fr.start_line) {
            g_array_append_val(ranges, fr);
        }
    }
    rh_editor_set_folding_ranges(
        editor, (const RhEditorFoldRange *)ranges->data, ranges->len);
    g_array_free(ranges, TRUE);
}

static void on_lsp_linked_editing(RhEditor *editor, JsonNode *result,
                                  gpointer user_data) {
    (void)user_data;
    if (editor == NULL) {
        return;
    }
    GArray *spans = g_array_new(FALSE, FALSE, sizeof(RhEditorHighlightSpan));
    if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        JsonObject *obj = json_node_get_object(result);
        if (json_object_has_member(obj, "ranges")) {
            JsonNode *ranges_node = json_object_get_member(obj, "ranges");
            if (ranges_node != NULL && JSON_NODE_HOLDS_ARRAY(ranges_node)) {
                JsonArray *arr = json_node_get_array(ranges_node);
                guint n = json_array_get_length(arr);
                for (guint i = 0; i < n; i++) {
                    JsonNode *rnode = json_array_get_element(arr, i);
                    if (rnode == NULL || !JSON_NODE_HOLDS_OBJECT(rnode)) {
                        continue;
                    }
                    JsonObject *range = json_node_get_object(rnode);
                    JsonObject *st = json_object_has_member(range, "start")
                        ? json_object_get_object_member(range, "start") : NULL;
                    JsonObject *en = json_object_has_member(range, "end")
                        ? json_object_get_object_member(range, "end") : NULL;
                    if (st == NULL || en == NULL) {
                        continue;
                    }
                    int start = rh_editor_offset_from_lsp(editor,
                        (int)json_object_get_int_member_with_default(st, "line", 0),
                        (int)json_object_get_int_member_with_default(st, "character", 0));
                    int end = rh_editor_offset_from_lsp(editor,
                        (int)json_object_get_int_member_with_default(en, "line", 0),
                        (int)json_object_get_int_member_with_default(en, "character", 0));
                    if (start >= 0 && end > start) {
                        RhEditorHighlightSpan span = {start, end};
                        g_array_append_val(spans, span);
                    }
                }
            }
        }
    }
    rh_editor_set_highlight_spans(editor,
        (const RhEditorHighlightSpan *)spans->data, spans->len);
    g_array_free(spans, TRUE);
}

static char *format_peek_locations(RhApp *self, JsonNode *result) {
    GString *out = g_string_new(NULL);
    if (result == NULL) {
        return g_string_free(out, FALSE);
    }
    JsonNode *single[1] = {result};
    JsonArray *array = NULL;
    guint n = 0;
    if (JSON_NODE_HOLDS_ARRAY(result)) {
        array = json_node_get_array(result);
        n = json_array_get_length(array);
    } else if (JSON_NODE_HOLDS_OBJECT(result)) {
        n = 1;
    }
    guint shown = 0;
    for (guint i = 0; i < n && shown < 2; i++) {
        JsonNode *item = array != NULL ? json_array_get_element(array, i)
                                       : single[0];
        if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
            continue;
        }
        JsonObject *obj = json_node_get_object(item);
        const char *uri = json_object_get_string_member_with_default(
            obj, "uri", "");
        if (uri[0] == '\0') {
            continue;
        }
        char *path = g_filename_from_uri(uri, NULL, NULL);
        if (path == NULL) {
            continue;
        }
        int line = 0, character = 0;
        if (json_object_has_member(obj, "range")) {
            JsonNode *rn = json_object_get_member(obj, "range");
            if (rn != NULL && JSON_NODE_HOLDS_OBJECT(rn)) {
                JsonObject *ro = json_node_get_object(rn);
                JsonObject *st = json_object_has_member(ro, "start")
                    ? json_object_get_object_member(ro, "start") : NULL;
                if (st != NULL) {
                    line = (int)json_object_get_int_member_with_default(
                        st, "line", 0);
                    character = (int)json_object_get_int_member_with_default(
                        st, "character", 0);
                }
            }
        }
        char *content = NULL;
        gsize len = 0;
        if (g_file_get_contents(path, &content, &len, NULL)) {
            const char *relative = path;
            const char *root = project_root(self);
            if (root != NULL && g_str_has_prefix(path, root) &&
                path[strlen(root)] == '/') {
                relative = path + strlen(root) + 1;
            }
            if (shown > 0) {
                g_string_append(out, "\n\n");
            }
            g_string_append_printf(out, "**%s:%d:%d**\n", relative, line + 1,
                                   character + 1);
            char **lines = g_strsplit(content, "\n", -1);
            guint total = g_strv_length(lines);
            int first = MAX(0, line - 5);
            int last = MIN((int)total - 1, line + 8);
            for (int l = first; l <= last; l++) {
                char *src = lines[l];
                size_t slen = strlen(src);
                if (slen > 0 && src[slen - 1] == '\r') {
                    src[slen - 1] = '\0';
                }
                char *escaped = g_markup_escape_text(src, -1);
                g_string_append_printf(out, "%s%4d | %s\n",
                                       l == line ? ">" : " ", l + 1, escaped);
                g_free(escaped);
            }
            g_strfreev(lines);
            g_free(content);
            shown++;
        }
        g_free(path);
    }
    if (shown == 0) {
        g_string_append(out, "No location found");
    }
    return g_string_free(out, FALSE);
}

static void on_lsp_peek(RhEditor *editor, JsonNode *result,
                        gboolean references, gpointer user_data) {
    (void)references;
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    char *preview = format_peek_locations(self, result);
    rh_editor_show_popup_at(editor, rh_editor_get_cursor_offset(editor),
                            preview);
    g_free(preview);
}

static void on_editor_ctrl_click(RhEditor *editor, int char_offset,
                                 gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || editor != active_editor(self) ||
        char_offset < 0) {
        return;
    }
    rh_editor_set_cursor_offset(editor, char_offset);
    if (rh_lsp_bridge_is_ready(self->lsp)) {
        rh_lsp_bridge_definition(self->lsp, editor);
    }
}

static void on_lsp_hover_range(RhEditor *editor, int start_char,
                               int end_char, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    rh_editor_set_hover_range(editor, start_char, end_char);
}

typedef struct {
    RhApp *app;
    JsonNode *action;
} CodeActionPreviewCtx;

static void on_code_action_preview_apply(gpointer user_data) {
    CodeActionPreviewCtx *ctx = user_data;
    if (ctx == NULL || ctx->app == NULL || ctx->action == NULL) {
        return;
    }
    RhApp *self = ctx->app;
    rh_lsp_bridge_apply_code_action(self->lsp, active_editor(self),
                                    ctx->action);
}

static void on_code_action_preview_destroy(gpointer user_data) {
    CodeActionPreviewCtx *ctx = user_data;
    if (ctx == NULL) {
        return;
    }
    if (ctx->action != NULL) {
        json_node_free(ctx->action);
    }
    g_free(ctx);
}

static gboolean code_action_prefers_preview(JsonObject *action) {
    if (action == NULL || !json_object_has_member(action, "edit")) {
        return FALSE;
    }
    const char *kind = json_object_get_string_member_with_default(
        action, "kind", "");
    return g_str_has_prefix(kind, "refactor") ||
           g_str_has_prefix(kind, "source");
}

static void apply_code_action_with_preview(RhApp *self, RhEditor *editor,
                                           JsonNode *action) {
    if (self == NULL || action == NULL) {
        return;
    }
    if (self->lsp != NULL && JSON_NODE_HOLDS_OBJECT(action)) {
        JsonObject *obj = json_node_get_object(action);
        if (code_action_prefers_preview(obj)) {
            JsonNode *edit_node = json_object_get_member(obj, "edit");
            GPtrArray *previews =
                rh_lsp_bridge_preview_workspace_edit(self->lsp, edit_node);
            if (previews != NULL && previews->len > 0) {
                const char *title = json_object_get_string_member_with_default(
                    obj, "title", "Refactoring");
                char *window_title = g_strdup_printf("Preview: %s", title);
                CodeActionPreviewCtx *ctx = g_new0(CodeActionPreviewCtx, 1);
                ctx->app = self;
                ctx->action = json_node_copy(action);
                rh_refactor_preview_present(self->window, window_title,
                                            previews,
                                            on_code_action_preview_apply,
                                            on_code_action_preview_destroy,
                                            ctx);
                g_free(window_title);
                g_ptr_array_unref(previews);
                return;
            }
            if (previews != NULL) {
                g_ptr_array_unref(previews);
            }
        }
    }
    rh_lsp_bridge_apply_code_action(self->lsp, editor, action);
}

static void on_lsp_code_action_resolved(RhEditor *editor, JsonNode *action,
                                        gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || action == NULL) {
        return;
    }
    apply_code_action_with_preview(self, editor, action);
}

static void client_command_collect(JsonNode *node, char **uri, int *line,
                                   int *character, int *depth) {
    if (node == NULL || *depth > 8) {
        return;
    }
    (*depth)++;
    if (JSON_NODE_HOLDS_OBJECT(node)) {
        JsonObject *obj = json_node_get_object(node);
        const char *keys[] = {"uri", "file", "path", "fileUri", "file_uri"};
        for (size_t i = 0; i < G_N_ELEMENTS(keys) && *uri == NULL; i++) {
            const char *value = json_object_get_string_member_with_default(
                obj, keys[i], "");
            if (value[0] != '\0' && strstr(value, "://") != NULL) {
                *uri = g_strdup(value);
            } else if (value[0] != '\0' && *uri == NULL &&
                       g_file_test(value, G_FILE_TEST_EXISTS)) {
                GError *error = NULL;
                *uri = g_filename_to_uri(value, NULL, &error);
                g_clear_error(&error);
            }
        }
        if (json_object_has_member(obj, "line")) {
            *line = (int)json_object_get_int_member_with_default(obj, "line",
                                                                 *line);
        }
        if (json_object_has_member(obj, "character")) {
            *character = (int)json_object_get_int_member_with_default(
                obj, "character", *character);
        } else if (json_object_has_member(obj, "column")) {
            *character = (int)json_object_get_int_member_with_default(
                obj, "column", *character);
        }
        if (json_object_has_member(obj, "range")) {
            client_command_collect(json_object_get_member(obj, "range"), uri,
                                   line, character, depth);
        }
        GList *members = json_object_get_members(obj);
        for (GList *l = members; l != NULL && *uri == NULL; l = l->next) {
            client_command_collect(json_object_get_member(obj, l->data), uri,
                                   line, character, depth);
        }
        g_list_free(members);
    } else if (JSON_NODE_HOLDS_ARRAY(node)) {
        JsonArray *arr = json_node_get_array(node);
        guint n = json_array_get_length(arr);
        guint numeric_index = 0;
        for (guint i = 0; i < n && *uri == NULL; i++) {
            JsonNode *item = json_array_get_element(arr, i);
            if (JSON_NODE_HOLDS_VALUE(item) &&
                json_node_get_value_type(item) == G_TYPE_STRING) {
                const char *value = json_node_get_string(item);
                if (*uri == NULL && g_str_has_prefix(value, "file://")) {
                    *uri = g_strdup(value);
                    continue;
                }
                if (numeric_index == 0 && atoi(value) > 0 &&
                    strspn(value, "0123456789") == strlen(value)) {
                    *line = atoi(value);
                    numeric_index++;
                }
            } else if (JSON_NODE_HOLDS_OBJECT(item) && *uri == NULL) {
                client_command_collect(item, uri, line, character, depth);
            } else if (JSON_NODE_HOLDS_ARRAY(item) && *uri == NULL) {
                client_command_collect(item, uri, line, character, depth);
            }
        }
    } else if (JSON_NODE_HOLDS_VALUE(node) &&
               json_node_get_value_type(node) == G_TYPE_STRING) {
        const char *value = json_node_get_string(node);
        if (value != NULL && g_str_has_prefix(value, "file://")) {
            *uri = g_strdup(value);
        }
    }
}

static void on_lsp_client_command(JsonNode *data, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || data == NULL) {
        return;
    }
    JsonNode *root = data;
    if (JSON_NODE_HOLDS_OBJECT(data)) {
        JsonObject *obj = json_node_get_object(data);
        if (json_object_has_member(obj, "params") &&
            JSON_NODE_HOLDS_OBJECT(json_object_get_member(obj, "params"))) {
            root = json_object_get_member(obj, "params");
        }
    }
    const char *command = "";
    if (JSON_NODE_HOLDS_OBJECT(root)) {
        command = json_object_get_string_member_with_default(
            json_node_get_object(root), "command", "");
        if (command[0] == '\0' &&
            json_object_has_member(json_node_get_object(root), "arguments")) {
            JsonNode *args = json_object_get_member(json_node_get_object(root),
                                                    "arguments");
            if (JSON_NODE_HOLDS_OBJECT(args)) {
                command = json_object_get_string_member_with_default(
                    json_node_get_object(args), "command", "");
            }
        }
    }
    char *uri = NULL;
    int line = 0;
    int character = 0;
    int depth = 0;
    client_command_collect(root, &uri, &line, &character, &depth);
    if (uri != NULL) {
        GError *error = NULL;
        char *path = g_filename_from_uri(uri, NULL, &error);
        g_clear_error(&error);
        if (path != NULL && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            navigate_to_path(self, path, MAX(0, line), MAX(0, character), TRUE);
            char *msg = g_strdup_printf("==> Client command: %s",
                                        command[0] != '\0' ? command
                                                            : "open location");
            append_output(self, msg);
            g_free(msg);
        }
        g_free(path);
        g_free(uri);
    } else if (command[0] != '\0') {
        char *msg = g_strdup_printf("[jdtls] client command: %s", command);
        append_output(self, msg);
        g_free(msg);
    }
}

static void on_editor_hover_action(RhEditor *editor, int action,
                                   int char_offset, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || editor != active_editor(self)) {
        return;
    }
    if (char_offset >= 0) {
        rh_editor_set_cursor_offset(editor, char_offset);
    }
    if (action == RH_EDITOR_HOVER_ACTION_DEFINITION) {
        rh_lsp_bridge_definition(self->lsp, editor);
    } else if (action == RH_EDITOR_HOVER_ACTION_DECLARATION) {
        rh_lsp_bridge_declaration(self->lsp, editor);
    } else if (action == RH_EDITOR_HOVER_ACTION_QUICK_FIX) {
        int line = 0, character = 0, end_line = 0, end_character = 0;
        JsonNode *diag = find_diagnostic_at(self, editor, char_offset,
                                            &line, &character, &end_line,
                                            &end_character);
        const char *path = rh_editor_get_path(editor);
        if (diag != NULL && path != NULL && path[0] != '\0') {
            on_problem_quickfix(path, line, character, diag, self);
        }
    }
}

static void advance_code_lenses(RhApp *self);
static void present_code_lenses(RhApp *self);

static void on_code_lens_activate(RhEditor *editor, int index,
                                  gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL || self->code_lens_resolved == NULL ||
        index < 0 || (guint)index >= json_array_get_length(self->code_lens_resolved)) {
        return;
    }
    JsonNode *node = json_array_get_element(
        self->code_lens_resolved, (guint)index);
    if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
        return;
    }
    JsonObject *obj = json_node_get_object(node);
    if (!json_object_has_member(obj, "command")) {
        return;
    }
    JsonNode *cmd_node = json_object_get_member(obj, "command");
    const char *command = "";
    JsonNode *args = NULL;
    if (cmd_node != NULL && JSON_NODE_HOLDS_OBJECT(cmd_node)) {
        JsonObject *cmd = json_node_get_object(cmd_node);
        command = json_object_get_string_member_with_default(cmd, "command", "");
        if (json_object_has_member(cmd, "arguments")) {
            args = json_object_get_member(cmd, "arguments");
        }
    } else if (cmd_node != NULL && JSON_NODE_HOLDS_VALUE(cmd_node) &&
               json_node_get_value_type(cmd_node) == G_TYPE_STRING) {
        command = json_node_get_string(cmd_node);
    }
    if (command[0] != '\0') {
        rh_lsp_bridge_execute_command(self->lsp, editor, command, args);
    }
}

static void present_code_lenses(RhApp *self) {
    if (self == NULL || self->code_lens_editor == NULL) {
        return;
    }
    RhEditor *editor = self->code_lens_editor;
    if (self->code_lens_resolved == NULL ||
        json_array_get_length(self->code_lens_resolved) == 0) {
        rh_editor_clear_code_lenses(editor);
        return;
    }
    guint n = json_array_get_length(self->code_lens_resolved);
    RhEditorCodeLens *lenses = g_new0(RhEditorCodeLens, n);
    GPtrArray *labels = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(self->code_lens_resolved, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            lenses[i].label = "";
            lenses[i].char_offset = 0;
            continue;
        }
        JsonObject *obj = json_node_get_object(node);
        int line = 0, character = 0;
        if (json_object_has_member(obj, "range")) {
            JsonNode *rn = json_object_get_member(obj, "range");
            if (rn != NULL && JSON_NODE_HOLDS_OBJECT(rn)) {
                JsonObject *ro = json_node_get_object(rn);
                JsonObject *st = json_object_has_member(ro, "start")
                    ? json_object_get_object_member(ro, "start") : NULL;
                if (st != NULL) {
                    line = (int)json_object_get_int_member_with_default(
                        st, "line", 0);
                    character = (int)json_object_get_int_member_with_default(
                        st, "character", 0);
                }
            }
        }
        int offset = rh_editor_offset_from_lsp(editor, line, character);
        const char *title = "";
        if (json_object_has_member(obj, "command")) {
            JsonNode *cmd = json_object_get_member(obj, "command");
            if (cmd != NULL && JSON_NODE_HOLDS_OBJECT(cmd)) {
                title = json_object_get_string_member_with_default(
                    json_node_get_object(cmd), "title", "");
            }
        }
        if (title[0] == '\0') {
            title = "Code Lens";
        }
        char *copy = g_strdup(title);
        g_ptr_array_add(labels, copy);
        lenses[i].char_offset = MAX(0, offset);
        lenses[i].label = copy;
    }
    rh_editor_set_code_lenses(editor, lenses, n, on_code_lens_activate, self);
    g_free(lenses);
    g_ptr_array_unref(labels);
}

static void advance_code_lenses(RhApp *self) {
    if (self == NULL || self->code_lens_result == NULL ||
        self->code_lens_editor == NULL || self->code_lens_resolved == NULL) {
        return;
    }
    if (!JSON_NODE_HOLDS_ARRAY(self->code_lens_result)) {
        return;
    }
    JsonArray *arr = json_node_get_array(self->code_lens_result);
    guint n = json_array_get_length(arr);
    while (self->code_lens_next_index < n) {
        JsonNode *item = json_array_get_element(arr,
                                                self->code_lens_next_index);
        if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
            self->code_lens_next_index++;
            continue;
        }
        JsonObject *obj = json_node_get_object(item);
        if (json_object_has_member(obj, "command") &&
            json_object_get_member(obj, "command") != NULL &&
            !JSON_NODE_HOLDS_NULL(json_object_get_member(obj, "command"))) {
            json_array_add_element(self->code_lens_resolved,
                                   json_node_copy(item));
            self->code_lens_next_index++;
            continue;
        }
        rh_lsp_bridge_resolve_code_lens(self->lsp, self->code_lens_editor,
                                        item);
        return;
    }
    present_code_lenses(self);
}

static void on_lsp_code_lens(RhEditor *editor, JsonNode *result,
                             gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor == NULL) {
        return;
    }
    if (self->code_lens_result != NULL) {
        json_node_free(self->code_lens_result);
        self->code_lens_result = NULL;
    }
    if (self->code_lens_resolved != NULL) {
        json_array_unref(self->code_lens_resolved);
        self->code_lens_resolved = NULL;
    }
    self->code_lens_editor = editor;
    self->code_lens_next_index = 0;
    if (result == NULL || !JSON_NODE_HOLDS_ARRAY(result)) {
        rh_editor_clear_code_lenses(editor);
        return;
    }
    self->code_lens_result = json_node_copy(result);
    self->code_lens_resolved = json_array_new();
    advance_code_lenses(self);
}

static void on_lsp_code_lens_resolved(RhEditor *editor, JsonNode *result,
                                      gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || editor != self->code_lens_editor ||
        self->code_lens_result == NULL || self->code_lens_resolved == NULL) {
        return;
    }
    JsonArray *arr = json_node_get_array(self->code_lens_result);
    guint n = json_array_get_length(arr);
    if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        if (self->code_lens_next_index < n) {
            JsonNode *original = json_array_get_element(
                arr, self->code_lens_next_index);
            JsonNode *copy = json_node_copy(result);
            if (original != NULL && JSON_NODE_HOLDS_OBJECT(original) &&
                !json_object_has_member(json_node_get_object(copy), "range") &&
                json_object_has_member(json_node_get_object(original), "range")) {
                json_object_set_member(
                    json_node_get_object(copy), "range",
                    json_node_copy(json_object_get_member(
                        json_node_get_object(original), "range")));
            }
            json_array_add_element(self->code_lens_resolved, copy);
        }
    } else if (self->code_lens_next_index < n) {
        json_array_add_element(
            self->code_lens_resolved,
            json_node_copy(json_array_get_element(arr,
                                                  self->code_lens_next_index)));
    }
    self->code_lens_next_index++;
    advance_code_lenses(self);
}

static void on_problem_quickfix(const char *path, int line, int character,
                                JsonNode *diagnostic, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || path == NULL) {
        return;
    }
    open_file(self, path);
    RhEditor *editor = active_editor(self);
    if (editor == NULL) {
        return;
    }
    int offset = rh_editor_offset_from_lsp(editor, line, character);
    if (offset >= 0) {
        rh_editor_set_cursor_offset(editor, offset);
    }
    rh_editor_focus(editor);
    if (!rh_lsp_bridge_is_ready(self->lsp)) {
        append_output(self, "==> Java language server is not ready for quick fixes");
        return;
    }
    int end_line = line;
    int end_char = character;
    if (diagnostic != NULL && JSON_NODE_HOLDS_OBJECT(diagnostic)) {
        JsonObject *diag = json_node_get_object(diagnostic);
        if (json_object_has_member(diag, "range")) {
            JsonNode *rn = json_object_get_member(diag, "range");
            if (rn != NULL && JSON_NODE_HOLDS_OBJECT(rn)) {
                JsonObject *ro = json_node_get_object(rn);
                JsonObject *en = json_object_has_member(ro, "end")
                    ? json_object_get_object_member(ro, "end") : NULL;
                if (en != NULL) {
                    end_line = (int)json_object_get_int_member_with_default(
                        en, "line", line);
                    end_char = (int)json_object_get_int_member_with_default(
                        en, "character", character);
                }
            }
        }
    }
    rh_lsp_bridge_code_actions_for_diagnostic(self->lsp, editor, line,
                                              character, end_line, end_char,
                                              diagnostic);
}

static void on_lsp_completion(RhEditor *editor, JsonNode *result,
                              int request_offset, gpointer user_data) {
    RhApp *self = user_data;
    if (editor == NULL || editor != active_editor(self)) {
        return;
    }
    if (self->completion_pending_editor != editor ||
        self->completion_pending_offset != request_offset) {
        return;
    }
    self->completion_pending_editor = NULL;
    self->completion_pending_offset = -1;
    gboolean manual = self->completion_manual_request;
    self->completion_manual_request = FALSE;
    RhEditor *active = active_editor(self);
    if (active != editor) {
        return;
    }
    JsonNode *copy = result != NULL ? json_node_copy(result) : NULL;
    GPtrArray *items = g_ptr_array_new();
    JsonArray *array = NULL;
    if (copy != NULL) {
        if (JSON_NODE_HOLDS_ARRAY(copy)) {
            array = json_node_get_array(copy);
        } else if (JSON_NODE_HOLDS_OBJECT(copy)) {
            JsonObject *obj = json_node_get_object(copy);
            if (json_object_has_member(obj, "items")) {
                JsonNode *in = json_object_get_member(obj, "items");
                if (in != NULL && JSON_NODE_HOLDS_ARRAY(in)) {
                    array = json_node_get_array(in);
                }
            }
        }
    }
    if (array != NULL) {
        append_variable_completion_items(editor, array);
        guint n = json_array_get_length(array);
        for (guint i = 0; i < n; i++) {
            JsonNode *item = json_array_get_element(array, i);
            if (item != NULL && JSON_NODE_HOLDS_OBJECT(item)) {
                g_ptr_array_add(items, item);
            }
        }
    }
    if (items->len == 0) {
        g_ptr_array_unref(items);
        if (copy != NULL) {
            json_node_free(copy);
        }
        rh_editor_hide_completions(editor);
        if (rh_settings_get_word_completion(self->settings)) {
            show_word_completions(self, editor, manual);
        } else if (manual) {
            append_output(self, "==> No completions available");
        }
        return;
    }
    GPtrArray *ordered = completion_order_items(items);
    g_ptr_array_unref(items);
    items = ordered;
    /* Preselect item (if any) becomes the default first row. */
    for (guint i = 0; i < items->len; i++) {
        JsonNode *node = g_ptr_array_index(items, i);
        if (JSON_NODE_HOLDS_OBJECT(node) &&
            json_object_get_boolean_member_with_default(
                json_node_get_object(node), "preselect", FALSE)) {
            if (i > 0) {
                gpointer moved = g_ptr_array_remove_index(items, i);
                g_ptr_array_insert(items, 0, moved);
            }
            break;
        }
    }
    app_clear_completion_result(self);
    self->completion_result = copy;
    self->completion_items = items;
    guint count = MIN(items->len, 200u);
    RhCompletionEntry *entries = g_new0(RhCompletionEntry, count);
    GPtrArray *owned = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < count; i++) {
        JsonObject *item = json_node_get_object(
            g_ptr_array_index(items, i));
        const char *label = json_object_get_string_member_with_default(
            item, "label", "");
        const char *detail = json_object_get_string_member_with_default(
            item, "detail", "");
        const char *filter = json_object_get_string_member_with_default(
            item, "filterText", "");
        const char *ldetail = "";
        const char *ldescription = "";
        if (json_object_has_member(item, "labelDetails")) {
            JsonNode *ld = json_object_get_member(item, "labelDetails");
            if (ld != NULL && JSON_NODE_HOLDS_OBJECT(ld)) {
                JsonObject *ldo = json_node_get_object(ld);
                ldetail = json_object_get_string_member_with_default(
                    ldo, "detail", "");
                ldescription = json_object_get_string_member_with_default(
                    ldo, "description", "");
            }
        }
        const char *base_label = label[0] != '\0' ? label : filter;
        char *display_label = g_strdup_printf("%s%s", base_label, ldetail);
        g_ptr_array_add(owned, display_label);
        const char *base_detail = detail;
        if (base_detail[0] == '\0') {
            base_detail = ldescription;
        }
        char *detail_text = NULL;
        gboolean deprecated = FALSE;
        if (json_object_has_member(item, "tags")) {
            JsonNode *tags = json_object_get_member(item, "tags");
            if (tags != NULL && JSON_NODE_HOLDS_ARRAY(tags)) {
                JsonArray *tarr = json_node_get_array(tags);
                guint tn = json_array_get_length(tarr);
                for (guint t = 0; t < tn; t++) {
                    if (json_array_get_int_element(tarr, t) == 1) {
                        deprecated = TRUE;
                    }
                }
            }
        }
        if (deprecated) {
            detail_text = g_strdup_printf("%s%s", base_detail,
                                          base_detail[0] != '\0'
                                              ? " · deprecated"
                                              : "deprecated");
            g_ptr_array_add(owned, detail_text);
        }
        char *commit_chars = NULL;
        if (json_object_has_member(item, "commitCharacters")) {
            JsonNode *cc = json_object_get_member(item, "commitCharacters");
            if (cc != NULL && JSON_NODE_HOLDS_ARRAY(cc)) {
                GString *ccs = g_string_new(NULL);
                JsonArray *carr = json_node_get_array(cc);
                guint cn = json_array_get_length(carr);
                for (guint c = 0; c < cn; c++) {
                    const char *ch = json_array_get_string_element(carr, c);
                    if (ch != NULL) {
                        g_string_append(ccs, ch);
                    }
                }
                commit_chars = g_string_free(ccs, FALSE);
                g_ptr_array_add(owned, commit_chars);
            }
        }
        entries[i].label = display_label;
        entries[i].detail = detail_text != NULL ? detail_text : base_detail;
        entries[i].filter_text = filter[0] != '\0' ? filter : base_label;
        entries[i].commit_chars = commit_chars;
        entries[i].deprecated = deprecated;
        entries[i].index = (int)i;
    }
    rh_editor_show_completions(editor, entries, count,
                               on_editor_completion_accept, self);
    g_ptr_array_unref(owned);
    g_free(entries);
}

/* ---- symbols chooser ------------------------------------------------- */

typedef struct {
    char *name;
    char *container;
    int kind;
    char *uri;
    int line;
    int character;
    int depth;
} SymbolEntry;

static void symbol_entry_free(gpointer data) {
    SymbolEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->name);
    g_free(entry->container);
    g_free(entry->uri);
    g_free(entry);
}

static const char *symbol_kind_name(int kind) {
    switch (kind) {
    case 1: return "File";
    case 2: return "Module";
    case 3: return "Namespace";
    case 4: return "Package";
    case 5: return "Class";
    case 6: return "Method";
    case 7: return "Property";
    case 8: return "Field";
    case 9: return "Constructor";
    case 10: return "Enum";
    case 11: return "Interface";
    case 12: return "Function";
    case 13: return "Variable";
    case 14: return "Constant";
    case 15: return "String";
    case 16: return "Number";
    case 17: return "Boolean";
    case 18: return "Array";
    case 19: return "Object";
    case 20: return "Key";
    case 21: return "Null";
    case 22: return "EnumMember";
    case 23: return "Struct";
    case 24: return "Event";
    case 25: return "Operator";
    case 26: return "TypeParameter";
    default: return "Symbol";
    }
}

static void parse_range_start(JsonNode *range_node, int *line, int *character) {
    if (range_node == NULL || !JSON_NODE_HOLDS_OBJECT(range_node)) {
        return;
    }
    JsonObject *range = json_node_get_object(range_node);
    if (!json_object_has_member(range, "start")) {
        return;
    }
    JsonNode *start_node = json_object_get_member(range, "start");
    if (start_node == NULL || !JSON_NODE_HOLDS_OBJECT(start_node)) {
        return;
    }
    JsonObject *start = json_node_get_object(start_node);
    *line = (int)json_object_get_int_member_with_default(start, "line", 0);
    *character = (int)json_object_get_int_member_with_default(start,
                                                               "character", 0);
}

static void collect_symbols(GPtrArray *entries, JsonNode *node,
                            const char *default_uri,
                            const char *container_prefix, int depth) {
    if (node == NULL) {
        return;
    }
    if (JSON_NODE_HOLDS_ARRAY(node)) {
        JsonArray *array = json_node_get_array(node);
        guint n = json_array_get_length(array);
        for (guint i = 0; i < n; i++) {
            collect_symbols(entries, json_array_get_element(array, i),
                            default_uri, container_prefix, depth);
        }
        return;
    }
    if (!JSON_NODE_HOLDS_OBJECT(node)) {
        return;
    }
    JsonObject *obj = json_node_get_object(node);
    const char *name = json_object_get_string_member_with_default(
        obj, "name", "");
    int kind = (int)json_object_get_int_member_with_default(obj, "kind", 0);
    const char *container = json_object_get_string_member_with_default(
        obj, "containerName", container_prefix != NULL ? container_prefix : "");
    char *uri = NULL;
    int line = 0;
    int character = 0;
    if (json_object_has_member(obj, "location")) {
        JsonNode *loc_node = json_object_get_member(obj, "location");
        if (loc_node != NULL && JSON_NODE_HOLDS_OBJECT(loc_node)) {
            JsonObject *loc = json_node_get_object(loc_node);
            const char *loc_uri = json_object_get_string_member_with_default(
                loc, "uri", "");
            if (loc_uri[0] != '\0') {
                uri = g_strdup(loc_uri);
            }
            if (json_object_has_member(loc, "range")) {
                parse_range_start(json_object_get_member(loc, "range"), &line,
                                  &character);
            }
        }
    } else {
        if (default_uri != NULL && default_uri[0] != '\0') {
            uri = g_strdup(default_uri);
        }
        if (json_object_has_member(obj, "selectionRange")) {
            parse_range_start(json_object_get_member(obj, "selectionRange"),
                              &line, &character);
        } else if (json_object_has_member(obj, "range")) {
            parse_range_start(json_object_get_member(obj, "range"), &line,
                              &character);
        }
    }
    if (name[0] != '\0' && uri != NULL && uri[0] != '\0') {
        SymbolEntry *entry = g_new0(SymbolEntry, 1);
        entry->name = g_strdup(name);
        entry->container = g_strdup(container != NULL ? container : "");
        entry->kind = kind;
        entry->uri = uri;
        entry->line = line;
        entry->character = character;
        entry->depth = depth;
        g_ptr_array_add(entries, entry);
        uri = NULL;
    }
    g_free(uri);
    if (json_object_has_member(obj, "children")) {
        JsonNode *children = json_object_get_member(obj, "children");
        if (children != NULL && JSON_NODE_HOLDS_ARRAY(children)) {
            collect_symbols(entries, children, default_uri, name, depth + 1);
        }
    }
}

typedef struct {
    RhApp *app;
    GtkWidget *window;
    GtkWidget *list;
    GPtrArray *entries; /* SymbolEntry* owned */
} SymbolsDialog;

static void symbols_dialog_free(SymbolsDialog *dlg) {
    if (dlg == NULL) {
        return;
    }
    if (dlg->entries != NULL) {
        g_ptr_array_unref(dlg->entries);
    }
    g_free(dlg);
}

static void on_symbols_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    symbols_dialog_free(user_data);
}

static void symbols_apply_row(SymbolsDialog *dlg, GtkListBoxRow *row) {
    if (dlg == NULL || row == NULL) {
        return;
    }
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "rh-idx")) - 1;
    if (idx < 0 || (guint)idx >= dlg->entries->len) {
        return;
    }
    SymbolEntry *entry = g_ptr_array_index(dlg->entries, idx);
    RhApp *app = dlg->app;
    GError *error = NULL;
    char *path = g_filename_from_uri(entry->uri, NULL, &error);
    g_clear_error(&error);
    if (path == NULL) {
        char *msg = g_strdup_printf("==> Cannot open symbol location: %s",
                                    entry->uri);
        append_output(app, msg);
        g_free(msg);
        return;
    }
    LspOpenLocation *loc = g_new0(LspOpenLocation, 1);
    loc->app = app;
    loc->path = path;
    loc->line = entry->line;
    loc->character = entry->character;
    gtk_window_destroy(GTK_WINDOW(dlg->window));
    g_idle_add(open_location_idle, loc);
}

static void on_symbols_row_activated(GtkListBox *list, GtkListBoxRow *row,
                                     gpointer user_data) {
    (void)list;
    symbols_apply_row(user_data, row);
}

static void on_symbols_filter_changed(GtkEditable *editable,
                                      gpointer user_data) {
    SymbolsDialog *dlg = user_data;
    const char *raw = gtk_editable_get_text(editable);
    char *kind_filter = NULL;
    char *query = NULL;
    rh_symbol_query_parse(raw, &kind_filter, &query);
    char *folded = g_utf8_casefold(query != NULL ? query : "", -1);
    for (GtkWidget *row = gtk_widget_get_first_child(dlg->list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
        int kind = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row),
                                                     "rh-symbol-kind"));
        const char *haystack = g_object_get_data(G_OBJECT(row), "rh-search");
        gboolean kind_ok = kind == 0 ||
                           rh_symbol_kind_matches(kind, kind_filter);
        gboolean text_ok = folded[0] == '\0' ||
                           (haystack != NULL &&
                            strstr(haystack, folded) != NULL);
        gtk_widget_set_visible(row, kind_ok && text_ok);
    }
    g_free(folded);
    g_free(kind_filter);
    g_free(query);
}

static void on_symbols_filter_activate(GtkSearchEntry *entry,
                                       gpointer user_data) {
    (void)entry;
    SymbolsDialog *dlg = user_data;
    for (GtkWidget *row = gtk_widget_get_first_child(dlg->list); row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        if (gtk_widget_get_visible(row)) {
            symbols_apply_row(dlg, GTK_LIST_BOX_ROW(row));
            return;
        }
    }
}

static void on_lsp_symbols(RhEditor *source, JsonNode *result,
                           gboolean workspace, gpointer user_data) {
    RhApp *self = user_data;
    if (result == NULL) {
        if (workspace) {
            append_output(self, "==> No workspace symbols found");
        }
        return;
    }
    GPtrArray *entries = g_ptr_array_new_with_free_func(symbol_entry_free);
    char *default_uri = NULL;
    if (!workspace && source != NULL) {
        const char *path = rh_editor_get_path(source);
        if (path != NULL && path[0] != '\0') {
            default_uri = g_filename_to_uri(path, NULL, NULL);
        }
    }
    collect_symbols(entries, result, default_uri, "", 0);
    g_free(default_uri);
    if (entries->len == 0) {
        append_output(self, workspace ? "==> No workspace symbols found"
                                      : "==> No document symbols found");
        g_ptr_array_unref(entries);
        return;
    }
    SymbolsDialog *dlg = g_new0(SymbolsDialog, 1);
    dlg->app = self;
    dlg->entries = entries;
    GtkWidget *search = NULL;
    dlg->window = chooser_dialog_shell(self,
        workspace ? "Workspace Symbols" : "Document Symbols",
        "Filter symbols", 520, 420, &search, &dlg->list);
    for (guint i = 0; i < entries->len; i++) {
        SymbolEntry *entry = g_ptr_array_index(entries, i);
        char *detail = NULL;
        if (entry->container[0] != '\0') {
            detail = g_strdup_printf("%s · %s",
                                     symbol_kind_name(entry->kind),
                                     entry->container);
        } else {
            detail = g_strdup(symbol_kind_name(entry->kind));
        }
        char *searchable = g_strdup_printf("%s %s %s", entry->name,
                                           symbol_kind_name(entry->kind),
                                           entry->container);
        GtkWidget *row_widget = chooser_row(
            GTK_LIST_BOX(dlg->list), entry->name, detail, entry->depth,
            searchable, (int)i);
        if (row_widget != NULL) {
            g_object_set_data(G_OBJECT(row_widget), "rh-symbol-kind",
                              GINT_TO_POINTER(entry->kind));
        }
        g_free(searchable);
        g_free(detail);
    }
    g_signal_connect(dlg->list, "row-activated",
                     G_CALLBACK(on_symbols_row_activated), dlg);
    g_signal_connect(search, "changed", G_CALLBACK(on_symbols_filter_changed),
                     dlg);
    g_signal_connect(search, "activate",
                     G_CALLBACK(on_symbols_filter_activate), dlg);
    g_signal_connect(dlg->window, "destroy", G_CALLBACK(on_symbols_destroy),
                     dlg);
    gtk_window_present(GTK_WINDOW(dlg->window));
    gtk_widget_grab_focus(search);
}

/* ---- code action chooser --------------------------------------------- */

typedef struct {
    RhApp *app;
    RhEditor *editor;
    GtkWidget *window;
    GtkWidget *list;
    JsonNode *result; /* owned deep copy */
    GPtrArray *items; /* borrowed nodes into @result */
} CodeActionDialog;

static void code_action_dialog_free(CodeActionDialog *dlg) {
    if (dlg == NULL) {
        return;
    }
    if (dlg->result != NULL) {
        json_node_free(dlg->result);
    }
    if (dlg->items != NULL) {
        g_ptr_array_unref(dlg->items);
    }
    g_free(dlg);
}

static void on_code_action_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    code_action_dialog_free(user_data);
}

static void code_action_apply_row(CodeActionDialog *dlg, GtkListBoxRow *row) {
    if (dlg == NULL || row == NULL) {
        return;
    }
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "rh-idx")) - 1;
    if (idx < 0 || (guint)idx >= dlg->items->len) {
        return;
    }
    RhApp *app = dlg->app;
    RhEditor *editor = dlg->editor;
    JsonNode *copy = json_node_copy(g_ptr_array_index(dlg->items, idx));
    gtk_window_destroy(GTK_WINDOW(dlg->window));
    if (JSON_NODE_HOLDS_OBJECT(copy)) {
        JsonObject *action = json_node_get_object(copy);
        if (json_object_has_member(action, "edit") ||
            json_object_has_member(action, "command")) {
            apply_code_action_with_preview(app, editor, copy);
        } else {
            rh_lsp_bridge_resolve_code_action(app->lsp, editor, copy);
        }
    }
    json_node_free(copy);
}

static void on_code_action_row_activated(GtkListBox *list, GtkListBoxRow *row,
                                         gpointer user_data) {
    (void)list;
    code_action_apply_row(user_data, row);
}

static void on_code_action_filter_changed(GtkEditable *editable,
                                          gpointer user_data) {
    CodeActionDialog *dlg = user_data;
    filter_chooser_rows(dlg->list, gtk_editable_get_text(editable));
}

static void on_code_action_filter_activate(GtkSearchEntry *entry,
                                           gpointer user_data) {
    (void)entry;
    CodeActionDialog *dlg = user_data;
    for (GtkWidget *row = gtk_widget_get_first_child(dlg->list); row != NULL;
         row = gtk_widget_get_next_sibling(row)) {
        if (gtk_widget_get_visible(row)) {
            code_action_apply_row(dlg, GTK_LIST_BOX_ROW(row));
            return;
        }
    }
}

static void on_lsp_code_actions(RhEditor *editor, JsonNode *result,
                                gpointer user_data) {
    RhApp *self = user_data;
    if (editor == NULL || result == NULL || !JSON_NODE_HOLDS_ARRAY(result)) {
        append_output(self, "==> No code actions available");
        return;
    }
    JsonNode *copy = json_node_copy(result);
    GPtrArray *items = g_ptr_array_new();
    JsonArray *array = json_node_get_array(copy);
    guint n = json_array_get_length(array);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(array, i);
        if (item != NULL && JSON_NODE_HOLDS_OBJECT(item)) {
            g_ptr_array_add(items, item);
        }
    }
    if (items->len == 0) {
        append_output(self, "==> No code actions available");
        g_ptr_array_unref(items);
        json_node_free(copy);
        return;
    }
    CodeActionDialog *dlg = g_new0(CodeActionDialog, 1);
    dlg->app = self;
    dlg->editor = editor;
    dlg->result = copy;
    dlg->items = items;
    GtkWidget *search = NULL;
    dlg->window = chooser_dialog_shell(self, "Code Actions",
                                       "Filter code actions", 500, 380,
                                       &search, &dlg->list);
    for (guint i = 0; i < items->len; i++) {
        JsonObject *action = json_node_get_object(g_ptr_array_index(items, i));
        const char *title = json_object_get_string_member_with_default(
            action, "title", "Action");
        const char *kind = json_object_get_string_member_with_default(
            action, "kind", "");
        gboolean preferred = json_object_get_boolean_member_with_default(
            action, "isPreferred", FALSE);
        const char *disabled = "";
        if (json_object_has_member(action, "disabled")) {
            JsonNode *dn = json_object_get_member(action, "disabled");
            if (dn != NULL && JSON_NODE_HOLDS_VALUE(dn) &&
                json_node_get_value_type(dn) == G_TYPE_STRING) {
                disabled = json_node_get_string(dn);
            }
        }
        char *display_title = preferred
            ? g_strdup_printf("★ %s", title) : g_strdup(title);
        char *detail = disabled[0] != '\0'
            ? g_strdup_printf("%s · disabled: %s", kind, disabled)
            : g_strdup(kind);
        char *searchable = g_strdup_printf("%s %s %s", title, kind, disabled);
        chooser_row(GTK_LIST_BOX(dlg->list), display_title, detail, 0,
                    searchable, (int)i);
        g_free(searchable);
        g_free(detail);
        g_free(display_title);
    }
    g_signal_connect(dlg->list, "row-activated",
                     G_CALLBACK(on_code_action_row_activated), dlg);
    g_signal_connect(search, "changed",
                     G_CALLBACK(on_code_action_filter_changed), dlg);
    g_signal_connect(search, "activate",
                     G_CALLBACK(on_code_action_filter_activate), dlg);
    g_signal_connect(dlg->window, "destroy",
                     G_CALLBACK(on_code_action_destroy), dlg);
    gtk_window_present(GTK_WINDOW(dlg->window));
    gtk_widget_grab_focus(search);
}

/* ---- Java action implementations ------------------------------------- */

static void action_java_signature(GSimpleAction *action, GVariant *parameter,
                                  gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_signature_help(self->lsp, editor);
    }
}

static void action_java_code_actions(GSimpleAction *action, GVariant *parameter,
                                     gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_code_actions(self->lsp, editor);
    }
}

static void action_java_organize_imports(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_organize_imports(self->lsp, editor);
    }
}

static void action_java_document_symbols(GSimpleAction *action,
                                         GVariant *parameter,
                                         gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    RhEditor *editor = active_editor(self);
    if (editor != NULL) {
        rh_lsp_bridge_document_symbols(self->lsp, editor);
    }
}

static void on_ws_symbol_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    GtkWidget *window = user_data;
    RhApp *self = g_object_get_data(G_OBJECT(window), "rh-app");
    GtkWidget *entry = g_object_get_data(G_OBJECT(window), "rh-entry");
    char *query = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
    gtk_window_destroy(GTK_WINDOW(window));
    rh_lsp_bridge_workspace_symbols(self->lsp, active_editor(self), query);
    g_free(query);
}

static void action_java_workspace_symbols(GSimpleAction *action,
                                          GVariant *parameter,
                                          gpointer user_data) {
    (void)action;
    (void)parameter;
    RhApp *self = user_data;
    if (project_root(self) == NULL) {
        append_output(self, "==> Open a project or folder before searching symbols");
        return;
    }
    GtkWidget *dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Workspace Symbols");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), self->window);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 460, 160);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_box_append(GTK_BOX(box), gtk_label_new("Search workspace symbols by name:"));
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
                                   "Type a symbol name (e.g. App)");
    gtk_widget_set_hexpand(entry, TRUE);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             dialog);
    GtkWidget *search = gtk_button_new_with_label("Search");
    gtk_widget_add_css_class(search, "suggested-action");
    g_object_set_data(G_OBJECT(dialog), "rh-app", self);
    g_object_set_data(G_OBJECT(dialog), "rh-entry", entry);
    g_signal_connect(search, "clicked", G_CALLBACK(on_ws_symbol_submit),
                     dialog);
    g_signal_connect(entry, "activate", G_CALLBACK(on_ws_symbol_submit),
                     dialog);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), search);
    gtk_box_append(GTK_BOX(box), entry);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(entry);
}

/* ---- OpenCode ACP agent panel glue ----------------------------------- */

static void agent_clear_pending(RhApp *self) {
    g_clear_pointer(&self->pending_agent_text, g_free);
    self->pending_agent_attach = FALSE;
}

/* Issue an agent.* engine call; takes ownership of @params. Falls back to
 * calling @callback with an error if the engine cannot be started/called so
 * callers never wait forever for a response. */
static void agent_call(RhApp *self, const char *method, JsonObject *params,
                       RhEngineResponseFunc callback, gpointer user_data) {
    if (!ensure_engine(self)) {
        json_object_unref(params);
        if (callback != NULL) {
            callback(self->engine, FALSE, NULL, "engine unavailable",
                     user_data);
        }
        return;
    }
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, params);
    json_object_unref(params);
    GError *error = NULL;
    guint64 id = rh_engine_call(self->engine, method, node, callback,
                                user_data, &error);
    if (id == 0) {
        const char *message = error != NULL ? error->message
                                            : "engine call failed";
        append_output(self, message);
        if (callback != NULL) {
            callback(self->engine, FALSE, NULL, message, user_data);
        }
        g_clear_error(&error);
    }
    json_node_free(node);
}

static void agent_apply_session_result(RhApp *self, JsonObject *obj) {
    if (obj == NULL || self->agent_panel == NULL) {
        return;
    }
    const char *session_id = json_object_get_string_member_with_default(
        obj, "session_id", "");
    if (session_id[0] != '\0') {
        g_free(self->agent_session_id);
        self->agent_session_id = g_strdup(session_id);
    }
    if (json_object_has_member(obj, "config_options")) {
        rh_agent_panel_set_config_options(
            self->agent_panel, json_object_get_member(obj, "config_options"));
    }
}

static void on_agent_start_response(RhEngine *engine, gboolean ok,
                                    JsonNode *result,
                                    const char *error_message,
                                    gpointer user_data) {
    (void)engine;
    AgentRequestCtx *ctx = user_data;
    RhApp *self = ctx != NULL ? ctx->self : NULL;
    guint generation = ctx != NULL ? ctx->generation : 0;
    g_free(ctx);
    if (self == NULL || generation != self->agent_generation) {
        return;
    }
    self->agent_starting = FALSE;
    if (self->agent_panel == NULL) {
        return;
    }
    if (!ok) {
        self->agent_ready = FALSE;
        rh_agent_panel_set_status(self->agent_panel, "not running", FALSE);
        char *message = g_strdup_printf("Agent start failed: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        self->agent_sessions_after_start = FALSE;
        self->agent_loading_session = FALSE;
        agent_clear_pending(self);
        return;
    }
    JsonObject *obj = (result != NULL && JSON_NODE_HOLDS_OBJECT(result))
                          ? json_node_get_object(result) : NULL;
    agent_apply_session_result(self, obj);
    self->agent_ready = TRUE;
    rh_agent_panel_set_status(self->agent_panel, "ready", TRUE);
    if (self->pending_agent_text != NULL) {
        char *text = self->pending_agent_text;
        gboolean attach = self->pending_agent_attach;
        self->pending_agent_text = NULL;
        self->pending_agent_attach = FALSE;
        self->agent_sessions_after_start = FALSE;
        agent_send_prompt_now(self, text, attach);
        g_free(text);
    } else if (self->agent_sessions_after_start) {
        self->agent_sessions_after_start = FALSE;
        show_agent_sessions(self);
    }
}

static void agent_start(RhApp *self) {
    if (self == NULL || self->agent_ready || self->agent_starting ||
        self->agent_panel == NULL) {
        return;
    }
    const char *agent_root = project_root(self);
    if (agent_root == NULL) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Open a project or folder before using the agent",
                                TRUE);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        agent_clear_pending(self);
        return;
    }
    self->agent_starting = TRUE;
    rh_agent_panel_set_status(self->agent_panel, "starting…", FALSE);
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "workspace", agent_root);
    const char *binary = rh_settings_get_opencode_binary(self->settings);
    if (binary != NULL && binary[0] != '\0') {
        json_object_set_string_member(params, "opencode_binary", binary);
    }
    const char *model = rh_settings_get_agent_model(self->settings);
    if (model != NULL && model[0] != '\0') {
        json_object_set_string_member(params, "model", model);
    }
    const char *mode = rh_settings_get_agent_mode(self->settings);
    if (mode != NULL && mode[0] != '\0') {
        json_object_set_string_member(params, "mode", mode);
    }
    agent_call(self, "agent.start", params, on_agent_start_response,
               agent_request_ctx_new(self));
}

static void agent_stop(RhApp *self) {
    if (self == NULL) {
        return;
    }
    gboolean was_active = self->agent_ready || self->agent_starting;
    self->agent_ready = FALSE;
    self->agent_starting = FALSE;
    self->agent_prompt_in_flight = FALSE;
    self->agent_sessions_after_start = FALSE;
    self->agent_sessions_request_in_flight = FALSE;
    self->agent_loading_session = FALSE;
    self->agent_generation++;
    g_clear_pointer(&self->agent_pending_session_id, g_free);
    if (self->agent_session_titles != NULL) {
        g_hash_table_remove_all(self->agent_session_titles);
    }
    agent_clear_pending(self);
    g_clear_pointer(&self->agent_session_id, g_free);
    if (was_active && self->engine != NULL &&
        rh_engine_is_running(self->engine)) {
        JsonObject *params = json_object_new();
        JsonNode *node = json_node_alloc();
        json_node_init_object(node, params);
        json_object_unref(params);
        GError *error = NULL;
        rh_engine_call(self->engine, "agent.stop", node, NULL, NULL, &error);
        g_clear_error(&error);
        json_node_free(node);
    }
    if (self->agent_panel != NULL) {
        rh_agent_panel_set_history_replay(self->agent_panel, FALSE);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        rh_agent_panel_set_status(self->agent_panel, "not started", FALSE);
    }
}

static void on_agent_prompt_started(RhEngine *engine, gboolean ok,
                                    JsonNode *result,
                                    const char *error_message,
                                    gpointer user_data) {
    (void)engine;
    AgentRequestCtx *ctx = user_data;
    RhApp *self = ctx != NULL ? ctx->self : NULL;
    guint generation = ctx != NULL ? ctx->generation : 0;
    g_free(ctx);
    if (self == NULL || generation != self->agent_generation ||
        self->agent_panel == NULL) {
        return;
    }
    if (!ok) {
        self->agent_prompt_in_flight = FALSE;
        char *message = g_strdup_printf("Prompt failed: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        return;
    }
    /* Success: agent.prompt.finished (event) resets the running state. If
     * the event raced ahead of this response it already reset it, so do not
     * force it back to true here. */
    if (result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        (void)result;
    }
}

static const char *mime_for_path(const char *path) {
    const char *dot = path != NULL ? strrchr(path, '.') : NULL;
    if (dot == NULL) {
        return "text/plain";
    }
    if (g_ascii_strcasecmp(dot, ".java") == 0) {
        return "text/x-java-source";
    }
    if (g_ascii_strcasecmp(dot, ".gradle") == 0 ||
        g_ascii_strcasecmp(dot, ".groovy") == 0) {
        return "text/x-groovy";
    }
    if (g_ascii_strcasecmp(dot, ".json") == 0) {
        return "application/json";
    }
    if (g_ascii_strcasecmp(dot, ".xml") == 0) {
        return "application/xml";
    }
    if (g_ascii_strcasecmp(dot, ".md") == 0) {
        return "text/markdown";
    }
    return "text/plain";
}

static void add_agent_context_entry(JsonArray *context, const char *path,
                                    const char *text) {
    if (context == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    JsonObject *item = json_object_new();
    json_object_set_string_member(item, "path", path);
    const char *slash = strrchr(path, '/');
    json_object_set_string_member(item, "name",
                                  slash != NULL ? slash + 1 : path);
    if (text != NULL && text[0] != '\0') {
        json_object_set_string_member(item, "text", text);
        json_object_set_string_member(item, "mime_type", mime_for_path(path));
    }
    json_array_add_object_element(context, item);
}

static void selection_line_range(RhEditor *editor, int start, int end,
                                 int *first_line, int *last_line) {
    int start_line = 0, start_col = 0, end_line = 0, end_col = 0;
    rh_editor_lsp_from_offset(editor, start, &start_line, &start_col);
    rh_editor_lsp_from_offset(editor, end, &end_line, &end_col);
    int last = end_line;
    if (end_col == 0 && end_line > start_line) {
        last = end_line - 1;
    }
    if (last < start_line) {
        last = start_line;
    }
    *first_line = start_line + 1;
    *last_line = last + 1;
}

/* Project-relative path for context metadata, falling back to basename. */
static const char *context_display_path(const RhApp *self, const char *path) {
    const char *root = project_root(self);
    if (root != NULL) {
        size_t len = strlen(root);
        if (g_str_has_prefix(path, root) && path[len] == '/') {
            return path + len + 1;
        }
    }
    return rh_path_basename(path);
}

/* Text block describing an attached selection's source and line range.
 * Returns a new JsonObject owned by the caller/array. */
static JsonObject *selection_header_block(RhApp *self, RhEditor *editor,
                                          const char *path, int start,
                                          int end) {
    int first_line = 1, last_line = 1;
    selection_line_range(editor, start, end, &first_line, &last_line);
    char *header = NULL;
    if (path != NULL && path[0] != '\0') {
        const char *shown = context_display_path(self, path);
        if (first_line == last_line) {
            header = g_strdup_printf("Selected line %d from %s:",
                                     first_line, shown);
        } else {
            header = g_strdup_printf("Selected lines %d-%d from %s:",
                                     first_line, last_line, shown);
        }
    } else if (first_line == last_line) {
        header = g_strdup_printf("Selected line %d:", first_line);
    } else {
        header = g_strdup_printf("Selected lines %d-%d:",
                                 first_line, last_line);
    }
    JsonObject *block = json_object_new();
    json_object_set_string_member(block, "type", "text");
    json_object_set_string_member(block, "text", header);
    g_free(header);
    return block;
}

static void agent_send_prompt_now(RhApp *self, const char *text,
                                  gboolean attach_file) {
    if (self == NULL || self->agent_panel == NULL || !self->agent_ready) {
        if (self->agent_panel != NULL) {
            rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        }
        return;
    }
    if (self->agent_loading_session) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Wait for the session to finish loading",
                                TRUE);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        return;
    }
    rh_agent_panel_set_history_replay(self->agent_panel, FALSE);
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "text", text);
    if (attach_file) {
        RhEditorTab *tab = active_tab(self);
        RhEditor *editor = tab != NULL ? tab->editor : NULL;
        const char *path = editor != NULL ? rh_editor_get_path(editor) : NULL;
        char *selection = editor != NULL
                              ? rh_editor_get_selection_text(editor) : NULL;
        gboolean has_selection = selection != NULL && selection[0] != '\0';
        int sel_start = 0, sel_end = 0;
        gboolean has_range = has_selection &&
            rh_editor_get_selection(editor, &sel_start, &sel_end);
        if (path != NULL && path[0] != '\0') {
            JsonArray *context = json_array_new();
            add_agent_context_entry(context, path, NULL);
            if (has_selection) {
                add_agent_context_entry(context, path, selection);
                if (has_range) {
                    JsonArray *blocks = json_array_new();
                    JsonObject *header = selection_header_block(
                        self, editor, path, sel_start, sel_end);
                    json_array_add_object_element(blocks, header);
                    json_object_set_array_member(params, "blocks", blocks);
                }
            }
            json_object_set_array_member(params, "context", context);
        } else if (has_selection) {
            JsonArray *blocks = json_array_new();
            if (has_range) {
                JsonObject *header = selection_header_block(
                    self, editor, NULL, sel_start, sel_end);
                json_array_add_object_element(blocks, header);
            }
            JsonObject *block = json_object_new();
            json_object_set_string_member(block, "type", "text");
            char *selected = g_strdup_printf("Selected text:\n%s", selection);
            json_object_set_string_member(block, "text", selected);
            g_free(selected);
            json_array_add_object_element(blocks, block);
            json_object_set_array_member(params, "blocks", blocks);
        } else {
            rh_agent_panel_add_note(self->agent_panel,
                                    "No active file or selection was available to attach",
                                    FALSE);
        }
        g_free(selection);
    }
    self->agent_prompt_in_flight = TRUE;
    agent_call(self, "agent.prompt", params, on_agent_prompt_started,
               agent_request_ctx_new(self));
}

static void on_agent_new_session_response(RhEngine *engine, gboolean ok,
                                          JsonNode *result,
                                          const char *error_message,
                                          gpointer user_data) {
    (void)engine;
    RhApp *self = user_data;
    if (self->agent_panel == NULL || !self->agent_ready) {
        return;
    }
    if (!ok) {
        char *message = g_strdup_printf("New session failed: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        return;
    }
    JsonObject *obj = (result != NULL && JSON_NODE_HOLDS_OBJECT(result))
                          ? json_node_get_object(result) : NULL;
    agent_apply_session_result(self, obj);
}

static void on_agent_session_activated(const char *id, gpointer user_data) {
    RhApp *self = user_data;
    if (self == NULL || self->agent_panel == NULL || id == NULL ||
        id[0] == '\0' || !self->agent_ready) {
        return;
    }
    if (self->agent_prompt_in_flight) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Stop the running prompt before switching sessions",
                                TRUE);
        return;
    }
    if (self->agent_loading_session) {
        return;
    }
    const char *title = self->agent_session_titles != NULL
                            ? g_hash_table_lookup(self->agent_session_titles, id)
                            : NULL;
    rh_agent_panel_clear(self->agent_panel);
    rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
    rh_agent_panel_set_session_title(self->agent_panel, title);
    rh_agent_panel_set_history_replay(self->agent_panel, TRUE);
    rh_agent_panel_set_status(self->agent_panel, "loading session…", FALSE);
    self->agent_loading_session = TRUE;
    g_free(self->agent_pending_session_id);
    self->agent_pending_session_id = g_strdup(id);
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "session_id", id);
    agent_call(self, "agent.loadSession", params,
               on_agent_load_session_response, agent_request_ctx_new(self));
}

static void on_agent_list_sessions_response(RhEngine *engine, gboolean ok,
                                            JsonNode *result,
                                            const char *error_message,
                                            gpointer user_data) {
    (void)engine;
    AgentRequestCtx *ctx = user_data;
    RhApp *self = ctx != NULL ? ctx->self : NULL;
    guint generation = ctx != NULL ? ctx->generation : 0;
    g_free(ctx);
    if (self == NULL || generation != self->agent_generation) {
        return;
    }
    self->agent_sessions_request_in_flight = FALSE;
    if (self->agent_panel == NULL) {
        return;
    }
    if (!ok || result == NULL || !JSON_NODE_HOLDS_OBJECT(result)) {
        char *message = g_strdup_printf("Cannot list sessions: %s",
            error_message != NULL ? error_message : "malformed result");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        return;
    }
    JsonObject *obj = json_node_get_object(result);
    JsonNode *sessions_node = json_object_has_member(obj, "sessions")
        ? json_object_get_member(obj, "sessions") : NULL;
    JsonArray *sessions = (sessions_node != NULL &&
                           JSON_NODE_HOLDS_ARRAY(sessions_node))
                              ? json_node_get_array(sessions_node) : NULL;
    if (sessions == NULL || json_array_get_length(sessions) == 0) {
        rh_agent_panel_add_note(self->agent_panel,
                                "No saved sessions for this workspace", FALSE);
        return;
    }
    if (self->agent_session_titles != NULL) {
        g_hash_table_remove_all(self->agent_session_titles);
    }
    RhQuickPickOptions opts = rh_quick_pick_options_default();
    opts.title = "OpenCode Sessions";
    opts.placeholder = "Search sessions";
    opts.empty_text = "No matching sessions";
    opts.width = 640;
    opts.height = 460;
    opts.max_results = 300;
    RhQuickPick *picker = rh_quick_pick_new(self->window, &opts);
    guint n = json_array_get_length(sessions);
    for (guint i = 0; i < n; i++) {
        JsonNode *item = json_array_get_element(sessions, i);
        if (item == NULL || !JSON_NODE_HOLDS_OBJECT(item)) {
            continue;
        }
        JsonObject *session = json_node_get_object(item);
        const char *sid = json_object_get_string_member_with_default(
            session, "sessionId", "");
        if (sid[0] == '\0') {
            continue;
        }
        const char *title = json_object_get_string_member_with_default(
            session, "title", "");
        if (title[0] == '\0') {
            title = "Untitled session";
        }
        const char *updated = json_object_get_string_member_with_default(
            session, "updatedAt", "");
        char *detail = g_strdup_printf("%s%s%s",
            updated[0] != '\0' ? updated : "saved session",
            g_strcmp0(sid, self->agent_session_id) == 0 ? " · current" : "",
            "");
        char *search = g_strdup_printf("%s %s %s", title, updated, sid);
        if (self->agent_session_titles != NULL) {
            g_hash_table_replace(self->agent_session_titles, g_strdup(sid),
                                 g_strdup(title));
        }
        rh_quick_pick_add(picker, sid, title, detail, search);
        g_free(search);
        g_free(detail);
    }
    rh_quick_pick_present(picker, on_agent_session_activated, self,
                          NULL, NULL);
}

static void show_agent_sessions(RhApp *self) {
    if (self == NULL || self->agent_panel == NULL ||
        self->agent_sessions_request_in_flight) {
        return;
    }
    if (!self->agent_ready) {
        if (self->agent_starting) {
            return;
        }
        if (project_root(self) == NULL) {
            rh_agent_panel_add_note(self->agent_panel,
                                    "Open a project or folder before browsing sessions",
                                    TRUE);
            return;
        }
        self->agent_sessions_after_start = TRUE;
        agent_start(self);
        return;
    }
    self->agent_sessions_request_in_flight = TRUE;
    JsonObject *params = json_object_new();
    agent_call(self, "agent.listSessions", params,
               on_agent_list_sessions_response, agent_request_ctx_new(self));
}

static void on_agent_load_session_response(RhEngine *engine, gboolean ok,
                                           JsonNode *result,
                                           const char *error_message,
                                           gpointer user_data) {
    (void)engine;
    AgentRequestCtx *ctx = user_data;
    RhApp *self = ctx != NULL ? ctx->self : NULL;
    guint generation = ctx != NULL ? ctx->generation : 0;
    g_free(ctx);
    if (self == NULL || generation != self->agent_generation) {
        return;
    }
    self->agent_loading_session = FALSE;
    g_clear_pointer(&self->agent_pending_session_id, g_free);
    if (self->agent_panel == NULL) {
        return;
    }
    if (!ok) {
        rh_agent_panel_set_history_replay(self->agent_panel, FALSE);
        rh_agent_panel_set_status(self->agent_panel,
                                  self->agent_ready ? "ready" : "not running",
                                  self->agent_ready);
        char *message = g_strdup_printf("Cannot resume session: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        return;
    }
    JsonObject *obj = (result != NULL && JSON_NODE_HOLDS_OBJECT(result))
                          ? json_node_get_object(result) : NULL;
    agent_apply_session_result(self, obj);
    rh_agent_panel_set_status(self->agent_panel, "ready", TRUE);
}

static void on_agent_panel_sessions(gpointer user_data) {
    show_agent_sessions(user_data);
}

static void on_agent_config_response(RhEngine *engine, gboolean ok,
                                     JsonNode *result,
                                     const char *error_message,
                                     gpointer user_data) {
    (void)engine;
    RhApp *self = user_data;
    if (self->agent_panel == NULL) {
        return;
    }
    if (!ok) {
        char *message = g_strdup_printf("Cannot change agent setting: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
        return;
    }
    JsonObject *obj = (result != NULL && JSON_NODE_HOLDS_OBJECT(result))
                          ? json_node_get_object(result) : NULL;
    agent_apply_session_result(self, obj);
}

static void on_agent_cancel_response(RhEngine *engine, gboolean ok,
                                     JsonNode *result,
                                     const char *error_message,
                                     gpointer user_data) {
    (void)engine;
    (void)result;
    RhApp *self = user_data;
    if (!ok && self->agent_panel != NULL) {
        char *message = g_strdup_printf("Cancel failed: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
    }
}

static void on_agent_permission_response(RhEngine *engine, gboolean ok,
                                         JsonNode *result,
                                         const char *error_message,
                                         gpointer user_data) {
    (void)engine;
    (void)result;
    RhApp *self = user_data;
    if (!ok && self->agent_panel != NULL) {
        char *message = g_strdup_printf("Permission response failed: %s",
            error_message != NULL ? error_message : "unknown error");
        rh_agent_panel_add_note(self->agent_panel, message, TRUE);
        g_free(message);
    }
}

static void on_agent_permission(const char *request_id, const char *option_id,
                                gboolean cancelled, gpointer user_data) {
    RhApp *self = user_data;
    if (!self->agent_ready || request_id == NULL) {
        return;
    }
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "request_id", request_id);
    if (cancelled || option_id == NULL || option_id[0] == '\0') {
        json_object_set_boolean_member(params, "cancelled", TRUE);
    } else {
        json_object_set_string_member(params, "option_id", option_id);
    }
    agent_call(self, "agent.permissionRespond", params,
               on_agent_permission_response, self);
}

static char *pick_auto_approve_option(JsonArray *options) {
    if (options == NULL) {
        return NULL;
    }
    static const char *const preferred[] = {"allow_once", "allow_always"};
    guint n = json_array_get_length(options);
    for (size_t k = 0; k < G_N_ELEMENTS(preferred); k++) {
        for (guint i = 0; i < n; i++) {
            JsonNode *node = json_array_get_element(options, i);
            if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
                continue;
            }
            JsonObject *opt = json_node_get_object(node);
            const char *option_id = json_object_get_string_member_with_default(
                opt, "optionId", "");
            const char *kind = json_object_get_string_member_with_default(
                opt, "kind", "");
            if (option_id[0] != '\0' && g_strcmp0(kind, preferred[k]) == 0) {
                return g_strdup(option_id);
            }
        }
    }
    for (guint i = 0; i < n; i++) {
        JsonNode *node = json_array_get_element(options, i);
        if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            continue;
        }
        JsonObject *opt = json_node_get_object(node);
        const char *option_id = json_object_get_string_member_with_default(
            opt, "optionId", "");
        if (option_id[0] != '\0') {
            return g_strdup(option_id);
        }
    }
    return NULL;
}

static void handle_agent_event(RhApp *self, const char *event, JsonNode *data) {
    JsonObject *obj = (data != NULL && JSON_NODE_HOLDS_OBJECT(data))
                          ? json_node_get_object(data) : NULL;
    if (self->agent_panel == NULL) {
        return;
    }
    if (g_strcmp0(event, "agent.update") == 0 && obj != NULL) {
        const char *sid = json_object_get_string_member_with_default(
            obj, "session_id", "");
        gboolean matches = self->agent_session_id != NULL &&
            sid[0] != '\0' &&
            g_strcmp0(sid, self->agent_session_id) == 0;
        if (!matches && self->agent_loading_session &&
            self->agent_pending_session_id != NULL &&
            sid[0] != '\0') {
            matches = g_strcmp0(sid, self->agent_pending_session_id) == 0;
        }
        if (matches && json_object_has_member(obj, "update")) {
            JsonNode *update_node = json_object_get_member(obj, "update");
            if (JSON_NODE_HOLDS_OBJECT(update_node)) {
                rh_agent_panel_handle_update(self->agent_panel,
                                             json_node_get_object(update_node));
            }
        }
    } else if (g_strcmp0(event, "agent.permission.request") == 0 &&
               obj != NULL) {
        const char *request_id = json_object_get_string_member_with_default(
            obj, "request_id", "");
        if (request_id[0] == '\0') {
            return;
        }
        JsonObject *tool_call = NULL;
        if (json_object_has_member(obj, "tool_call")) {
            JsonNode *node = json_object_get_member(obj, "tool_call");
            if (JSON_NODE_HOLDS_OBJECT(node)) {
                tool_call = json_node_get_object(node);
            }
        }
        JsonArray *options = NULL;
        if (json_object_has_member(obj, "options")) {
            JsonNode *node = json_object_get_member(obj, "options");
            if (JSON_NODE_HOLDS_ARRAY(node)) {
                options = json_node_get_array(node);
            }
        }
        if (rh_settings_get_agent_auto_approve(self->settings)) {
            char *choice = pick_auto_approve_option(options);
            if (choice != NULL) {
                const char *title = tool_call != NULL
                    ? json_object_get_string_member_with_default(
                          tool_call, "title", "") : "";
                char *note = g_strdup_printf("Auto-approved permission: %s",
                    title[0] != '\0' ? title : "agent action");
                rh_agent_panel_add_note(self->agent_panel, note, FALSE);
                g_free(note);
                on_agent_permission(request_id, choice, FALSE, self);
                g_free(choice);
            } else {
                on_agent_permission(request_id, NULL, TRUE, self);
            }
        } else {
            rh_agent_panel_show_permission(self->agent_panel, request_id,
                                           tool_call, options);
        }
    } else if (g_strcmp0(event, "agent.prompt.finished") == 0) {
        self->agent_prompt_in_flight = FALSE;
        rh_agent_panel_prompt_finished(self->agent_panel, obj);
    } else if (g_strcmp0(event, "agent.file.written") == 0 && obj != NULL) {
        const char *path = json_object_get_string_member_with_default(
            obj, "path", "");
        if (path[0] != '\0') {
            RhEditorTab *tab = find_tab_by_path(self, path);
            if (tab != NULL && rh_editor_is_dirty(tab->editor)) {
                char *note = g_strdup_printf(
                    "Agent changed %s, but the open tab has unsaved changes and was not reloaded",
                    rh_path_basename(path));
                rh_agent_panel_add_note(self->agent_panel, note, FALSE);
                g_free(note);
            } else if (tab != NULL) {
                GError *error = NULL;
                if (rh_editor_load_file(tab->editor, path, &error)) {
                    refresh_tab_label(self, tab);
                    if (self->lsp != NULL) {
                        rh_lsp_bridge_document_changed(self->lsp, tab->editor);
                        rh_lsp_bridge_document_saved(self->lsp, tab->editor);
                    }
                }
                g_clear_error(&error);
            }
            const char *root = project_root(self);
            if (root != NULL && rh_fileops_path_within(root, path)) {
                reload_project_tree(self);
            }
        }
    } else if (g_strcmp0(event, "agent.exited") == 0) {
        if (self->agent_ready || self->agent_starting) {
            self->agent_ready = FALSE;
            self->agent_starting = FALSE;
            self->agent_sessions_after_start = FALSE;
            self->agent_sessions_request_in_flight = FALSE;
            self->agent_loading_session = FALSE;
            self->agent_generation++;
            g_clear_pointer(&self->agent_pending_session_id, g_free);
            g_clear_pointer(&self->agent_session_id, g_free);
            rh_agent_panel_set_history_replay(self->agent_panel, FALSE);
            rh_agent_panel_set_status(self->agent_panel, "stopped", FALSE);
            if (self->agent_prompt_in_flight) {
                self->agent_prompt_in_flight = FALSE;
                rh_agent_panel_add_note(self->agent_panel,
                                        "Agent process exited", TRUE);
                rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
            }
        }
    } else if (g_strcmp0(event, "agent.log") == 0 && obj != NULL) {
        int level = (int)json_object_get_int_member_with_default(obj, "level", 3);
        const char *message = json_object_get_string_member_with_default(
            obj, "message", "");
        if (level <= 2 && message[0] != '\0') {
            GString *line = g_string_new("[agent] ");
            g_string_append(line, message);
            append_output(self, line->str);
            g_string_free(line, TRUE);
        }
    }
}

static void on_agent_panel_send(const char *text, gboolean attach_file,
                                gpointer user_data) {
    RhApp *self = user_data;
    if (self->agent_ready) {
        agent_send_prompt_now(self, text, attach_file);
        return;
    }
    if (self->agent_starting) {
        return; /* send is disabled while starting; ignore stray clicks */
    }
    if (project_root(self) == NULL) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Open a project or folder before using the agent",
                                TRUE);
        rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
        return;
    }
    agent_clear_pending(self);
    self->pending_agent_text = g_strdup(text);
    self->pending_agent_attach = attach_file;
    agent_start(self);
}

static void on_agent_panel_cancel(gpointer user_data) {
    RhApp *self = user_data;
    if (!self->agent_ready || self->engine == NULL ||
        !rh_engine_is_running(self->engine)) {
        return;
    }
    JsonObject *params = json_object_new();
    agent_call(self, "agent.cancel", params, on_agent_cancel_response, self);
}

static void on_agent_panel_new_session(gpointer user_data) {
    RhApp *self = user_data;
    if (self->agent_panel == NULL) {
        return;
    }
    if (self->agent_loading_session) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Wait for the session to finish loading", FALSE);
        return;
    }
    if (self->agent_prompt_in_flight) {
        rh_agent_panel_add_note(self->agent_panel,
                                "Stop the running prompt before starting a new chat",
                                TRUE);
        return;
    }
    agent_clear_pending(self);
    rh_agent_panel_clear(self->agent_panel);
    rh_agent_panel_set_prompt_running(self->agent_panel, FALSE);
    if (self->agent_ready) {
        JsonObject *params = json_object_new();
        agent_call(self, "agent.newSession", params,
                   on_agent_new_session_response, self);
    } else if (!self->agent_starting) {
        agent_start(self);
    }
}

static void on_agent_panel_config_changed(const char *config_id,
                                          const char *value,
                                          gpointer user_data) {
    RhApp *self = user_data;
    if (!self->agent_ready || config_id == NULL || value == NULL) {
        return;
    }
    JsonObject *params = json_object_new();
    json_object_set_string_member(params, "config_id", config_id);
    json_object_set_string_member(params, "value", value);
    agent_call(self, "agent.setConfig", params, on_agent_config_response,
               self);
}

static void on_agent_panel_permission(const char *request_id,
                                      const char *option_id, gboolean cancelled,
                                      gpointer user_data) {
    on_agent_permission(request_id, option_id, cancelled, user_data);
}

/* ---- menu / actions setup -------------------------------------------- */

static const char *const MENU_XML =
    "<interface>"
    "  <menu id='menubar'>"
    "    <submenu>"
    "      <attribute name='label'>File</attribute>"
    "      <section>"
    "        <item><attribute name='label'>New Project…</attribute>"
    "          <attribute name='action'>app.new-project</attribute></item>"
    "        <item><attribute name='label'>Import Project…</attribute>"
    "          <attribute name='action'>app.import-project</attribute></item>"
    "        <item><attribute name='label'>Convert Project to Gradle</attribute>"
    "          <attribute name='action'>app.project-convert-gradle</attribute></item>"
    "        <item><attribute name='label'>Open Project…</attribute>"
    "          <attribute name='action'>app.open-project</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Open Workspace…</attribute>"
    "          <attribute name='action'>app.open-workspace</attribute></item>"
    "        <item><attribute name='label'>Switch Workspace…</attribute>"
    "          <attribute name='action'>app.switch-workspace</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Open File…</attribute>"
    "          <attribute name='action'>app.open-file</attribute></item>"
    "        <item><attribute name='label'>Quick Open…</attribute>"
    "          <attribute name='action'>app.quick-open</attribute></item>"
    "        <item><attribute name='label'>New File</attribute>"
    "          <attribute name='action'>app.new-file</attribute></item>"
    "        <item><attribute name='label'>New Java Type…</attribute>"
    "          <attribute name='action'>app.new-java-type</attribute></item>"
    "        <item><attribute name='label'>New Java Package…</attribute>"
    "          <attribute name='action'>app.new-java-package</attribute></item>"
    "        <item><attribute name='label'>New JUnit Test Case…</attribute>"
    "          <attribute name='action'>app.new-junit-test</attribute></item>"
    "        <item><attribute name='label'>New Source Folder…</attribute>"
    "          <attribute name='action'>app.new-source-folder</attribute></item>"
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
    "      <section>"
    "        <item><attribute name='label'>Find…</attribute>"
    "          <attribute name='action'>app.find</attribute></item>"
    "        <item><attribute name='label'>Find and Replace…</attribute>"
    "          <attribute name='action'>app.replace</attribute></item>"
    "        <item><attribute name='label'>Go to Line…</attribute>"
    "          <attribute name='action'>app.goto-line</attribute></item>"
    "        <item><attribute name='label'>Find in Files…</attribute>"
    "          <attribute name='action'>app.find-in-files</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Toggle Comment</attribute>"
    "          <attribute name='action'>app.editor-comment</attribute></item>"
    "        <item><attribute name='label'>Duplicate Line/Selection</attribute>"
    "          <attribute name='action'>app.editor-duplicate</attribute></item>"
    "        <item><attribute name='label'>Move Lines Up</attribute>"
    "          <attribute name='action'>app.editor-move-up</attribute></item>"
    "        <item><attribute name='label'>Move Lines Down</attribute>"
    "          <attribute name='action'>app.editor-move-down</attribute></item>"
    "        <item><attribute name='label'>Add Cursor Above (Column)</attribute>"
    "          <attribute name='action'>app.editor-cursor-above</attribute></item>"
    "        <item><attribute name='label'>Add Cursor Below (Column)</attribute>"
    "          <attribute name='action'>app.editor-cursor-below</attribute></item>"
    "        <item><attribute name='label'>Clear Extra Cursors</attribute>"
    "          <attribute name='action'>app.editor-cursor-clear</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Line Endings: LF</attribute>"
    "          <attribute name='action'>app.editor-eol-lf</attribute></item>"
    "        <item><attribute name='label'>Line Endings: CRLF</attribute>"
    "          <attribute name='action'>app.editor-eol-crlf</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Keyboard Shortcuts…</attribute>"
    "          <attribute name='action'>app.keybindings</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>View</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Command Palette…</attribute>"
    "          <attribute name='action'>app.command-palette</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Toggle Sidebar</attribute>"
    "          <attribute name='action'>app.toggle-sidebar</attribute></item>"
    "        <item><attribute name='label'>Toggle Output Panel</attribute>"
    "          <attribute name='action'>app.toggle-output</attribute></item>"
    "        <item><attribute name='label'>Toggle Terminal</attribute>"
    "          <attribute name='action'>app.terminal</attribute></item>"
    "        <item><attribute name='label'>Toggle Agent Panel</attribute>"
    "          <attribute name='action'>app.toggle-agent</attribute></item>"
    "        <item><attribute name='label'>Markdown Preview</attribute>"
    "          <attribute name='action'>app.preview-markdown</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Problems</attribute>"
    "          <attribute name='action'>app.show-problems</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Settings…</attribute>"
    "          <attribute name='action'>app.settings</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Java</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Show Hover</attribute>"
    "          <attribute name='action'>app.java-hover</attribute></item>"
    "        <item><attribute name='label'>Go to Definition</attribute>"
    "          <attribute name='action'>app.java-definition</attribute></item>"
    "        <item><attribute name='label'>Find References</attribute>"
    "          <attribute name='action'>app.java-references</attribute></item>"
    "        <item><attribute name='label'>Format Document</attribute>"
    "          <attribute name='action'>app.java-format</attribute></item>"
    "        <item><attribute name='label'>Code Completion</attribute>"
    "          <attribute name='action'>app.java-complete</attribute></item>"
    "        <item><attribute name='label'>Rename Symbol</attribute>"
    "          <attribute name='action'>app.java-rename</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Signature Help</attribute>"
    "          <attribute name='action'>app.java-signature</attribute></item>"
    "        <item><attribute name='label'>Code Actions…</attribute>"
    "          <attribute name='action'>app.java-code-actions</attribute></item>"
    "        <item><attribute name='label'>Organize Imports</attribute>"
    "          <attribute name='action'>app.java-organize-imports</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Document Symbols…</attribute>"
    "          <attribute name='action'>app.java-document-symbols</attribute></item>"
    "        <item><attribute name='label'>Workspace Symbols…</attribute>"
    "          <attribute name='action'>app.java-workspace-symbols</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Go to Declaration</attribute>"
    "          <attribute name='action'>app.java-declaration</attribute></item>"
    "        <item><attribute name='label'>Go to Implementation</attribute>"
    "          <attribute name='action'>app.java-implementation</attribute></item>"
    "        <item><attribute name='label'>Go to Type Definition</attribute>"
    "          <attribute name='action'>app.java-type-definition</attribute></item>"
    "        <item><attribute name='label'>Peek Definition</attribute>"
    "          <attribute name='action'>app.java-peek-definition</attribute></item>"
    "        <item><attribute name='label'>Peek References</attribute>"
    "          <attribute name='action'>app.java-peek-references</attribute></item>"
    "        <item><attribute name='label'>Call Hierarchy: Incoming</attribute>"
    "          <attribute name='action'>app.java-call-hierarchy-in</attribute></item>"
    "        <item><attribute name='label'>Call Hierarchy: Outgoing</attribute>"
    "          <attribute name='action'>app.java-call-hierarchy-out</attribute></item>"
    "        <item><attribute name='label'>Type Hierarchy: Supertypes</attribute>"
    "          <attribute name='action'>app.java-type-hierarchy-super</attribute></item>"
    "        <item><attribute name='label'>Type Hierarchy: Subtypes</attribute>"
    "          <attribute name='action'>app.java-type-hierarchy-sub</attribute></item>"
    "        <item><attribute name='label'>Expand Selection</attribute>"
    "          <attribute name='action'>app.java-smart-select</attribute></item>"
    "        <item><attribute name='label'>Highlight Occurrences</attribute>"
    "          <attribute name='action'>app.java-highlight</attribute></item>"
    "        <item><attribute name='label'>Go to Matching Bracket</attribute>"
    "          <attribute name='action'>app.java-matching-bracket</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Source Actions…</attribute>"
    "          <attribute name='action'>app.java-source-actions</attribute></item>"
    "        <item><attribute name='label'>Refactor…</attribute>"
    "          <attribute name='action'>app.java-refactor-actions</attribute></item>"
    "        <item><attribute name='label'>Quick Assist / Quick Fix…</attribute>"
    "          <attribute name='action'>app.java-quick-assist</attribute></item>"
    "        <item><attribute name='label'>Surround With…</attribute>"
    "          <attribute name='action'>app.java-surround</attribute></item>"
    "        <item><attribute name='label'>Undo Last Refactoring</attribute>"
    "          <attribute name='action'>app.undo-refactoring</attribute></item>"
    "        <item><attribute name='label'>Format Selection / Line</attribute>"
    "          <attribute name='action'>app.java-format-range</attribute></item>"
    "        <item><attribute name='label'>Toggle Fold at Cursor</attribute>"
    "          <attribute name='action'>app.java-fold-toggle</attribute></item>"
    "        <item><attribute name='label'>Fold All</attribute>"
    "          <attribute name='action'>app.java-fold-all</attribute></item>"
    "        <item><attribute name='label'>Unfold All</attribute>"
    "          <attribute name='action'>app.java-unfold-all</attribute></item>"
    "        <item><attribute name='label'>Compare with Local History…</attribute>"
    "          <attribute name='action'>app.compare-history</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Import Eclipse Formatter Profile…</attribute>"
    "          <attribute name='action'>app.import-formatter-profile</attribute></item>"
    "        <item><attribute name='label'>Java Build Path &amp; Dependencies…</attribute>"
    "          <attribute name='action'>app.java-build-path</attribute></item>"
    "        <item><attribute name='label'>Restart Language Server</attribute>"
    "          <attribute name='action'>app.java-restart</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Navigate</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Open Type…</attribute>"
    "          <attribute name='action'>app.open-type</attribute></item>"
    "        <item><attribute name='label'>Open Resource…</attribute>"
    "          <attribute name='action'>app.open-resource</attribute></item>"
    "      </section>"
    "      <section>"
    "        <item><attribute name='label'>Back</attribute>"
    "          <attribute name='action'>app.nav-back</attribute></item>"
    "        <item><attribute name='label'>Forward</attribute>"
    "          <attribute name='action'>app.nav-forward</attribute></item>"
    "        <item><attribute name='label'>Last Edit Location</attribute>"
    "          <attribute name='action'>app.last-edit</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Gradle</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Sync Project</attribute>"
    "          <attribute name='action'>app.gradle-sync</attribute></item>"
    "        <item><attribute name='label'>Run Task…</attribute>"
    "          <attribute name='action'>app.gradle-run</attribute></item>"
    "        <item><attribute name='label'>Run Task with Arguments…</attribute>"
    "          <attribute name='action'>app.gradle-custom</attribute></item>"
    "        <item><attribute name='label'>Run Last Task</attribute>"
    "          <attribute name='action'>app.gradle-rerun</attribute></item>"
    "        <item><attribute name='label'>Run Configuration…</attribute>"
    "          <attribute name='action'>app.gradle-configs</attribute></item>"
    "        <item><attribute name='label'>Manage Run Configurations…</attribute>"
    "          <attribute name='action'>app.gradle-manage-configs</attribute></item>"
    "        <item><attribute name='label'>Cancel Build</attribute>"
    "          <attribute name='action'>app.gradle-cancel</attribute></item>"
    "      </section>"
    "    </submenu>"
    "    <submenu>"
    "      <attribute name='label'>Run</attribute>"
    "      <section>"
    "        <item><attribute name='label'>Run Java File</attribute>"
    "          <attribute name='action'>app.run-java</attribute></item>"
    "        <item><attribute name='label'>Debug Java File</attribute>"
    "          <attribute name='action'>app.debug-java</attribute></item>"
    "        <item><attribute name='label'>Run Java Configuration…</attribute>"
    "          <attribute name='action'>app.java-run-configs</attribute></item>"
    "        <item><attribute name='label'>Debug Java Configuration…</attribute>"
    "          <attribute name='action'>app.java-debug-configs</attribute></item>"
    "        <item><attribute name='label'>Manage Java Run Configurations…</attribute>"
    "          <attribute name='action'>app.java-manage-configs</attribute></item>"
    "        <item><attribute name='label'>Run Last Launch</attribute>"
    "          <attribute name='action'>app.run-last-launch</attribute></item>"
    "        <item><attribute name='label'>Run JUnit Test at Cursor</attribute>"
    "          <attribute name='action'>app.run-test-at-cursor</attribute></item>"
    "        <item><attribute name='label'>Debug JUnit Test at Cursor</attribute>"
    "          <attribute name='action'>app.debug-test-at-cursor</attribute></item>"
    "        <item><attribute name='label'>Attach Debugger to JVM…</attribute>"
    "          <attribute name='action'>app.debug-attach</attribute></item>"
    "        <item><attribute name='label'>Toggle Breakpoint</attribute>"
    "          <attribute name='action'>app.debug-toggle-breakpoint</attribute></item>"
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
    (void)action;
    RhApp *self = user_data;
    set_sidebar_visible(self, g_variant_get_boolean(value));
}

static void on_toggle_output_change(GSimpleAction *action, GVariant *value,
                                    gpointer user_data) {
    RhApp *self = user_data;
    gboolean visible = g_variant_get_boolean(value);
    gtk_widget_set_visible(self->output_panel, visible);
    g_simple_action_set_state(action, value);
}

static void apply_center_paned_width(RhApp *self);

static void on_toggle_agent_change(GSimpleAction *action, GVariant *value,
                                   gpointer user_data) {
    RhApp *self = user_data;
    gboolean visible = g_variant_get_boolean(value);
    if (self->agent_pane != NULL) {
        gtk_widget_set_visible(self->agent_pane, visible);
    }
    if (visible && self->center_paned != NULL) {
        apply_center_paned_width(self);
    }
    g_simple_action_set_state(action, value);
}

/* ---- UI construction -------------------------------------------------- */

static void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page,
                                    guint page_num, gpointer user_data) {
    (void)notebook;
    (void)page_num;
    RhApp *self = user_data;
    app_dismiss_editor_popups(self);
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
    refresh_editor_panels(self);
    update_window_title(self);
}

static void on_project_open(const char *path, gpointer user_data) {
    open_file(user_data, path);
}

/* ---- workspace tree file management ---------------------------------- */

static void reload_project_tree(RhApp *self) {
    const char *tree_root = project_root(self);
    if (self == NULL || tree_root == NULL ||
        self->project_tree == NULL) {
        return;
    }
    RhScanOptions opts = rh_scan_options_default();
    opts.show_hidden = rh_settings_get_show_hidden_files(self->settings);
    GError *error = NULL;
    RhNode *root = rh_workspace_scan(tree_root, &opts, &error);
    if (root == NULL) {
        GString *msg = g_string_new("==> Cannot refresh project tree: ");
        g_string_append(msg, error != NULL ? error->message : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&error);
        return;
    }
    rh_project_tree_set_root_preserve(self->project_tree, root);
}

static gboolean path_matches_or_inside(const char *path, const char *target) {
    if (path == NULL || target == NULL) {
        return FALSE;
    }
    size_t len = strlen(target);
    if (strncmp(path, target, len) != 0) {
        return FALSE;
    }
    return path[len] == '\0' || path[len] == '/';
}

static void update_tabs_after_rename(RhApp *self, const char *old_path,
                                     const char *new_path) {
    size_t old_len = strlen(old_path);
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        const char *path = rh_editor_get_path(tab->editor);
        if (path == NULL || path[0] == '\0' ||
            !path_matches_or_inside(path, old_path)) {
            continue;
        }
        char *updated = path[old_len] == '\0'
            ? g_strdup(new_path)
            : g_strdup_printf("%s%s", new_path, path + old_len);
        rh_lsp_bridge_close_document(self->lsp, tab->editor);
        rh_editor_set_path(tab->editor, updated);
        refresh_tab_label(self, tab);
        if (g_str_has_suffix(updated, ".java")) {
            rh_lsp_bridge_open_document(self->lsp, tab->editor);
        }
        g_free(updated);
    }
}

static void close_tabs_under_path(RhApp *self, const char *target) {
    for (gint i = (gint)self->tabs->len - 1; i >= 0; i--) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, (guint)i);
        const char *path = rh_editor_get_path(tab->editor);
        if (path != NULL && path_matches_or_inside(path, target)) {
            destroy_tab(self, tab, TRUE);
        }
    }
}

typedef enum {
    TREE_PROMPT_NEW_FILE,
    TREE_PROMPT_NEW_FOLDER,
    TREE_PROMPT_RENAME,
} TreePromptKind;

typedef struct {
    RhApp *app;
    TreePromptKind kind;
    char *directory;
    char *source_path;
    GtkWindow *window;
    GtkEntry *entry;
    GtkLabel *error_label;
} TreePrompt;

static void tree_prompt_free(gpointer data) {
    TreePrompt *prompt = data;
    if (prompt == NULL) {
        return;
    }
    g_free(prompt->directory);
    g_free(prompt->source_path);
    g_free(prompt);
}

static void set_tree_prompt_error(TreePrompt *prompt, const char *message) {
    gtk_label_set_text(prompt->error_label,
                       message != NULL ? message : "Operation failed");
}

static void on_tree_prompt_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    TreePrompt *prompt = user_data;
    RhApp *self = prompt->app;
    char *name = rh_strdup_trim(
        gtk_editable_get_text(GTK_EDITABLE(prompt->entry)));
    GError *error = NULL;
    if (name == NULL ||
        !rh_fileops_validate_name(name, &error)) {
        set_tree_prompt_error(prompt, error != NULL ? error->message
                                                     : "Invalid name");
        g_clear_error(&error);
        g_free(name);
        gtk_widget_grab_focus(GTK_WIDGET(prompt->entry));
        return;
    }
    char *parent_dir = NULL;
    if (prompt->kind == TREE_PROMPT_RENAME) {
        parent_dir = rh_path_dirname(prompt->source_path);
    } else {
        parent_dir = g_strdup(prompt->directory);
    }
    char *target = g_build_filename(parent_dir, name, NULL);
    g_free(name);
    gboolean ok = FALSE;
    if (prompt->kind == TREE_PROMPT_NEW_FILE) {
        ok = rh_fileops_create_file(target, &error);
    } else if (prompt->kind == TREE_PROMPT_NEW_FOLDER) {
        ok = rh_fileops_create_dir(target, &error);
    } else {
        if (g_strcmp0(prompt->source_path, target) == 0) {
            ok = TRUE;
        } else {
            ok = rh_fileops_rename(prompt->source_path, target, &error);
        }
    }
    if (!ok) {
        set_tree_prompt_error(prompt, error != NULL ? error->message
                                                     : "Operation failed");
        g_clear_error(&error);
        g_free(parent_dir);
        g_free(target);
        return;
    }
    TreePromptKind kind = prompt->kind;
    char *source_copy = g_strdup(prompt->source_path);
    gtk_window_destroy(prompt->window);
    if (kind == TREE_PROMPT_NEW_FILE) {
        reload_project_tree(self);
        rh_project_tree_expand(self->project_tree, parent_dir);
        rh_lsp_bridge_notify_file_changed(self->lsp, target, 1);
        open_file(self, target);
    } else if (kind == TREE_PROMPT_NEW_FOLDER) {
        reload_project_tree(self);
        rh_project_tree_expand(self->project_tree, parent_dir);
        rh_lsp_bridge_notify_file_changed(self->lsp, target, 1);
    } else {
        reload_project_tree(self);
        update_tabs_after_rename(self, source_copy, target);
        rh_project_tree_expand(self->project_tree, parent_dir);
        rh_lsp_bridge_file_renamed(self->lsp, source_copy, target);
    }
    g_free(source_copy);
    g_free(parent_dir);
    g_free(target);
}

static void show_tree_name_prompt(RhApp *self, TreePromptKind kind,
                                  const char *directory,
                                  const char *source_path) {
    const char *root = project_root(self);
    if (root == NULL) {
        append_output(self, "==> Open a project or folder before editing files");
        return;
    }
    const char *base = kind == TREE_PROMPT_RENAME ? source_path : directory;
    if (base == NULL || !rh_fileops_path_within(root, base)) {
        append_output(self, "==> Refusing to modify a path outside the project");
        return;
    }
    if (kind == TREE_PROMPT_RENAME &&
        g_strcmp0(base, root) == 0) {
        append_output(self, "==> Refusing to rename the project root");
        return;
    }
    TreePrompt *prompt = g_new0(TreePrompt, 1);
    prompt->app = self;
    prompt->kind = kind;
    if (kind == TREE_PROMPT_RENAME) {
        prompt->source_path = g_strdup(source_path);
    } else {
        prompt->directory = g_strdup(directory);
    }
    const char *title = kind == TREE_PROMPT_NEW_FILE ? "New File"
                        : kind == TREE_PROMPT_NEW_FOLDER ? "New Folder"
                                                        : "Rename";
    const char *button_label = kind == TREE_PROMPT_RENAME ? "Rename" : "Create";
    prompt->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(prompt->window, title);
    gtk_window_set_transient_for(prompt->window, self->window);
    gtk_window_set_modal(prompt->window, TRUE);
    gtk_window_set_default_size(prompt->window, 440, 150);
    g_object_set_data_full(G_OBJECT(prompt->window), "rh-tree-prompt", prompt,
                           tree_prompt_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *label = gtk_label_new(kind == TREE_PROMPT_RENAME
                                         ? "New name" : "Name");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_box_append(GTK_BOX(box), label);
    prompt->entry = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(prompt->entry), TRUE);
    if (kind == TREE_PROMPT_RENAME) {
        gtk_editable_set_text(GTK_EDITABLE(prompt->entry),
                              rh_path_basename(source_path));
    } else if (kind == TREE_PROMPT_NEW_FILE) {
        gtk_entry_set_placeholder_text(prompt->entry, "e.g. Main.java");
    } else {
        gtk_entry_set_placeholder_text(prompt->entry, "e.g. components");
    }
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(prompt->entry));
    prompt->error_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(prompt->error_label, 0.0f);
    gtk_label_set_wrap(prompt->error_label, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(prompt->error_label),
                             "rh-dialog-error");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(prompt->error_label));
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             prompt->window);
    GtkWidget *confirm = gtk_button_new_with_label(button_label);
    gtk_widget_add_css_class(confirm, "suggested-action");
    g_signal_connect(confirm, "clicked", G_CALLBACK(on_tree_prompt_submit),
                     prompt);
    g_signal_connect(prompt->entry, "activate",
                     G_CALLBACK(on_tree_prompt_submit), prompt);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), confirm);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(prompt->window, box);
    gtk_window_present(prompt->window);
    gtk_widget_grab_focus(GTK_WIDGET(prompt->entry));
}

static void on_tree_new_file(const char *dir_path, gboolean is_dir,
                             gpointer user_data) {
    (void)is_dir;
    show_tree_name_prompt(user_data, TREE_PROMPT_NEW_FILE, dir_path, NULL);
}

static void on_tree_new_folder(const char *dir_path, gboolean is_dir,
                               gpointer user_data) {
    (void)is_dir;
    show_tree_name_prompt(user_data, TREE_PROMPT_NEW_FOLDER, dir_path, NULL);
}

static void on_tree_rename(const char *path, gboolean is_dir,
                           gpointer user_data) {
    (void)is_dir;
    show_tree_name_prompt(user_data, TREE_PROMPT_RENAME, NULL, path);
}

typedef struct {
    RhApp *app;
    char *path;
    gboolean is_dir;
} TreeDeleteContext;

static void on_tree_delete_confirm(GObject *source, GAsyncResult *result,
                                   gpointer user_data) {
    TreeDeleteContext *ctx = user_data;
    RhApp *self = ctx->app;
    GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                result, &error);
    g_clear_error(&error);
    if (choice != 1) {
        g_free(ctx->path);
        g_free(ctx);
        return;
    }
    char *path = g_strdup(ctx->path);
    gboolean is_dir = ctx->is_dir;
    g_free(ctx->path);
    g_free(ctx);
    GError *delete_error = NULL;
    if (!rh_fileops_delete(path, &delete_error)) {
        GString *msg = g_string_new("==> Cannot delete ");
        g_string_append(msg, path);
        g_string_append(msg, ": ");
        g_string_append(msg, delete_error != NULL ? delete_error->message
                                                  : "unknown error");
        append_output(self, msg->str);
        g_string_free(msg, TRUE);
        g_clear_error(&delete_error);
        g_free(path);
        return;
    }
    close_tabs_under_path(self, path);
    reload_project_tree(self);
    char *message = g_strdup_printf("==> Deleted %s %s",
                                    is_dir ? "folder" : "file",
                                    rh_path_basename(path));
    append_output(self, message);
    g_free(message);
    g_free(path);
}

static void on_tree_delete(const char *path, gboolean is_dir,
                           gpointer user_data) {
    RhApp *self = user_data;
    const char *root = project_root(self);
    if (root == NULL || path == NULL ||
        !rh_fileops_path_within(root, path)) {
        append_output(self, "==> Refusing to delete a path outside the project");
        return;
    }
    if (g_strcmp0(path, root) == 0) {
        append_output(self, "==> Refusing to delete the project root");
        return;
    }
    int dirty = 0;
    for (guint i = 0; i < self->tabs->len; i++) {
        RhEditorTab *tab = g_ptr_array_index(self->tabs, i);
        const char *tab_path = rh_editor_get_path(tab->editor);
        if (tab_path != NULL && path_matches_or_inside(tab_path, path) &&
            rh_editor_is_dirty(tab->editor)) {
            dirty++;
        }
    }
    char *message = g_strdup_printf("Delete %s %s?",
                                    is_dir ? "folder" : "file",
                                    rh_path_basename(path));
    GString *detail = g_string_new(is_dir
        ? "The folder and all of its contents will be permanently deleted."
        : "The file will be permanently deleted.");
    if (dirty > 0) {
        g_string_append_printf(detail,
                               " %d open tab%s with unsaved changes will be closed.",
                               dirty, dirty == 1 ? "" : "s");
    }
    g_string_append(detail, " This cannot be undone.");
    GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", message);
    gtk_alert_dialog_set_detail(dialog, detail->str);
    const char *buttons[] = {"Cancel", "Delete", NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    TreeDeleteContext *ctx = g_new0(TreeDeleteContext, 1);
    ctx->app = self;
    ctx->path = g_strdup(path);
    ctx->is_dir = is_dir;
    gtk_alert_dialog_choose(dialog, self->window, NULL,
                            on_tree_delete_confirm, ctx);
    g_object_unref(dialog);
    g_free(message);
    g_string_free(detail, TRUE);
}

static void on_tree_refresh(const char *root_path, gboolean is_dir,
                            gpointer user_data) {
    (void)root_path;
    (void)is_dir;
    reload_project_tree(user_data);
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
    self->status_encoding = gtk_label_new("UTF-8 · LF · 12 pt");
    self->status_build = gtk_label_new("Build: idle");
    self->status_java = gtk_label_new("Java 17");
    self->status_tests = gtk_label_new("Tests: idle");
    self->status_progress = gtk_label_new("");
    gtk_widget_set_visible(self->status_progress, FALSE);
    self->status_lsp = gtk_label_new("Java: off");
    self->status_engine = gtk_label_new("Engine: stopped");
    gtk_box_append(GTK_BOX(bar), self->status_workspace);
    gtk_box_append(GTK_BOX(bar), self->status_cursor);
    gtk_box_append(GTK_BOX(bar), self->status_encoding);
    gtk_box_append(GTK_BOX(bar), self->status_build);
    gtk_box_append(GTK_BOX(bar), self->status_java);
    gtk_box_append(GTK_BOX(bar), self->status_tests);
    gtk_box_append(GTK_BOX(bar), self->status_progress);
    gtk_box_append(GTK_BOX(bar), self->status_lsp);
    gtk_box_append(GTK_BOX(bar), self->status_engine);
    return bar;
}

static void on_output_clear_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhApp *self = user_data;
    if (self->output_buffer != NULL) {
        gtk_text_buffer_set_text(self->output_buffer, "", 0);
    }
}

static void on_output_copy_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhApp *self = user_data;
    if (self->output_buffer == NULL || self->output_view == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->output_buffer, &start, &end);
    char *text = gtk_text_buffer_get_text(self->output_buffer, &start, &end,
                                          FALSE);
    GdkClipboard *clipboard = gtk_widget_get_clipboard(self->output_view);
    if (clipboard != NULL && text != NULL) {
        gdk_clipboard_set_text(clipboard, text);
        show_toast(self, "Output copied to clipboard");
    }
    g_free(text);
}

static char *tree_find_java_file(const RhNode *node, const char *basename) {
    if (node == NULL || basename == NULL) {
        return NULL;
    }
    if (rh_node_kind(node) == RH_NODE_DIR) {
        GPtrArray *children = rh_node_children(node);
        for (guint i = 0; children != NULL && i < children->len; i++) {
            char *found = tree_find_java_file(g_ptr_array_index(children, i),
                                              basename);
            if (found != NULL) {
                return found;
            }
        }
        return NULL;
    }
    const char *name = rh_node_name(node);
    if (name != NULL && g_strcmp0(name, basename) == 0) {
        return g_strdup(rh_node_path(node));
    }
    return NULL;
}

static gboolean resolve_stack_location(RhApp *self, const char *text,
                                       char **out_path, int *out_line) {
    GRegex *re = g_regex_new("([A-Za-z0-9_./$-]+\\.java):([0-9]+)", 0, 0,
                             NULL);
    GMatchInfo *mi = NULL;
    gboolean found = FALSE;
    if (g_regex_match(re, text, 0, &mi)) {
        char *path = g_match_info_fetch(mi, 1);
        char *line_s = g_match_info_fetch(mi, 2);
        int line = atoi(line_s);
        g_free(line_s);
        char *candidate = NULL;
        if (path != NULL && g_path_is_absolute(path) &&
            g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            candidate = g_strdup(path);
        } else if (path != NULL) {
            const char *root = project_root(self);
            if (root != NULL) {
                char *joined = g_build_filename(root, path, NULL);
                if (g_file_test(joined, G_FILE_TEST_IS_REGULAR)) {
                    candidate = joined;
                } else {
                    g_free(joined);
                }
            }
        }
        if (candidate == NULL && path != NULL) {
            const char *root = project_root(self);
            const char *base = strrchr(path, '/');
            base = base != NULL ? base + 1 : path;
            if (root != NULL) {
                RhScanOptions opts = rh_scan_options_default();
                opts.show_hidden = FALSE;
                GError *error = NULL;
                RhNode *tree = rh_workspace_scan(root, &opts, &error);
                if (tree != NULL) {
                    candidate = tree_find_java_file(tree, base);
                    rh_workspace_free(tree);
                }
                g_clear_error(&error);
            }
        }
        if (candidate != NULL && line > 0) {
            *out_path = candidate;
            *out_line = line;
            found = TRUE;
        }
        g_free(path);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    return found;
}

static void on_output_clicked(GtkGestureClick *gesture, int n_press,
                              double x, double y, gpointer user_data) {
    (void)n_press;
    RhApp *self = user_data;
    if (self == NULL || self->output_view == NULL ||
        self->output_buffer == NULL) {
        return;
    }
    int bx = 0, by = 0;
    gtk_text_view_window_to_buffer_coords(
        GTK_TEXT_VIEW(self->output_view), GTK_TEXT_WINDOW_WIDGET,
        (int)x, (int)y, &bx, &by);
    GtkTextIter iter;
    if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(self->output_view),
                                            &iter, bx, by)) {
        return;
    }
    GtkTextIter start = iter;
    GtkTextIter end = iter;
    gtk_text_iter_set_line_offset(&start, 0);
    if (!gtk_text_iter_ends_line(&end)) {
        gtk_text_iter_forward_to_line_end(&end);
    }
    char *line = gtk_text_buffer_get_text(self->output_buffer, &start, &end,
                                          FALSE);
    char *path = NULL;
    int line_no = 0;
    if (line != NULL && resolve_stack_location(self, line, &path, &line_no)) {
        open_file(self, path);
        RhEditor *editor = active_editor(self);
        if (editor != NULL) {
            int offset = rh_editor_offset_from_lsp(editor, line_no - 1, 0);
            if (offset >= 0) {
                rh_editor_set_cursor_offset(editor, offset);
            }
            rh_editor_focus(editor);
        }
        show_toast(self, "Opened stack trace location");
        gtk_gesture_set_state(GTK_GESTURE(gesture),
                              GTK_EVENT_SEQUENCE_CLAIMED);
    }
    g_free(path);
    g_free(line);
}

static GtkWidget *build_output_panel(RhApp *self) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_top(toolbar, 2);
    gtk_widget_set_margin_bottom(toolbar, 2);
    gtk_widget_set_margin_start(toolbar, 4);
    gtk_widget_set_margin_end(toolbar, 4);
    GtkWidget *title = gtk_label_new("Output — Gradle / jdtls / engine / tests");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_add_css_class(title, "dim-label");
    GtkWidget *copy_btn = gtk_button_new_with_label("Copy");
    gtk_widget_add_css_class(copy_btn, "rh-find-button");
    g_signal_connect(copy_btn, "clicked",
                     G_CALLBACK(on_output_copy_clicked), self);
    GtkWidget *clear_btn = gtk_button_new_with_label("Clear");
    gtk_widget_add_css_class(clear_btn, "rh-find-button");
    g_signal_connect(clear_btn, "clicked",
                     G_CALLBACK(on_output_clear_clicked), self);
    gtk_box_append(GTK_BOX(toolbar), title);
    gtk_box_append(GTK_BOX(toolbar), copy_btn);
    gtk_box_append(GTK_BOX(toolbar), clear_btn);
    gtk_box_append(GTK_BOX(box), toolbar);
    self->output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(self->output_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(self->output_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(self->output_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(self->output_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(self->output_view, "rh-output");
    self->output_buffer = gtk_text_view_get_buffer(
        GTK_TEXT_VIEW(self->output_view));
    GtkGesture *output_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(output_click),
                                  GDK_BUTTON_PRIMARY);
    g_signal_connect(output_click, "released",
                     G_CALLBACK(on_output_clicked), self);
    gtk_widget_add_controller(self->output_view,
                              GTK_EVENT_CONTROLLER(output_click));
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->output_view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(box), scroll);
    return box;
}

static void on_bottom_switch_page(GtkNotebook *notebook, GtkWidget *page,
                                  guint page_num, gpointer user_data) {
    (void)notebook;
    (void)page_num;
    RhApp *self = user_data;
    if (page == self->terminal_page && self->terminal_panel != NULL) {
        rh_terminal_panel_start(self->terminal_panel);
        rh_terminal_panel_focus(self->terminal_panel);
    } else if (page != self->terminal_page) {
        apply_app_accels(self, FALSE);
    }
}

static GtkWidget *build_bottom_panel(RhApp *self) {
    GtkWidget *notebook = gtk_notebook_new();
    gtk_widget_add_css_class(notebook, "rh-bottom-notebook");
    gtk_notebook_set_show_border(GTK_NOTEBOOK(notebook), FALSE);
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook), FALSE);
    self->bottom_notebook = notebook;
    GtkWidget *output_page = build_output_panel(self);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), output_page,
                             gtk_label_new("Output"));
    self->terminal_panel = rh_terminal_panel_new(self->settings);
    rh_terminal_panel_set_focus_callback(self->terminal_panel,
                                         on_terminal_focus_changed, self);
    self->terminal_page = rh_terminal_panel_get_widget(self->terminal_panel);
    gtk_widget_set_vexpand(self->terminal_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), self->terminal_page,
                             gtk_label_new("Terminal"));
    self->debug_panel = rh_debug_panel_new(on_debug_panel_command,
                                           on_debug_panel_eval,
                                           on_debug_panel_frame,
                                           on_debug_panel_remove_bp, self);
    self->debug_page = rh_debug_panel_get_widget(self->debug_panel);
    gtk_widget_set_vexpand(self->debug_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), self->debug_page,
                             gtk_label_new("Debug"));
    g_signal_connect(notebook, "switch-page",
                     G_CALLBACK(on_bottom_switch_page), self);
    self->output_panel = notebook;
    return notebook;
}

static void apply_center_paned_width(RhApp *self) {
    if (self == NULL || self->center_paned == NULL) {
        return;
    }
    int width = gtk_widget_get_width(self->center_paned);
    if (width <= 0) {
        return;
    }
    int target = width - 900;
    if (target < 250) {
        target = 250;
    }
    if (target > 360) {
        target = 360;
    }
    if (target > width - 160) {
        target = MAX(80, width - 160);
    }
    self->agent_pane_width = target;
    gtk_paned_set_position(GTK_PANED(self->center_paned), width - target);
}

static void on_center_paned_width(GObject *object, GParamSpec *pspec,
                                  gpointer user_data) {
    (void)object;
    (void)pspec;
    RhApp *self = user_data;
    apply_center_paned_width(self);
}

static void on_project_filter_changed(GtkEditable *editable,
                                      gpointer user_data) {
    RhApp *self = user_data;
    if (self != NULL && self->project_tree != NULL) {
        rh_project_tree_set_filter(self->project_tree,
                                   gtk_editable_get_text(editable));
    }
}

static GtkWidget *build_main_content(RhApp *self) {
    self->main_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);

    /* Sidebar: Files / Search / Problems pages in one notebook. */
    RhProjectTreeCallbacks tree_callbacks = {
        .on_open = on_project_open,
        .on_new_file = on_tree_new_file,
        .on_new_folder = on_tree_new_folder,
        .on_rename = on_tree_rename,
        .on_delete = on_tree_delete,
        .on_refresh = on_tree_refresh,
        .on_run_tests = on_tree_run_tests,
        .on_convert_gradle = on_tree_convert_gradle,
    };
    self->project_tree = rh_project_tree_new(&tree_callbacks, self);
    GtkWidget *sidebar_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(sidebar_box, 270, -1);
    self->project_selector = rh_project_selector_new(on_project_selected, self);
    gtk_box_append(GTK_BOX(sidebar_box),
                   rh_project_selector_get_widget(self->project_selector));
    self->sidebar_notebook = gtk_notebook_new();
    gtk_widget_add_css_class(self->sidebar_notebook, "rh-sidebar-notebook");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(self->sidebar_notebook), FALSE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(self->sidebar_notebook), FALSE);
    GtkWidget *files_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(files_page, TRUE);
    GtkWidget *file_filter = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(file_filter),
                                          "Filter files\xE2\x80\xA6");
    gtk_widget_set_margin_top(file_filter, 3);
    gtk_widget_set_margin_bottom(file_filter, 3);
    gtk_widget_set_margin_start(file_filter, 5);
    gtk_widget_set_margin_end(file_filter, 5);
    g_signal_connect(file_filter, "changed",
                     G_CALLBACK(on_project_filter_changed), self);
    gtk_box_append(GTK_BOX(files_page), file_filter);
    gtk_box_append(GTK_BOX(files_page),
                   rh_project_tree_get_widget(self->project_tree));
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook), files_page,
                             gtk_label_new("Files"));
    RhSearchPanelCallbacks search_callbacks = {
        .open_match = on_search_open_match,
        .prepare_replace = on_search_prepare_replace,
        .replace_finished = on_search_replace_finished,
    };
    self->search_panel = rh_search_panel_new(&search_callbacks, self);
    GtkWidget *search_page = rh_search_panel_get_widget(self->search_panel);
    gtk_widget_set_vexpand(search_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook), search_page,
                             gtk_label_new("Find"));
    self->problems_panel = rh_problems_panel_new(on_problem_open, self);
    rh_problems_panel_set_quickfix_callback(self->problems_panel,
                                            on_problem_quickfix, self);
    GtkWidget *problems_page = rh_problems_panel_get_widget(
        self->problems_panel);
    gtk_widget_set_vexpand(problems_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook),
                             problems_page, gtk_label_new("Problems"));
    self->outline_panel = rh_outline_panel_new(on_panel_location_open, self);
    GtkWidget *outline_page = rh_outline_panel_get_widget(self->outline_panel);
    gtk_widget_set_vexpand(outline_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook), outline_page,
                             gtk_label_new("Outline"));
    self->tasks_panel = rh_tasks_panel_new(on_panel_location_open,
                                           on_tasks_refresh, self);
    GtkWidget *tasks_page = rh_tasks_panel_get_widget(self->tasks_panel);
    gtk_widget_set_vexpand(tasks_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook), tasks_page,
                             gtk_label_new("Tasks"));
    self->tests_panel = rh_tests_panel_new(on_test_run, on_tests_refresh,
                                           self);
    GtkWidget *tests_page = rh_tests_panel_get_widget(self->tests_panel);
    gtk_widget_set_vexpand(tests_page, TRUE);
    gtk_notebook_append_page(GTK_NOTEBOOK(self->sidebar_notebook), tests_page,
                             gtk_label_new("Tests"));
    gtk_widget_set_vexpand(self->sidebar_notebook, TRUE);
    gtk_box_append(GTK_BOX(sidebar_box), self->sidebar_notebook);
    self->sidebar = sidebar_box;
    gtk_paned_set_start_child(GTK_PANED(self->main_paned), self->sidebar);
    gtk_paned_set_resize_start_child(GTK_PANED(self->main_paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(self->main_paned), FALSE);
    gtk_paned_set_resize_end_child(GTK_PANED(self->main_paned), TRUE);

    /* Right side: editor stack over output panel */
    GtkWidget *right_paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    self->editor_stack = gtk_stack_new();
    gtk_widget_set_vexpand(self->editor_stack, TRUE);
    gtk_widget_set_hexpand(self->editor_stack, TRUE);
    self->empty_label = gtk_label_new(
        "Welcome to ReichIDE\nOpen a folder (Ctrl+O) to get started.");
    gtk_label_set_justify(GTK_LABEL(self->empty_label), GTK_JUSTIFY_CENTER);
    /* Wrap so the empty-state label does not force a wide GtkStack minimum
     * width that would overflow narrow editor panes. */
    gtk_label_set_wrap(GTK_LABEL(self->empty_label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(self->empty_label), 32);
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
                            build_bottom_panel(self));
    gtk_paned_set_resize_end_child(GTK_PANED(right_paned), TRUE);
    gtk_paned_set_shrink_end_child(GTK_PANED(right_paned), FALSE);
    gtk_paned_set_position(GTK_PANED(right_paned), 330);

    /* Center area: editor/output on the left, ACP agent panel on the right. */
    GtkWidget *center_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    self->center_paned = center_paned;
    gtk_paned_set_start_child(GTK_PANED(center_paned), right_paned);
    gtk_paned_set_resize_start_child(GTK_PANED(center_paned), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(center_paned), FALSE);
    RhAgentPanelCallbacks agent_callbacks = {
        .send = on_agent_panel_send,
        .cancel = on_agent_panel_cancel,
        .new_session = on_agent_panel_new_session,
        .sessions = on_agent_panel_sessions,
        .config_changed = on_agent_panel_config_changed,
        .permission = on_agent_panel_permission,
    };
    self->agent_panel = rh_agent_panel_new(&agent_callbacks, self);
    self->agent_pane = rh_agent_panel_get_widget(self->agent_panel);
    gtk_paned_set_end_child(GTK_PANED(center_paned), self->agent_pane);
    gtk_paned_set_resize_end_child(GTK_PANED(center_paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(center_paned), FALSE);
    /* Positioned from the allocated width in on_center_paned_width so the
     * agent panel keeps a fixed right-hand width instead of taking the
     * remaining editor space. */
    g_signal_connect(center_paned, "notify::width",
                     G_CALLBACK(on_center_paned_width), self);

    gtk_paned_set_end_child(GTK_PANED(self->main_paned), center_paned);
    gtk_paned_set_position(GTK_PANED(self->main_paned), 270);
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
        {.name = "open-workspace", .activate = action_open_folder},
        {.name = "open-folder", .activate = action_open_folder},
        {.name = "open-project", .activate = action_open_project},
        {.name = "new-project", .activate = action_new_project},
        {.name = "import-project", .activate = action_import_project},
        {.name = "project-convert-gradle", .activate = action_project_convert_gradle},
        {.name = "switch-workspace", .activate = action_switch_workspace},
        {.name = "open-file", .activate = action_open_file},
        {.name = "quick-open", .activate = action_quick_open},
        {.name = "new-file", .activate = action_new_file},
        {.name = "save", .activate = action_save},
        {.name = "save-as", .activate = action_save_as},
        {.name = "close-tab", .activate = action_close_tab},
        {.name = "undo", .activate = action_undo},
        {.name = "redo", .activate = action_redo},
        {.name = "find", .activate = action_find},
        {.name = "replace", .activate = action_replace},
        {.name = "goto-line", .activate = action_goto_line},
        {.name = "find-in-files", .activate = action_find_in_files},
        {.name = "show-problems", .activate = action_show_problems},
        {.name = "command-palette", .activate = action_command_palette},
        {.name = "editor-comment", .activate = action_editor_comment},
        {.name = "editor-duplicate", .activate = action_editor_duplicate},
        {.name = "editor-move-up", .activate = action_editor_move_up},
        {.name = "editor-move-down", .activate = action_editor_move_down},
        {.name = "editor-cursor-above", .activate = action_editor_cursor_above},
        {.name = "editor-cursor-below", .activate = action_editor_cursor_below},
        {.name = "editor-cursor-clear", .activate = action_editor_cursor_clear},
        {.name = "toggle-sidebar", .activate = NULL,
         .state = "true", .change_state = on_toggle_sidebar_change},
        {.name = "toggle-output", .activate = NULL,
         .state = "true", .change_state = on_toggle_output_change},
        {.name = "toggle-agent", .activate = NULL,
         .state = "true", .change_state = on_toggle_agent_change},
        {.name = "settings", .activate = action_settings},
        {.name = "terminal", .activate = action_terminal},
        {.name = "gradle-sync", .activate = action_gradle_sync},
        {.name = "gradle-run", .activate = action_gradle_run},
        {.name = "gradle-custom", .activate = action_gradle_custom},
        {.name = "gradle-configs", .activate = action_gradle_configs},
        {.name = "gradle-manage-configs", .activate = action_gradle_manage_configs},
        {.name = "gradle-rerun", .activate = action_gradle_rerun},
        {.name = "gradle-cancel", .activate = action_gradle_cancel},
        {.name = "java-hover", .activate = action_java_hover},
        {.name = "java-definition", .activate = action_java_definition},
        {.name = "java-references", .activate = action_java_references},
        {.name = "java-format", .activate = action_java_format},
        {.name = "java-complete", .activate = action_java_complete},
        {.name = "java-rename", .activate = action_java_rename},
        {.name = "java-signature", .activate = action_java_signature},
        {.name = "java-code-actions", .activate = action_java_code_actions},
        {.name = "java-organize-imports", .activate = action_java_organize_imports},
        {.name = "java-document-symbols", .activate = action_java_document_symbols},
        {.name = "java-workspace-symbols", .activate = action_java_workspace_symbols},
        {.name = "java-restart", .activate = action_java_restart},
        {.name = "java-declaration", .activate = action_java_declaration},
        {.name = "java-implementation", .activate = action_java_implementation},
        {.name = "java-type-definition", .activate = action_java_type_definition},
        {.name = "java-smart-select", .activate = action_java_smart_select},
        {.name = "java-highlight", .activate = action_java_highlight},
        {.name = "java-matching-bracket", .activate = action_java_matching_bracket},
        {.name = "java-peek-definition", .activate = action_java_peek_definition},
        {.name = "java-peek-references", .activate = action_java_peek_references},
        {.name = "java-call-hierarchy-in", .activate = action_java_call_hierarchy_in},
        {.name = "java-call-hierarchy-out", .activate = action_java_call_hierarchy_out},
        {.name = "java-type-hierarchy-super", .activate = action_java_type_hierarchy_super},
        {.name = "java-type-hierarchy-sub", .activate = action_java_type_hierarchy_sub},
        {.name = "java-format-range", .activate = action_java_format_range},
        {.name = "java-source-actions", .activate = action_java_source_actions},
        {.name = "java-refactor-actions", .activate = action_java_refactor_actions},
        {.name = "java-quick-assist", .activate = action_java_quick_assist},
        {.name = "java-surround", .activate = action_java_surround},
        {.name = "java-fold-toggle", .activate = action_java_fold_toggle},
        {.name = "java-fold-all", .activate = action_java_fold_all},
        {.name = "java-unfold-all", .activate = action_java_unfold_all},
        {.name = "editor-trim-whitespace", .activate = action_trim_whitespace},
        {.name = "editor-cleanup", .activate = action_cleanup_document},
        {.name = "compare-history", .activate = action_compare_history},
        {.name = "open-type", .activate = action_open_type},
        {.name = "open-resource", .activate = action_open_resource},
        {.name = "nav-back", .activate = action_nav_back},
        {.name = "nav-forward", .activate = action_nav_forward},
        {.name = "last-edit", .activate = action_last_edit},
        {.name = "debug-toggle-breakpoint", .activate = action_debug_toggle_breakpoint},
        {.name = "run-java", .activate = action_run_java},
        {.name = "debug-java", .activate = action_debug_java},
        {.name = "java-run-configs", .activate = action_java_run_configs},
        {.name = "java-debug-configs", .activate = action_java_debug_configs},
        {.name = "java-manage-configs", .activate = action_java_manage_configs},
        {.name = "run-last-launch", .activate = action_run_last_launch},
        {.name = "run-test-at-cursor", .activate = action_run_test_at_cursor},
        {.name = "debug-test-at-cursor", .activate = action_debug_test_at_cursor},
        {.name = "debug-attach", .activate = action_debug_attach},
        {.name = "new-java-type", .activate = action_new_java_type},
        {.name = "new-java-package", .activate = action_new_java_package},
        {.name = "new-junit-test", .activate = action_new_junit_test},
        {.name = "new-source-folder", .activate = action_new_source_folder},
        {.name = "java-build-path", .activate = action_java_build_path},
        {.name = "import-formatter-profile", .activate = action_import_formatter_profile},
        {.name = "editor-zoom-in", .activate = action_editor_zoom_in},
        {.name = "editor-zoom-out", .activate = action_editor_zoom_out},
        {.name = "editor-zoom-reset", .activate = action_editor_zoom_reset},
        {.name = "keybindings", .activate = action_keybindings},
        {.name = "undo-refactoring", .activate = action_undo_refactoring},
        {.name = "preview-markdown", .activate = action_preview_markdown},
        {.name = "editor-eol-lf", .activate = action_eol_lf},
        {.name = "editor-eol-crlf", .activate = action_eol_crlf},
        {.name = "quit", .activate = action_quit},
        {.name = "about", .activate = action_about},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(application), actions,
                                    G_N_ELEMENTS(actions), self);
    apply_app_accels(self, FALSE);
}

static void apply_center_paned_width(RhApp *self);

static gboolean on_window_maximize_timeout(gpointer user_data) {
    RhApp *self = user_data;
    self->maximize_timeout = 0;
    if (self == NULL || !self->maximize_on_map || self->window == NULL ||
        !GTK_IS_WINDOW(self->window)) {
        return G_SOURCE_REMOVE;
    }
    self->maximize_on_map = FALSE;
    gtk_window_maximize(self->window);
    return G_SOURCE_REMOVE;
}

static void on_window_map(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhApp *self = user_data;
    if (self == NULL || !self->maximize_on_map ||
        self->maximize_timeout != 0) {
        return;
    }
    /* Give the compositor a beat to map the surface before asking to
     * maximize, so both the initial request and subsequent titlebar button
     * clicks share the same mapped request path. */
    self->maximize_timeout =
        g_timeout_add(150, on_window_maximize_timeout, self);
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
    g_signal_connect(self->window, "map", G_CALLBACK(on_window_map), self);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(root), build_menu_bar());
    gtk_box_append(GTK_BOX(root), build_main_content(self));
    gtk_box_append(GTK_BOX(root), build_status_bar(self));
    GtkWidget *overlay = gtk_overlay_new();
    self->window_overlay = overlay;
    gtk_overlay_set_child(GTK_OVERLAY(overlay), root);
    self->toast_revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(self->toast_revealer),
                                     GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_widget_set_halign(self->toast_revealer, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(self->toast_revealer, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(self->toast_revealer, 46);
    gtk_widget_add_css_class(self->toast_revealer, "rh-toast");
    self->toast_label = gtk_label_new("");
    gtk_widget_set_margin_top(self->toast_label, 6);
    gtk_widget_set_margin_bottom(self->toast_label, 6);
    gtk_widget_set_margin_start(self->toast_label, 12);
    gtk_widget_set_margin_end(self->toast_label, 12);
    gtk_revealer_set_child(GTK_REVEALER(self->toast_revealer),
                           self->toast_label);
    gtk_widget_set_visible(self->toast_revealer, TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), self->toast_revealer);
    gtk_window_set_child(self->window, overlay);

    update_empty_state(self);
    update_window_title(self);
    update_status(self);

    /* Request maximize after the toplevel is mapped: wlroots compositors may
     * drop an initial pre-map xdg set_maximized request, leaving GTK's own
     * maximized state out of sync with the configure state (which then makes
     * the titlebar maximize button do nothing). */
    self->maximize_on_map = rh_settings_get_window_maximized(self->settings);

    /* Explicit CLI paths win over session restore/workspace chooser so a
     * single launch does not start jdtls for the previous workspace and
     * immediately restart it for the new one. Smoke mode only constructs/
     * tears down the UI: never auto-start the language server or Gradle just
     * to exit 900 ms later. */
    gboolean had_cli = self->initial_paths->len > 0;
    gboolean show_launcher = !self->smoke && !had_cli &&
                             rh_settings_get_show_startup_launcher(
                                 self->settings);
    const char *last = rh_settings_get_last_workspace(self->settings);
    if (!self->smoke && !had_cli && !show_launcher &&
        rh_settings_get_restore_session(self->settings) && last != NULL &&
        last[0] != '\0' && g_file_test(last, G_FILE_TEST_IS_DIR)) {
        open_workspace_project(self, last, NULL, FALSE);
        restore_session_tabs(self);
    }
    for (guint i = 0; i < self->initial_paths->len; i++) {
        const char *path = g_ptr_array_index(self->initial_paths, i);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            open_workspace_project(self, path, NULL, TRUE);
        } else if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            if (self->workspace == NULL) {
                char *abs = g_canonicalize_filename(path, NULL);
                char *abs_dir = rh_path_dirname(abs);
                open_workspace_project(self, abs_dir, NULL, FALSE);
                g_free(abs);
                g_free(abs_dir);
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
    } else if (show_launcher) {
        /* Let the main window map first so the transient chooser is raised
         * above it even on compositors that center every new toplevel. */
        g_timeout_add(150, on_show_launcher_timeout, self);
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

static void json_node_gfree(gpointer data) {
    if (data != NULL) {
        json_node_free(data);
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
    self->keymap = rh_keymap_new();
    char *keymap_path = rh_keymap_default_path();
    GError *keymap_error = NULL;
    if (!rh_keymap_load(self->keymap, keymap_path, &keymap_error)) {
        g_clear_error(&keymap_error);
    }
    g_free(keymap_path);
    self->tabs = g_ptr_array_new();
    self->run_configs = rh_run_configs_new();
    char *run_configs_path = rh_run_configs_default_path();
    GError *run_configs_error = NULL;
    if (!rh_run_configs_load(self->run_configs, run_configs_path,
                             &run_configs_error)) {
        g_clear_error(&run_configs_error);
    }
    g_free(run_configs_path);
    self->java_runs = rh_java_runs_new();
    char *java_runs_path = rh_java_runs_default_path();
    GError *java_runs_error = NULL;
    if (!rh_java_runs_load(self->java_runs, java_runs_path,
                           &java_runs_error)) {
        g_clear_error(&java_runs_error);
    }
    g_free(java_runs_path);
    self->projects = rh_projects_new();
    self->completion_pending_offset = -1;
    self->completion_selected_index = -1;
    self->completion_docs = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                  g_free, g_free);
    self->diagnostics_by_path = g_hash_table_new_full(
        g_str_hash, g_str_equal, g_free, json_node_gfree);
    self->lsp_progress = g_hash_table_new_full(
        g_str_hash, g_str_equal, g_free, lsp_progress_info_free);
    self->nav_history = g_ptr_array_new_with_free_func(nav_entry_free);
    self->nav_index = -1;
    self->breakpoints = g_ptr_array_new_with_free_func(app_breakpoint_free);
    self->refactor_undo_stack = g_ptr_array_new_with_free_func(refactor_edit_free);
    self->agent_session_titles = g_hash_table_new_full(
        g_str_hash, g_str_equal, g_free, g_free);
    self->gradle_tasks = g_ptr_array_new_with_free_func(gradle_task_free);
    self->initial_paths = g_ptr_array_new_with_free_func(g_free);
    self->build_log_display = g_string_new(NULL);
    self->build_status_text = g_strdup("Build: idle");
    self->test_status_text = g_strdup("Tests: idle");
    self->engine = rh_engine_new(on_engine_event, self);
    RhLspCallbacks lsp_callbacks = {
        .status = on_lsp_status,
        .log = on_lsp_log,
        .hover = on_lsp_hover,
        .signature = on_lsp_signature,
        .locations = on_lsp_locations,
        .completion = on_lsp_completion,
        .completion_resolved = on_lsp_completion_resolved,
        .symbols = on_lsp_symbols,
        .code_actions = on_lsp_code_actions,
        .diagnostics = on_lsp_diagnostics,
        .inlay_hints = on_lsp_inlay_hints,
        .code_lens = on_lsp_code_lens,
        .code_lens_resolved = on_lsp_code_lens_resolved,
        .folding_ranges = on_lsp_folding_ranges,
        .linked_editing = on_lsp_linked_editing,
        .peek = on_lsp_peek,
        .edit_applied = on_lsp_document_edited,
        .hover_range = on_lsp_hover_range,
        .code_action_resolved = on_lsp_code_action_resolved,
        .client_command = on_lsp_client_command,
        .progress = on_lsp_progress,
        .actionable = on_lsp_actionable,
        .workspace_edit_before = on_workspace_edit_before,
        .workspace_edit_after = on_workspace_edit_after,
    };
    self->lsp = rh_lsp_bridge_new(self->engine, &lsp_callbacks, self);
    return self;
}

void rh_app_free(RhApp *self) {
    if (self == NULL) {
        return;
    }
    if (self->search_panel != NULL) {
        rh_search_panel_free(self->search_panel);
        self->search_panel = NULL;
    }
    if (self->problems_panel != NULL) {
        rh_problems_panel_free(self->problems_panel);
        self->problems_panel = NULL;
    }
    if (self->outline_panel != NULL) {
        rh_outline_panel_free(self->outline_panel);
        self->outline_panel = NULL;
    }
    if (self->tasks_panel != NULL) {
        rh_tasks_panel_free(self->tasks_panel);
        self->tasks_panel = NULL;
    }
    if (self->tests_panel != NULL) {
        rh_tests_panel_free(self->tests_panel);
        self->tests_panel = NULL;
    }
    if (self->debug_panel != NULL) {
        rh_debug_panel_free(self->debug_panel);
        self->debug_panel = NULL;
    }
    if (self->pending_refactor_undo != NULL) {
        refactor_edit_free(self->pending_refactor_undo);
        self->pending_refactor_undo = NULL;
    }
    if (self->refactor_undo_stack != NULL) {
        g_ptr_array_unref(self->refactor_undo_stack);
        self->refactor_undo_stack = NULL;
    }
    if (self->breakpoints != NULL) {
        g_ptr_array_unref(self->breakpoints);
        self->breakpoints = NULL;
    }
    if (self->terminal_panel != NULL) {
        rh_terminal_panel_free(self->terminal_panel);
        self->terminal_panel = NULL;
    }
    if (self->agent_panel != NULL) {
        rh_agent_panel_free(self->agent_panel);
        self->agent_panel = NULL;
    }
    app_cancel_completion_timer(self);
    app_cancel_signature_timer(self);
    if (self->highlight_trigger_source != 0) {
        g_source_remove(self->highlight_trigger_source);
        self->highlight_trigger_source = 0;
    }
    app_clear_completion_result(self);
    if (self->completion_docs != NULL) {
        g_hash_table_destroy(self->completion_docs);
        self->completion_docs = NULL;
    }
    if (self->diagnostics_by_path != NULL) {
        g_hash_table_destroy(self->diagnostics_by_path);
        self->diagnostics_by_path = NULL;
    }
    if (self->lsp_progress != NULL) {
        g_hash_table_destroy(self->lsp_progress);
        self->lsp_progress = NULL;
    }
    g_clear_pointer(&self->lsp_progress_token, g_free);
    if (self->code_lens_result != NULL) {
        json_node_free(self->code_lens_result);
        self->code_lens_result = NULL;
    }
    if (self->code_lens_resolved != NULL) {
        json_array_unref(self->code_lens_resolved);
        self->code_lens_resolved = NULL;
    }
    g_clear_pointer(&self->last_edit_path, g_free);
    if (self->nav_history != NULL) {
        g_ptr_array_unref(self->nav_history);
        self->nav_history = NULL;
    }
    self->completion_pending_editor = NULL;
    g_clear_pointer(&self->agent_session_id, g_free);
    g_clear_pointer(&self->agent_pending_session_id, g_free);
    if (self->agent_session_titles != NULL) {
        g_hash_table_destroy(self->agent_session_titles);
        self->agent_session_titles = NULL;
    }
    agent_clear_pending(self);
    if (self->lsp != NULL) {
        rh_lsp_bridge_free(self->lsp);
        self->lsp = NULL;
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
    if (self->project_selector != NULL) {
        rh_project_selector_free(self->project_selector);
        self->project_selector = NULL;
    }
    if (self->project_tree != NULL) {
        rh_project_tree_free(self->project_tree);
        self->project_tree = NULL;
    }
    if (self->projects != NULL) {
        rh_projects_free(self->projects);
        self->projects = NULL;
    }
    if (self->run_configs != NULL) {
        rh_run_configs_free(self->run_configs);
        self->run_configs = NULL;
    }
    if (self->java_runs != NULL) {
        rh_java_runs_free(self->java_runs);
        self->java_runs = NULL;
    }
    if (self->project_model != NULL) {
        json_node_free(self->project_model);
        self->project_model = NULL;
    }
    g_clear_pointer(&self->last_launch_main, g_free);
    g_clear_pointer(&self->last_launch_args, g_free);
    g_clear_pointer(&self->last_launch_vm_args, g_free);
    g_clear_pointer(&self->last_launch_dir, g_free);
    g_clear_pointer(&self->last_launch_env, g_free);
    rh_settings_free(self->settings);
    if (self->keymap != NULL) {
        rh_keymap_free(self->keymap);
        self->keymap = NULL;
    }
    g_clear_pointer(&self->settings_gradle_error, g_free);
    g_clear_pointer(&self->settings_jdk_error, g_free);
    g_free(self->workspace);
    g_free(self->active_project);
    if (self->gradle_tasks != NULL) {
        g_ptr_array_unref(self->gradle_tasks);
    }
    g_ptr_array_unref(self->initial_paths);
    g_string_free(self->build_log_display, TRUE);
    g_free(self->build_status_text);
    g_free(self->test_status_text);
    if (self->toast_timeout != 0) {
        g_source_remove(self->toast_timeout);
        self->toast_timeout = 0;
    }
    if (self->maximize_timeout != 0) {
        g_source_remove(self->maximize_timeout);
        self->maximize_timeout = 0;
    }
    g_free(self);
}
