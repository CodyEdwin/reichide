/*
 * reichide/ui/settings_dialog.c — settings window implementation.
 *
 * Each page is built by a small helper; widgets write into the draft
 * RhSettings only on Apply so the setters' validation/clamping is the single
 * validation path. Path entries have folder chooser buttons using GTK4's
 * asynchronous GtkFileDialog.
 */
#include "reichide/ui/settings_dialog.h"

#include "reichide/core/util.h"
#include "reichide/ui/theme.h"

#include <string.h>

typedef struct {
    GtkWindow *window;
    RhSettings *draft;
    RhSettingsAppliedFunc on_applied;
    gpointer user_data;
    GtkLabel *error_label;

    GtkEntry *font_family;
    GtkSpinButton *font_size;
    GtkCheckButton *restore_session;
    GtkCheckButton *show_hidden;

    GtkSpinButton *tab_width;
    GtkCheckButton *insert_spaces;
    GtkCheckButton *line_numbers;
    GtkCheckButton *current_line;
    GtkCheckButton *word_wrap;
    GtkCheckButton *auto_indent;
    GtkCheckButton *bracket_matching;

    GtkEntry *gradle_home;
    GtkEntry *java_home;
    GtkCheckButton *gradle_offline;
    GtkEntry *jvm_args;

    GtkEntry *opencode_binary;
    GtkCheckButton *agent_enabled;
    GtkCheckButton *agent_auto_approve;
    GtkEntry *agent_model;
    GtkEntry *agent_mode;

    GtkEntry *jdtls_path;
} RhSettingsDialog;

/* ---- small widget builders ------------------------------------------- */

static GtkWidget *page_box(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    return box;
}

static void grid_add(GtkGrid *grid, int row, const char *label_text,
                     GtkWidget *widget) {
    GtkWidget *label = gtk_label_new(label_text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_hexpand(widget, TRUE);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
}

static GtkWidget *make_entry(const char *value) {
    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), value != NULL ? value : "");
    gtk_widget_set_hexpand(entry, TRUE);
    return entry;
}

static GtkWidget *make_check(const char *label, gboolean active) {
    GtkWidget *check = gtk_check_button_new_with_label(label);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), active);
    return check;
}

static GtkWidget *make_spin(int min, int max, int value) {
    GtkWidget *spin = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), value);
    return spin;
}

/* GtkFileDialog folder chooser callback. */
static void on_folder_chosen(GObject *source, GAsyncResult *result,
                             gpointer user_data) {
    GtkEntry *entry = user_data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_select_folder_finish(
        GTK_FILE_DIALOG(source), result, &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL) {
            gtk_editable_set_text(GTK_EDITABLE(entry), path);
            g_free(path);
        }
        g_object_unref(file);
    }
    g_clear_error(&error);
    g_object_unref(entry); /* ref taken when async call started */
}

static void on_browse_clicked(GtkButton *button, gpointer user_data) {
    GtkWindow *parent = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button)));
    GtkEntry *entry = GTK_ENTRY(user_data);
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Choose folder");
    g_object_ref(entry);
    gtk_file_dialog_select_folder(dialog, parent, NULL, on_folder_chosen,
                                  entry);
    g_object_unref(dialog);
}

/* Create an entry plus Browse button; returns the entry via @out_entry. */
static GtkWidget *make_path_row(const char *value, GtkEntry **out_entry) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *entry = make_entry(value);
    gtk_widget_set_hexpand(entry, TRUE);
    GtkWidget *browse = gtk_button_new_with_label("Browse…");
    g_signal_connect(browse, "clicked", G_CALLBACK(on_browse_clicked), entry);
    gtk_box_append(GTK_BOX(box), entry);
    gtk_box_append(GTK_BOX(box), browse);
    *out_entry = GTK_ENTRY(entry);
    return box;
}

static void add_note(GtkWidget *box, const char *text) {
    GtkWidget *note = gtk_label_new(text);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(box), note);
}

static GtkWidget *wrap_grid(GtkWidget *widget) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 9);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_box_append(GTK_BOX(widget), grid);
    return grid;
}

/* ---- pages ------------------------------------------------------------ */

