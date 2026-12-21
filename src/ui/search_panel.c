/*
 * reichide/ui/search_panel.c — project-wide search & replace sidebar panel.
 *
 * Worker lifetime:
 *  - RhSearchPanel is manually reference counted (GTK owns the widget tree,
 *    not this struct). The app holds one owner reference released by
 *    rh_search_panel_free(); each in-flight GTask holds one more. Completion
 *    callbacks check the root widget pointer because the window may be
 *    destroyed while a scan is running.
 *  - A generation counter invalidates results when the workspace changes
 *    mid-search or while the confirmation dialog is open.
 *  - Only one search/replace task runs at a time; the action buttons are
 *    disabled while busy.
 */
#include "reichide/ui/search_panel.h"

#include "reichide/core/search.h"

#include <string.h>

struct _RhSearchPanel {
    RhSearchPanelCallbacks callbacks;
    gpointer user_data;

    gint ref_count;
    GtkWidget *root;
    GtkWidget *search;
    GtkWidget *replace;
    GtkWidget *summary;
    GtkWidget *list;
    GtkWidget *search_button;
    GtkWidget *replace_button;
    GtkWidget *case_btn;
    GtkWidget *word_btn;
    GtkWidget *regex_btn;
    GtkWidget *hidden_btn;
    GtkWidget *archives_btn;
    GtkWidget *pattern_entry;

    char *workspace;
    RhSearchResult *result;
    guint generation;
    gboolean busy;
};

typedef struct {
    char *root;
    char *query;
    char *replacement;
    char *patterns;
    RhSearchOptions opts;
    guint generation;
} SearchJob;

typedef struct {
    gboolean ok;
    RhSearchResult *result;
    char *error;
} SearchOutcome;

typedef struct {
    gboolean ok;
    RhReplaceStats stats;
    char *error;
} ReplaceOutcome;

typedef struct {
    RhSearchPanel *panel;
    SearchJob *job;
} ReplaceFlow;

static void search_panel_ref(RhSearchPanel *self) {
    g_atomic_int_inc(&self->ref_count);
}

static void search_panel_unref(RhSearchPanel *self);

static void clear_rows(RhSearchPanel *self) {
    if (self->list == NULL) {
        return;
    }
    GtkWidget *child = gtk_widget_get_first_child(self->list);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(self->list), child);
        child = next;
    }
}

static void clear_results(RhSearchPanel *self) {
    clear_rows(self);
    if (self->result != NULL) {
        rh_search_result_free(self->result);
        self->result = NULL;
    }
}

static void update_busy(RhSearchPanel *self) {
    if (self->search_button != NULL) {
        gtk_widget_set_sensitive(self->search_button, !self->busy);
    }
    if (self->replace_button != NULL) {
        gtk_widget_set_sensitive(self->replace_button, !self->busy);
    }
}

static void set_summary(RhSearchPanel *self, const char *text) {
    if (self->summary != NULL) {
        gtk_label_set_text(GTK_LABEL(self->summary),
                           text != NULL ? text : "");
    }
}

static char *relative_path(RhSearchPanel *self, const char *path) {
    if (path == NULL) {
        return g_strdup("");
    }
    if (self->workspace != NULL) {
        gsize len = strlen(self->workspace);
        if (len > 0 && strncmp(path, self->workspace, len) == 0 &&
            path[len] == '/') {
            return g_strdup(path + len + 1);
        }
    }
    return g_strdup(path);
}

static void on_result_activated(GtkListBox *list, GtkListBoxRow *row,
                                gpointer user_data) {
    (void)list;
    RhSearchPanel *self = user_data;
    if (self == NULL || row == NULL || self->result == NULL ||
        self->callbacks.open_match == NULL) {
        return;
    }
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "rh-idx")) - 1;
    if (index < 0 || (guint)index >= rh_search_result_length(self->result)) {
        return;
    }
    const RhSearchMatch *match = rh_search_result_get(self->result,
                                                      (guint)index);
    if (match != NULL) {
        char *open_path = match->entry != NULL
            ? g_strdup_printf("%s!/%s", match->path, match->entry)
            : g_strdup(match->path);
        self->callbacks.open_match(open_path, match->line, match->column,
                                   self->user_data);
        g_free(open_path);
    }
}

static void rebuild_results(RhSearchPanel *self) {
    if (self->list == NULL) {
        return;
    }
    clear_rows(self);
    if (self->result == NULL) {
        return;
    }
    guint count = rh_search_result_length(self->result);
    for (guint i = 0; i < count; i++) {
        const RhSearchMatch *match = rh_search_result_get(self->result, i);
        if (match == NULL) {
            continue;
        }
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        gtk_widget_set_margin_start(box, 6);
        gtk_widget_set_margin_end(box, 6);
        char *relative = relative_path(self, match->path);
        char *location = match->entry != NULL
            ? g_strdup_printf("%s!/%s:%d:%d", relative, match->entry,
                              match->line, match->column)
            : g_strdup_printf("%s:%d:%d", relative, match->line,
                              match->column);
        GtkWidget *loc_label = gtk_label_new(location);
        gtk_label_set_xalign(GTK_LABEL(loc_label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(loc_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_add_css_class(loc_label, "rh-problem-path");
        gtk_widget_set_tooltip_text(loc_label, location);
        g_free(location);
        g_free(relative);
        GtkWidget *preview = gtk_label_new(match->preview != NULL
                                               ? match->preview : "");
        gtk_label_set_xalign(GTK_LABEL(preview), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(preview), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(preview), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(preview), 32);
        gtk_label_set_lines(GTK_LABEL(preview), 2);
        gtk_label_set_ellipsize(GTK_LABEL(preview), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(preview, "rh-problem-message");
        gtk_box_append(GTK_BOX(box), loc_label);
        gtk_box_append(GTK_BOX(box), preview);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-idx", GINT_TO_POINTER((int)i + 1));
        gtk_list_box_append(GTK_LIST_BOX(self->list), row);
    }
}

/* ---- search task ----------------------------------------------------- */

static void search_job_free(gpointer data) {
    SearchJob *job = data;
    if (job == NULL) {
        return;
    }
    g_free(job->root);
    g_free(job->query);
    g_free(job->replacement);
    g_free(job->patterns);
    g_free(job);
}

static void search_outcome_free(gpointer data) {
    SearchOutcome *outcome = data;
    if (outcome == NULL) {
        return;
    }
    if (outcome->result != NULL) {
        rh_search_result_free(outcome->result);
    }
    g_free(outcome->error);
    g_free(outcome);
}

static void replace_outcome_free(gpointer data) {
    ReplaceOutcome *outcome = data;
    if (outcome == NULL) {
        return;
    }
    rh_replace_stats_clear(&outcome->stats);
    g_free(outcome->error);
    g_free(outcome);
}

static SearchJob *search_job_new(RhSearchPanel *self, const char *query,
                                 const char *replacement) {
    SearchJob *job = g_new0(SearchJob, 1);
    job->root = g_strdup(self->workspace);
    job->query = g_strdup(query != NULL ? query : "");
    job->replacement = g_strdup(replacement != NULL ? replacement : "");
    job->opts = rh_search_options_default();
    job->opts.query = job->query;
    job->opts.case_sensitive =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->case_btn));
    job->opts.regex =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->regex_btn));
    job->opts.whole_word = self->word_btn != NULL &&
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->word_btn));
    job->opts.include_hidden =
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->hidden_btn));
    job->opts.include_archives = self->archives_btn != NULL &&
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->archives_btn));
    job->opts.max_results = 0;
    job->opts.max_file_size = 0;
    job->opts.file_patterns = NULL;
    char *patterns = NULL;
    if (self->pattern_entry != NULL) {
        const char *raw = gtk_editable_get_text(GTK_EDITABLE(self->pattern_entry));
        if (raw != NULL && raw[0] != '\0') {
            patterns = g_strdup(raw);
            job->opts.file_patterns = patterns;
        }
    }
    /* Store patterns in the job query suffix? SearchJob has no pattern field;
     * add by extending struct below. */
    job->patterns = patterns;
    return job;
}

static void search_worker(GTask *task, gpointer source_object,
                          gpointer task_data, GCancellable *cancellable) {
    (void)source_object;
    (void)cancellable;
    SearchJob *job = task_data;
    SearchOutcome *outcome = g_new0(SearchOutcome, 1);
    GError *error = NULL;
    RhSearchResult *result = rh_search_run(job->root, &job->opts, &error);
    if (result != NULL) {
        outcome->ok = TRUE;
        outcome->result = result;
    } else {
        outcome->ok = FALSE;
        outcome->error = g_strdup(error != NULL ? error->message
                                                : "Search failed");
        g_clear_error(&error);
    }
    g_task_return_pointer(task, outcome, search_outcome_free);
}

static gboolean job_matches_workspace(RhSearchPanel *self, SearchJob *job) {
    if (job == NULL || self->workspace == NULL || job->root == NULL) {
        return FALSE;
    }
    return strcmp(job->root, self->workspace) == 0;
}