static GtkWidget *build_general_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;
    self->font_family = GTK_ENTRY(make_entry(
        rh_settings_get_font_family(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Editor font family", GTK_WIDGET(self->font_family));
    self->font_size = GTK_SPIN_BUTTON(make_spin(
        8, 32, rh_settings_get_font_size(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Editor font size", GTK_WIDGET(self->font_size));
    self->restore_session = GTK_CHECK_BUTTON(make_check(
        "Reopen the last workspace on startup",
        rh_settings_get_restore_session(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Session", GTK_WIDGET(self->restore_session));
    self->show_hidden = GTK_CHECK_BUTTON(make_check(
        "Show hidden files and folders in the project tree",
        rh_settings_get_show_hidden_files(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Project tree",
             GTK_WIDGET(self->show_hidden));
    add_note(box, "Font family and size apply immediately to every open "
                  "editor. Restore session controls whether the last workspace "
                  "is reopened when ReichIDE starts.");
    return box;
}

static GtkWidget *build_editor_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;
    self->tab_width = GTK_SPIN_BUTTON(make_spin(
        1, 16, rh_settings_get_tab_width(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Tab width (spaces)", GTK_WIDGET(self->tab_width));
    self->insert_spaces = GTK_CHECK_BUTTON(make_check(
        "Insert spaces when pressing Tab",
        rh_settings_get_insert_spaces(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Indentation", GTK_WIDGET(self->insert_spaces));
    self->auto_indent = GTK_CHECK_BUTTON(make_check(
        "Keep indentation on Enter", rh_settings_get_auto_indent(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Auto indent", GTK_WIDGET(self->auto_indent));
    self->line_numbers = GTK_CHECK_BUTTON(make_check(
        "Show line numbers", rh_settings_get_show_line_numbers(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Gutter", GTK_WIDGET(self->line_numbers));
    self->current_line = GTK_CHECK_BUTTON(make_check(
        "Highlight the current line",
        rh_settings_get_highlight_current_line(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Current line",
             GTK_WIDGET(self->current_line));
    self->bracket_matching = GTK_CHECK_BUTTON(make_check(
        "Highlight matching brackets",
        rh_settings_get_bracket_matching(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Brackets", GTK_WIDGET(self->bracket_matching));
    self->word_wrap = GTK_CHECK_BUTTON(make_check(
        "Wrap long lines", rh_settings_get_word_wrap(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Word wrap", GTK_WIDGET(self->word_wrap));
    add_note(box, "Editor preferences apply live to every open tab and to "
                  "files opened afterwards.");
    return box;
}

static GtkWidget *build_gradle_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;
    GtkWidget *gradle_row = make_path_row(
        rh_settings_get_gradle_home(self->draft), &self->gradle_home);
    grid_add(GTK_GRID(grid), row++, "Gradle home",
             gradle_row);
    add_note(box, "Leave Gradle home empty to auto-detect the newest "
                  "installation from $GRADLE_HOME, PATH or "
                  "~/.gradle/wrapper/dists.");
    GtkWidget *java_row = make_path_row(
        rh_settings_get_java_home(self->draft), &self->java_home);
    grid_add(GTK_GRID(grid), row++, "Java home (Gradle JVM)", java_row);
    add_note(box, "Java home selects the JDK Gradle runs on. Empty uses the "
                  "engine's Java runtime.");
    self->gradle_offline = GTK_CHECK_BUTTON(make_check(
        "Run Gradle offline (--offline)",
        rh_settings_get_gradle_offline(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Network", GTK_WIDGET(self->gradle_offline));
    self->jvm_args = GTK_ENTRY(make_entry(
        rh_settings_get_gradle_jvm_args(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Gradle JVM args", GTK_WIDGET(self->jvm_args));
    add_note(box, "JVM arguments are split like shell arguments (quotes "
                  "supported) but never executed through a shell.");
    return box;
}

static GtkWidget *build_agent_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;
    self->opencode_binary = GTK_ENTRY(make_entry(
        rh_settings_get_opencode_binary(self->draft)));
    grid_add(GTK_GRID(grid), row++, "OpenCode binary",
             GTK_WIDGET(self->opencode_binary));
    self->agent_enabled = GTK_CHECK_BUTTON(make_check(
        "Enable the OpenCode agent panel",
        rh_settings_get_agent_enabled(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Agent", GTK_WIDGET(self->agent_enabled));
    self->agent_auto_approve = GTK_CHECK_BUTTON(make_check(
        "Auto-approve permission requests",
        rh_settings_get_agent_auto_approve(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Permissions",
             GTK_WIDGET(self->agent_auto_approve));
    self->agent_model = GTK_ENTRY(make_entry(
        rh_settings_get_agent_model(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Model override", GTK_WIDGET(self->agent_model));
    self->agent_mode = GTK_ENTRY(make_entry(
        rh_settings_get_agent_mode(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Agent/mode", GTK_WIDGET(self->agent_mode));
    add_note(box, "OpenCode is launched as a child process via "
                  "`opencode acp` (Agent Client Protocol) using the system "
                  "installation and existing ~/.config/opencode auth "
                  "configuration; model/mode overrides can be left empty.");
    return box;
}

static GtkWidget *build_jdtls_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    GtkWidget *jdtls_row = make_path_row(
        rh_settings_get_jdtls_path(self->draft), &self->jdtls_path);
    grid_add(GTK_GRID(grid), 0, "jdtls installation", jdtls_row);
    add_note(box, "Path to the Eclipse JDT Language Server directory. Leave "
                  "empty to auto-discover jdtls; indexes and workspace data "
                  "are stored under ~/.cache/reichide/jdtls.");
    return box;
}

/* ---- apply / cancel ---------------------------------------------------- */

static void apply_from_widgets(RhSettingsDialog *self) {
    RhSettings *draft = self->draft;
    rh_settings_set_font_family(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->font_family)));
    rh_settings_set_font_size(draft,
        gtk_spin_button_get_value_as_int(self->font_size));
    rh_settings_set_restore_session(draft,
        gtk_check_button_get_active(self->restore_session));
    rh_settings_set_show_hidden_files(draft,
        gtk_check_button_get_active(self->show_hidden));

    rh_settings_set_tab_width(draft,
        gtk_spin_button_get_value_as_int(self->tab_width));
    rh_settings_set_insert_spaces(draft,
        gtk_check_button_get_active(self->insert_spaces));
    rh_settings_set_show_line_numbers(draft,
        gtk_check_button_get_active(self->line_numbers));
    rh_settings_set_highlight_current_line(draft,
        gtk_check_button_get_active(self->current_line));
    rh_settings_set_word_wrap(draft,
        gtk_check_button_get_active(self->word_wrap));
    rh_settings_set_auto_indent(draft,
        gtk_check_button_get_active(self->auto_indent));
    rh_settings_set_bracket_matching(draft,
        gtk_check_button_get_active(self->bracket_matching));

    rh_settings_set_gradle_home(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->gradle_home)));
    rh_settings_set_java_home(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->java_home)));
    rh_settings_set_gradle_offline(draft,
        gtk_check_button_get_active(self->gradle_offline));
    rh_settings_set_gradle_jvm_args(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->jvm_args)));

    rh_settings_set_opencode_binary(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->opencode_binary)));
    rh_settings_set_agent_enabled(draft,
        gtk_check_button_get_active(self->agent_enabled));
    rh_settings_set_agent_auto_approve(draft,
        gtk_check_button_get_active(self->agent_auto_approve));
    rh_settings_set_agent_model(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->agent_model)));
    rh_settings_set_agent_mode(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->agent_mode)));

    rh_settings_set_jdtls_path(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->jdtls_path)));
}

static void on_apply_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhSettingsDialog *self = user_data;
    apply_from_widgets(self);
    char *path = rh_settings_default_path();
    GError *error = NULL;
    if (!rh_settings_save(self->draft, path, &error)) {
        char *msg = g_strdup_printf("Could not save settings: %s",
                                    error != NULL ? error->message : "unknown error");
        gtk_label_set_text(self->error_label, msg);
        g_free(msg);
        g_clear_error(&error);
        g_free(path);
        return;
    }
    g_free(path);
    if (self->on_applied != NULL) {
        self->on_applied(self->draft, self->user_data);
    }
    gtk_window_destroy(self->window);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    RhSettingsDialog *self = user_data;
    gtk_window_destroy(self->window);
}

/* Free the dialog state when the window is destroyed by any path
 * (Cancel, Apply, window close button). */
static void on_window_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhSettingsDialog *self = user_data;
    rh_settings_free(self->draft);
    g_free(self);
}

/* ---- public API ------------------------------------------------------- */

void rh_settings_dialog_present(GtkWindow *parent, const RhSettings *current,
                                RhSettingsAppliedFunc on_applied,
                                gpointer user_data) {
    RhSettingsDialog *self = g_new0(RhSettingsDialog, 1);
    self->draft = current != NULL ? rh_settings_clone(current)
                                  : rh_settings_new();
    self->on_applied = on_applied;
    self->user_data = user_data;

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window, "ReichIDE Settings");
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 760, 600);
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }
    gtk_widget_add_css_class(GTK_WIDGET(self->window), "rh-app");

    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(header), TRUE);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), self);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), cancel);
    GtkWidget *apply = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect(apply, "clicked", G_CALLBACK(on_apply_clicked), self);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), apply);
    gtk_window_set_titlebar(self->window, header);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(root, TRUE);

    GtkWidget *stack = gtk_stack_new();
    gtk_widget_set_vexpand(stack, TRUE);
    gtk_stack_set_transition_type(GTK_STACK(stack),
                                  GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher),
                                 GTK_STACK(stack));
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), switcher);

    gtk_stack_add_titled(GTK_STACK(stack), build_general_page(self),
                         "general", "General");
    gtk_stack_add_titled(GTK_STACK(stack), build_editor_page(self),
                         "editor", "Editor");
    gtk_stack_add_titled(GTK_STACK(stack), build_gradle_page(self),
                         "gradle", "Gradle");
    gtk_stack_add_titled(GTK_STACK(stack), build_agent_page(self),
                         "agent", "Agent");
    gtk_stack_add_titled(GTK_STACK(stack), build_jdtls_page(self),
                         "jdtls", "Language Server");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "general");
    gtk_box_append(GTK_BOX(root), stack);

    self->error_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(self->error_label, 0.0f);
    gtk_label_set_wrap(self->error_label, TRUE);
    gtk_widget_set_margin_top(GTK_WIDGET(self->error_label), 4);
    gtk_widget_set_margin_bottom(GTK_WIDGET(self->error_label), 6);
    gtk_widget_set_margin_start(GTK_WIDGET(self->error_label), 18);
    gtk_widget_set_margin_end(GTK_WIDGET(self->error_label), 18);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(self->error_label));

    gtk_window_set_child(self->window, root);
    g_signal_connect(self->window, "destroy", G_CALLBACK(on_window_destroy),
                     self);
    gtk_window_present(self->window);
}