static void on_search_complete(GObject *source, GAsyncResult *result,
                               gpointer user_data) {
    (void)source;
    RhSearchPanel *self = user_data;
    /* GTask callbacks receive the GTask as @result; @source is NULL here. */
    SearchOutcome *outcome = g_task_propagate_pointer(G_TASK(result), NULL);
    SearchJob *job = g_task_get_task_data(G_TASK(result));
    guint generation = job != NULL ? job->generation : 0;
    if (self->root != NULL && generation == self->generation) {
        self->busy = FALSE;
        update_busy(self);
        clear_results(self);
        if (outcome == NULL || !outcome->ok) {
            char *message = g_strdup_printf(
                "Search failed: %s",
                outcome != NULL && outcome->error != NULL ? outcome->error
                                                          : "unknown error");
            set_summary(self, message);
            g_free(message);
        } else {
            self->result = outcome->result;
            outcome->result = NULL;
            rebuild_results(self);
            guint matches = rh_search_result_length(self->result);
            guint files = rh_search_result_files_matched(self->result);
            char summary[160];
            if (matches == 0) {
                g_snprintf(summary, sizeof(summary), "No matches in %u files",
                           rh_search_result_files_scanned(self->result));
            } else if (rh_search_result_truncated(self->result)) {
                g_snprintf(summary, sizeof(summary),
                           "%u+ matches in %u files (truncated)", matches,
                           files);
            } else {
                g_snprintf(summary, sizeof(summary), "%u match%s in %u file%s",
                           matches, matches == 1 ? "" : "es", files,
                           files == 1 ? "" : "s");
            }
            set_summary(self, summary);
        }
    } else if (self->root != NULL) {
        /* Workspace changed while searching: leave its summary untouched. */
        self->busy = FALSE;
        update_busy(self);
    } else {
        self->busy = FALSE;
    }
    if (outcome != NULL) {
        search_outcome_free(outcome);
    }
    search_panel_unref(self);
}

/* Helper to satisfy the stale-result branch without dereferencing a possibly
 * freed job after the task is torn down. */
static void start_search(RhSearchPanel *self) {
    if (self == NULL || self->busy) {
        return;
    }
    if (self->workspace == NULL) {
        set_summary(self, "Open a folder first");
        return;
    }
    const char *query = gtk_editable_get_text(GTK_EDITABLE(self->search));
    if (query == NULL || query[0] == '\0') {
        set_summary(self, "Enter text to search");
        return;
    }
    SearchJob *job = search_job_new(self, query, NULL);
    self->generation++;
    job->generation = self->generation;
    self->busy = TRUE;
    update_busy(self);
    set_summary(self, "Searching…");
    search_panel_ref(self);
    GTask *task = g_task_new(NULL, NULL, on_search_complete, self);
    g_task_set_task_data(task, job, search_job_free);
    g_task_run_in_thread(task, search_worker);
    g_object_unref(task);
}

/* ---- replace task ---------------------------------------------------- */

static void replace_worker(GTask *task, gpointer source_object,
                           gpointer task_data, GCancellable *cancellable) {
    (void)source_object;
    (void)cancellable;
    SearchJob *job = task_data;
    ReplaceOutcome *outcome = g_new0(ReplaceOutcome, 1);
    GError *error = NULL;
    outcome->ok = rh_search_replace(job->root, &job->opts, job->replacement,
                                    &outcome->stats, &error);
    if (!outcome->ok) {
        outcome->error = g_strdup(error != NULL ? error->message
                                                : "Replace failed");
        g_clear_error(&error);
    }
    g_task_return_pointer(task, outcome, replace_outcome_free);
}

static void on_replace_complete(GObject *source, GAsyncResult *result,
                                gpointer user_data) {
    (void)source;
    RhSearchPanel *self = user_data;
    ReplaceOutcome *outcome = g_task_propagate_pointer(G_TASK(result), NULL);
    self->busy = FALSE;
    if (self->root != NULL && outcome != NULL) {
        if (self->callbacks.replace_finished != NULL &&
            outcome->stats.files_changed > 0) {
            self->callbacks.replace_finished(outcome->stats.changed_paths,
                                             outcome->stats.files_changed,
                                             outcome->stats.replacements,
                                             self->user_data);
        }
        if (outcome->ok) {
            char summary[160];
            g_snprintf(summary, sizeof(summary), "Replaced %u match%s in %u file%s",
                       outcome->stats.replacements,
                       outcome->stats.replacements == 1 ? "" : "es",
                       outcome->stats.files_changed,
                       outcome->stats.files_changed == 1 ? "" : "s");
            set_summary(self, summary);
        } else {
            char *message = g_strdup_printf("Replace failed: %s",
                outcome->error != NULL ? outcome->error : "unknown error");
            set_summary(self, message);
            g_free(message);
        }
        clear_results(self);
        update_busy(self);
    } else if (self->root != NULL) {
        set_summary(self, "Replace failed");
        update_busy(self);
    }
    if (outcome != NULL) {
        replace_outcome_free(outcome);
    }
    search_panel_unref(self);
}

static void on_replace_confirmed(GObject *source, GAsyncResult *result,
                                 gpointer user_data) {
    ReplaceFlow *flow = user_data;
    RhSearchPanel *self = flow->panel;
    SearchJob *job = flow->job;
    GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source),
                                                result, &error);
    g_clear_error(&error);
    gboolean still_valid = choice == 1 && self->root != NULL &&
                           self->generation == job->generation &&
                           job_matches_workspace(self, job);
    g_free(flow);
    if (!still_valid) {
        search_job_free(job);
        if (self->root != NULL) {
            self->busy = FALSE;
            update_busy(self);
        } else {
            self->busy = FALSE;
        }
        search_panel_unref(self);
        return;
    }
    set_summary(self, "Replacing…");
    /* Transfer the flow's panel reference to the replace task. */
    GTask *task = g_task_new(NULL, NULL, on_replace_complete, self);
    g_task_set_task_data(task, job, search_job_free);
    g_task_run_in_thread(task, replace_worker);
    g_object_unref(task);
}

static void on_replace_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhSearchPanel *self = user_data;
    if (self->busy) {
        return;
    }
    if (self->workspace == NULL) {
        set_summary(self, "Open a folder first");
        return;
    }
    const char *query = gtk_editable_get_text(GTK_EDITABLE(self->search));
    if (query == NULL || query[0] == '\0') {
        set_summary(self, "Enter text to search");
        return;
    }
    if (self->callbacks.prepare_replace != NULL &&
        !self->callbacks.prepare_replace(self->user_data)) {
        return;
    }
    const char *replacement = gtk_editable_get_text(GTK_EDITABLE(self->replace));
    SearchJob *job = search_job_new(self, query, replacement);
    job->generation = self->generation;
    ReplaceFlow *flow = g_new0(ReplaceFlow, 1);
    search_panel_ref(self);
    flow->panel = self;
    flow->job = job;
    self->busy = TRUE;
    update_busy(self);
    GtkAlertDialog *dialog = gtk_alert_dialog_new(
        "Replace all occurrences in workspace files?");
    gtk_alert_dialog_set_detail(dialog,
        "Matching files are rewritten on disk and clean open editors reload.");
    const char *buttons[] = {"Cancel", "Replace", NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_default_button(dialog, 1);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    GtkRoot *root = gtk_widget_get_root(self->root);
    GtkWindow *parent = GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL;
    gtk_alert_dialog_choose(dialog, parent, NULL, on_replace_confirmed, flow);
    g_object_unref(dialog);
}

static void on_search_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    start_search(user_data);
}

static void on_search_activate(GtkSearchEntry *entry, gpointer user_data) {
    (void)entry;
    start_search(user_data);
}

/* ---- widget lifecycle ------------------------------------------------ */

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhSearchPanel *self = user_data;
    if (self->result != NULL) {
        rh_search_result_free(self->result);
        self->result = NULL;
    }
    self->root = NULL;
    self->search = NULL;
    self->replace = NULL;
    self->summary = NULL;
    self->list = NULL;
    self->search_button = NULL;
    self->replace_button = NULL;
    self->case_btn = NULL;
    self->word_btn = NULL;
    self->regex_btn = NULL;
    self->hidden_btn = NULL;
    self->archives_btn = NULL;
    self->pattern_entry = NULL;
}

static void search_panel_unref(RhSearchPanel *self) {
    if (self == NULL) {
        return;
    }
    if (!g_atomic_int_dec_and_test(&self->ref_count)) {
        return;
    }
    if (self->root != NULL) {
        on_root_destroy(self->root, self);
    }
    if (self->result != NULL) {
        rh_search_result_free(self->result);
    }
    g_free(self->workspace);
    g_free(self);
}

static GtkWidget *make_toggle(const char *label, const char *tooltip) {
    GtkWidget *button = gtk_toggle_button_new_with_label(label);
    gtk_widget_add_css_class(button, "rh-find-button");
    gtk_widget_set_tooltip_text(button, tooltip);
    return button;
}

RhSearchPanel *rh_search_panel_new(const RhSearchPanelCallbacks *callbacks,
                                   gpointer user_data) {
    RhSearchPanel *self = g_new0(RhSearchPanel, 1);
    if (callbacks != NULL) {
        self->callbacks = *callbacks;
    }
    self->user_data = user_data;
    self->ref_count = 1;
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);

    self->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->search),
                                          "Search in files…");
    gtk_widget_set_margin_top(self->search, 6);
    gtk_widget_set_margin_start(self->search, 6);
    gtk_widget_set_margin_end(self->search, 6);
    gtk_box_append(GTK_BOX(self->root), self->search);

    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(options, 6);
    gtk_widget_set_margin_end(options, 6);
    self->case_btn = make_toggle("Aa", "Match case");
    self->word_btn = make_toggle("Word", "Match whole words only");
    self->regex_btn = make_toggle(".*", "Regular expression");
    self->hidden_btn = make_toggle("Hidden", "Include hidden files");
    self->archives_btn = make_toggle("JARs", "Search inside JAR/ZIP archives");
    self->search_button = gtk_button_new_with_label("Search");
    gtk_widget_add_css_class(self->search_button, "suggested-action");
    gtk_widget_add_css_class(self->search_button, "rh-find-button");
    gtk_box_append(GTK_BOX(options), self->case_btn);
    gtk_box_append(GTK_BOX(options), self->word_btn);
    gtk_box_append(GTK_BOX(options), self->regex_btn);
    gtk_box_append(GTK_BOX(options), self->hidden_btn);
    gtk_box_append(GTK_BOX(options), self->archives_btn);
    gtk_box_append(GTK_BOX(options), self->search_button);
    gtk_box_append(GTK_BOX(self->root), options);

    self->replace = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->replace),
                                   "Replace with…");
    gtk_widget_set_margin_start(self->replace, 6);
    gtk_widget_set_margin_end(self->replace, 6);
    gtk_box_append(GTK_BOX(self->root), self->replace);

    self->pattern_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->pattern_entry),
                                   "File patterns (e.g. *.java,*.md)");
    gtk_widget_set_margin_start(self->pattern_entry, 6);
    gtk_widget_set_margin_end(self->pattern_entry, 6);
    gtk_box_append(GTK_BOX(self->root), self->pattern_entry);

    GtkWidget *replace_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(replace_row, 6);
    gtk_widget_set_margin_end(replace_row, 6);
    self->replace_button = gtk_button_new_with_label("Replace All");
    gtk_widget_add_css_class(self->replace_button, "rh-find-button");
    gtk_widget_set_halign(self->replace_button, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(replace_row), self->replace_button);
    gtk_box_append(GTK_BOX(self->root), replace_row);

    self->summary = gtk_label_new("Open a folder to search");
    gtk_label_set_xalign(GTK_LABEL(self->summary), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(self->summary), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(self->summary), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(self->summary), 32);
    gtk_widget_add_css_class(self->summary, "rh-problems-summary");
    gtk_widget_set_margin_top(self->summary, 4);
    gtk_widget_set_margin_start(self->summary, 8);
    gtk_widget_set_margin_end(self->summary, 8);
    gtk_box_append(GTK_BOX(self->root), self->summary);

    self->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->list),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(self->list), TRUE);
    gtk_widget_add_css_class(self->list, "rh-dialog-list");
    g_signal_connect(self->list, "row-activated",
                     G_CALLBACK(on_result_activated), self);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), self->list);
    gtk_box_append(GTK_BOX(self->root), scroll);

    g_signal_connect(self->search, "activate",
                     G_CALLBACK(on_search_activate), self);
    g_signal_connect(self->search_button, "clicked",
                     G_CALLBACK(on_search_clicked), self);
    g_signal_connect(self->replace_button, "clicked",
                     G_CALLBACK(on_replace_clicked), self);
    return self;
}

void rh_search_panel_free(RhSearchPanel *self) {
    search_panel_unref(self);
}

GtkWidget *rh_search_panel_get_widget(RhSearchPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_search_panel_set_workspace(RhSearchPanel *self, const char *root) {
    if (self == NULL) {
        return;
    }
    const char *normalized = (root != NULL && root[0] != '\0') ? root : NULL;
    if (g_strcmp0(self->workspace, normalized) == 0) {
        return;
    }
    g_free(self->workspace);
    self->workspace = g_strdup(normalized);
    self->generation++;
    clear_results(self);
    set_summary(self, normalized != NULL ? "Search in files"
                                         : "Open a folder to search");
}

void rh_search_panel_focus(RhSearchPanel *self) {
    if (self != NULL && self->search != NULL) {
        gtk_widget_grab_focus(self->search);
    }
}
