/*
 * reichide/ui/settings_dialog.c — settings window implementation.
 *
 * Each page is built by a small helper; widgets write into the draft
 * RhSettings only on Apply so the setters' validation/clamping is the single
 * validation path. Path entries have folder chooser buttons using the
 * portal-free ui/file_chooser.
 */
#include "reichide/ui/settings_dialog.h"

#include "reichide/core/cleanup.h"
#include "reichide/core/util.h"
#include "reichide/ui/file_chooser.h"
#include "reichide/ui/theme.h"

#include <string.h>

typedef struct {
    char *home;
    char *version;
    char *source;
} GradleChoice;

typedef struct {
    char *home;
    char *version;
    int major;
    gboolean has_compiler;
    gboolean temurin;
    gboolean recommended;
} JdkChoice;

struct _RhSettingsDialog {
    GtkWindow *window;
    RhSettings *draft;
    RhSettingsAppliedFunc on_applied;
    gpointer user_data;
    RhSettingsDialogClosedFunc on_closed;
    gpointer closed_data;
    GtkLabel *error_label;

    GPtrArray *gradle_choices; /* GradleChoice* */
    GPtrArray *jdk_choices;    /* JdkChoice* */
    GtkDropDown *gradle_dropdown;
    GtkDropDown *jdk_dropdown;
    GtkLabel *discovery_status;
    gboolean syncing_choices;

    GtkEntry *font_family;
    GtkSpinButton *font_size;
    GtkCheckButton *restore_session;
    GtkCheckButton *show_hidden;
    GtkCheckButton *show_startup_launcher;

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

    /* Java editing / save actions / jdtls configuration */
    GtkCheckButton *completion_enabled;
    GtkCheckButton *word_completion;
    GtkCheckButton *signature_help;
    GtkCheckButton *inlay_hints;
    GtkCheckButton *code_lens;
    GtkCheckButton *code_folding;
    GtkCheckButton *breadcrumbs;
    GtkCheckButton *guess_arguments;
    GtkSpinButton *hover_delay;
    GtkCheckButton *format_on_save;
    GtkCheckButton *organize_on_save;
    GtkCheckButton *trim_on_save;
    GtkCheckButton *final_newline_on_save;
    GtkCheckButton *cleanup_on_save;
    GtkCheckButton *format_edited;
    GtkDropDown *cleanup_profile;
    GtkEntry *formatter_url;
    GtkEntry *formatter_profile;
    GtkEntry *import_order;
    GtkEntry *java_compliance;
    GtkEntry *project_jdk;
    GtkEntry *javadoc_location;
    GtkCheckButton *annotation_processing;
    GtkCheckButton *null_analysis;
};

static void gradle_choice_free(gpointer data) {
    GradleChoice *choice = data;
    if (choice == NULL) {
        return;
    }
    g_free(choice->home);
    g_free(choice->version);
    g_free(choice->source);
    g_free(choice);
}

static void jdk_choice_free(gpointer data) {
    JdkChoice *choice = data;
    if (choice == NULL) {
        return;
    }
    g_free(choice->home);
    g_free(choice->version);
    g_free(choice);
}

static void rebuild_gradle_dropdown(RhSettingsDialog *self);
static void rebuild_jdk_dropdown(RhSettingsDialog *self);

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

/* Portal-free folder chooser callback; the entry ref keeps the widget alive
 * even if the settings window is torn down while the chooser is open. */
static void on_folder_chosen(const char *path, gpointer user_data) {
    GtkEntry *entry = user_data;
    if (path != NULL) {
        gtk_editable_set_text(GTK_EDITABLE(entry), path);
    }
    g_object_unref(entry);
}

static void on_browse_clicked(GtkButton *button, gpointer user_data) {
    GtkWindow *parent = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button)));
    GtkEntry *entry = GTK_ENTRY(user_data);
    const char *current = gtk_editable_get_text(GTK_EDITABLE(entry));
    char *fallback = NULL;
    const char *initial = current;
    if (initial == NULL || initial[0] == '\0' ||
        !g_file_test(initial, G_FILE_TEST_IS_DIR)) {
        fallback = g_strdup(g_get_home_dir());
        initial = fallback;
    }
    RhFileChooserOptions opts = {
        .title = "Choose folder",
        .mode = RH_FILE_CHOOSER_FOLDER,
        .initial_folder = initial,
    };
    rh_file_chooser_present(parent, &opts, on_folder_chosen,
                            g_object_ref(entry));
    g_free(fallback);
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
    self->show_startup_launcher = GTK_CHECK_BUTTON(make_check(
        "Show the workspace chooser on startup",
        rh_settings_get_show_startup_launcher(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Startup",
             GTK_WIDGET(self->show_startup_launcher));
    add_note(box, "Font family and size apply immediately to every open "
                  "editor. The startup workspace chooser lets you reopen, "
                  "open or create a workspace before editing; when disabled, "
                  "Restore session controls whether the last workspace is "
                  "reopened automatically.");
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

static void rebuild_gradle_dropdown(RhSettingsDialog *self) {
    if (self->gradle_dropdown == NULL) {
        return;
    }
    self->syncing_choices = TRUE;
    const char *current = gtk_editable_get_text(GTK_EDITABLE(self->gradle_home));
    GtkStringList *model = gtk_string_list_new(NULL);
    gtk_string_list_append(model, "Auto-detect (newest installed)");
    guint selected = 0;
    for (guint i = 0; i < self->gradle_choices->len; i++) {
        GradleChoice *choice = g_ptr_array_index(self->gradle_choices, i);
        char *label = g_strdup_printf(
            "Gradle %s [%s]",
            choice->version != NULL && choice->version[0] != '\0'
                ? choice->version : "?",
            choice->source != NULL && choice->source[0] != '\0'
                ? choice->source : "detected");
        gtk_string_list_append(model, label);
        g_free(label);
        if (current[0] != '\0' && g_strcmp0(current, choice->home) == 0) {
            selected = i + 1;
        }
    }
    if (current[0] != '\0' && selected == 0) {
        gtk_string_list_append(model, "Custom path (edit below)");
        selected = self->gradle_choices->len + 1;
    }
    gtk_drop_down_set_model(self->gradle_dropdown, G_LIST_MODEL(model));
    if (selected < g_list_model_get_n_items(G_LIST_MODEL(model))) {
        gtk_drop_down_set_selected(self->gradle_dropdown, selected);
    }
    g_object_unref(model);
    self->syncing_choices = FALSE;
}

static void rebuild_jdk_dropdown(RhSettingsDialog *self) {
    if (self->jdk_dropdown == NULL) {
        return;
    }
    self->syncing_choices = TRUE;
    const char *current = gtk_editable_get_text(GTK_EDITABLE(self->java_home));
    GtkStringList *model = gtk_string_list_new(NULL);
    gtk_string_list_append(model, "Auto (engine runtime)");
    guint selected = 0;
    for (guint i = 0; i < self->jdk_choices->len; i++) {
        JdkChoice *choice = g_ptr_array_index(self->jdk_choices, i);
        char version_buf[32];
        const char *version = choice->version;
        if (version == NULL || version[0] == '\0') {
            g_snprintf(version_buf, sizeof(version_buf), "%d", choice->major);
            version = version_buf;
        }
        char *label = g_strdup_printf(
            "%s %s (%s)%s",
            choice->temurin ? "Temurin" : "Java",
            version,
            choice->has_compiler ? "JDK" : "JRE",
            choice->recommended ? " \xC2\xB7 recommended" : "");
        gtk_string_list_append(model, label);
        g_free(label);
        if (current[0] != '\0' && g_strcmp0(current, choice->home) == 0) {
            selected = i + 1;
        }
    }
    if (current[0] != '\0' && selected == 0) {
        gtk_string_list_append(model, "Custom path (edit below)");
        selected = self->jdk_choices->len + 1;
    }
    gtk_drop_down_set_model(self->jdk_dropdown, G_LIST_MODEL(model));
    if (selected < g_list_model_get_n_items(G_LIST_MODEL(model))) {
        gtk_drop_down_set_selected(self->jdk_dropdown, selected);
    }
    g_object_unref(model);
    self->syncing_choices = FALSE;
}

static void on_gradle_dropdown_selected(GObject *object, GParamSpec *pspec,
                                        gpointer user_data) {
    (void)object;
    (void)pspec;
    RhSettingsDialog *self = user_data;
    if (self->syncing_choices || self->gradle_dropdown == NULL) {
        return;
    }
    guint selected = gtk_drop_down_get_selected(self->gradle_dropdown);
    if (selected == GTK_INVALID_LIST_POSITION) {
        return;
    }
    const char *value = "";
    if (selected >= 1 && selected <= self->gradle_choices->len) {
        GradleChoice *choice =
            g_ptr_array_index(self->gradle_choices, selected - 1);
        value = choice->home != NULL ? choice->home : "";
    } else if (selected > self->gradle_choices->len) {
        return; /* custom path entry: leave typed text untouched */
    }
    self->syncing_choices = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->gradle_home), value);
    self->syncing_choices = FALSE;
}

static void on_jdk_dropdown_selected(GObject *object, GParamSpec *pspec,
                                     gpointer user_data) {
    (void)object;
    (void)pspec;
    RhSettingsDialog *self = user_data;
    if (self->syncing_choices || self->jdk_dropdown == NULL) {
        return;
    }
    guint selected = gtk_drop_down_get_selected(self->jdk_dropdown);
    if (selected == GTK_INVALID_LIST_POSITION) {
        return;
    }
    const char *value = "";
    if (selected >= 1 && selected <= self->jdk_choices->len) {
        JdkChoice *choice = g_ptr_array_index(self->jdk_choices, selected - 1);
        value = choice->home != NULL ? choice->home : "";
    } else if (selected > self->jdk_choices->len) {
        return; /* custom path entry: leave typed text untouched */
    }
    self->syncing_choices = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(self->java_home), value);
    self->syncing_choices = FALSE;
}

static void on_gradle_entry_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    RhSettingsDialog *self = user_data;
    if (!self->syncing_choices) {
        rebuild_gradle_dropdown(self);
    }
}

static void on_jdk_entry_changed(GtkEditable *editable, gpointer user_data) {
    (void)editable;
    RhSettingsDialog *self = user_data;
    if (!self->syncing_choices) {
        rebuild_jdk_dropdown(self);
    }
}

static GtkWidget *build_gradle_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;

    self->gradle_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    gtk_widget_set_hexpand(GTK_WIDGET(self->gradle_dropdown), TRUE);
    gtk_widget_set_tooltip_text(
        GTK_WIDGET(self->gradle_dropdown),
        "Pick a detected Gradle installation; fills Gradle home below");
    g_signal_connect(self->gradle_dropdown, "notify::selected",
                     G_CALLBACK(on_gradle_dropdown_selected), self);
    grid_add(GTK_GRID(grid), row++, "Detected Gradle",
             GTK_WIDGET(self->gradle_dropdown));
    GtkWidget *gradle_row = make_path_row(
        rh_settings_get_gradle_home(self->draft), &self->gradle_home);
    grid_add(GTK_GRID(grid), row++, "Gradle home", gradle_row);
    g_signal_connect(self->gradle_home, "changed",
                     G_CALLBACK(on_gradle_entry_changed), self);
    add_note(box, "Select a detected installation or keep Auto-detect. "
                  "Gradle home can still be typed or browsed; empty uses "
                  "$GRADLE_HOME, PATH or ~/.gradle/wrapper/dists.");

    self->jdk_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    gtk_widget_set_hexpand(GTK_WIDGET(self->jdk_dropdown), TRUE);
    gtk_widget_set_tooltip_text(
        GTK_WIDGET(self->jdk_dropdown),
        "Pick a detected JDK/JRE; fills Java home below");
    g_signal_connect(self->jdk_dropdown, "notify::selected",
                     G_CALLBACK(on_jdk_dropdown_selected), self);
    grid_add(GTK_GRID(grid), row++, "Detected JDK",
             GTK_WIDGET(self->jdk_dropdown));
    GtkWidget *java_row = make_path_row(
        rh_settings_get_java_home(self->draft), &self->java_home);
    grid_add(GTK_GRID(grid), row++, "Java home (Gradle JVM)", java_row);
    g_signal_connect(self->java_home, "changed",
                     G_CALLBACK(on_jdk_entry_changed), self);
    add_note(box, "Java home selects the JDK Gradle runs on. Choose a "
                  "detected runtime or keep Auto to use the engine's Java "
                  "runtime; custom paths can still be typed or browsed.");

    self->discovery_status = GTK_LABEL(gtk_label_new(
        "Detecting installed Gradle distributions and JDKs\xE2\x80\xA6"));
    gtk_label_set_xalign(self->discovery_status, 0.0f);
    gtk_label_set_wrap(self->discovery_status, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(self->discovery_status),
                             "dim-label");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(self->discovery_status));

    self->gradle_offline = GTK_CHECK_BUTTON(make_check(
        "Run Gradle offline (--offline)",
        rh_settings_get_gradle_offline(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Network", GTK_WIDGET(self->gradle_offline));
    self->jvm_args = GTK_ENTRY(make_entry(
        rh_settings_get_gradle_jvm_args(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Gradle JVM args", GTK_WIDGET(self->jvm_args));
    add_note(box, "JVM arguments are split like shell arguments (quotes "
                  "supported) but never executed through a shell.");

    rebuild_gradle_dropdown(self);
    rebuild_jdk_dropdown(self);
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

static GtkWidget *build_java_page(RhSettingsDialog *self) {
    GtkWidget *box = page_box();
    GtkWidget *grid = wrap_grid(box);
    int row = 0;
    self->completion_enabled = GTK_CHECK_BUTTON(make_check(
        "Enable code completion", rh_settings_get_completion_enabled(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Completion",
             GTK_WIDGET(self->completion_enabled));
    self->word_completion = GTK_CHECK_BUTTON(make_check(
        "Word completion from open editors (fallback)",
        rh_settings_get_word_completion(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Word completion",
             GTK_WIDGET(self->word_completion));
    self->guess_arguments = GTK_CHECK_BUTTON(make_check(
        "Guess method arguments in completion",
        rh_settings_get_guess_arguments(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Guess arguments",
             GTK_WIDGET(self->guess_arguments));
    self->signature_help = GTK_CHECK_BUTTON(make_check(
        "Show signature help while typing arguments",
        rh_settings_get_signature_help(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Signature help",
             GTK_WIDGET(self->signature_help));
    self->hover_delay = GTK_SPIN_BUTTON(make_spin(
        0, 2000, rh_settings_get_hover_delay_ms(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Hover delay (ms)",
             GTK_WIDGET(self->hover_delay));
    self->inlay_hints = GTK_CHECK_BUTTON(make_check(
        "Show inlay hints (parameter names)",
        rh_settings_get_inlay_hints(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Inlay hints",
             GTK_WIDGET(self->inlay_hints));
    self->code_lens = GTK_CHECK_BUTTON(make_check(
        "Show code lenses (references/implementations)",
        rh_settings_get_code_lens(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Code lens", GTK_WIDGET(self->code_lens));
    self->code_folding = GTK_CHECK_BUTTON(make_check(
        "Enable code folding gutter markers",
        rh_settings_get_code_folding(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Folding", GTK_WIDGET(self->code_folding));
    self->breadcrumbs = GTK_CHECK_BUTTON(make_check(
        "Show breadcrumb bar above Java editors",
        rh_settings_get_breadcrumbs(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Breadcrumbs",
             GTK_WIDGET(self->breadcrumbs));

    self->format_on_save = GTK_CHECK_BUTTON(make_check(
        "Format Java source on save", rh_settings_get_format_on_save(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Format on save",
             GTK_WIDGET(self->format_on_save));
    self->organize_on_save = GTK_CHECK_BUTTON(make_check(
        "Organize imports on save",
        rh_settings_get_organize_imports_on_save(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Organize on save",
             GTK_WIDGET(self->organize_on_save));
    self->trim_on_save = GTK_CHECK_BUTTON(make_check(
        "Trim trailing whitespace on save",
        rh_settings_get_trim_whitespace_on_save(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Trim whitespace",
             GTK_WIDGET(self->trim_on_save));
    self->final_newline_on_save = GTK_CHECK_BUTTON(make_check(
        "Ensure final newline on save",
        rh_settings_get_final_newline_on_save(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Final newline",
             GTK_WIDGET(self->final_newline_on_save));
    self->cleanup_on_save = GTK_CHECK_BUTTON(make_check(
        "Clean Up on save (whitespace cleanup profile)",
        rh_settings_get_cleanup_on_save(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Clean Up on save",
             GTK_WIDGET(self->cleanup_on_save));
    GtkStringList *cleanup_model = gtk_string_list_new(NULL);
    const char *cleanup_current =
        rh_settings_get_cleanup_profile(self->draft);
    if (cleanup_current == NULL || cleanup_current[0] == '\0') {
        cleanup_current = "eclipse";
    }
    guint cleanup_selected = 0;
    guint cleanup_count = rh_cleanup_profile_count();
    for (guint i = 0; i < cleanup_count; i++) {
        const char *label = rh_cleanup_profile_label(i);
        gtk_string_list_append(cleanup_model, label != NULL ? label : "");
        if (g_strcmp0(rh_cleanup_profile_id(i), cleanup_current) == 0) {
            cleanup_selected = i;
        }
    }
    self->cleanup_profile = GTK_DROP_DOWN(
        gtk_drop_down_new(G_LIST_MODEL(cleanup_model), NULL));
    gtk_drop_down_set_selected(self->cleanup_profile, cleanup_selected);
    g_object_unref(cleanup_model);
    grid_add(GTK_GRID(grid), row++, "Clean Up profile",
             GTK_WIDGET(self->cleanup_profile));
    self->format_edited = GTK_CHECK_BUTTON(make_check(
        "Format edited lines only",
        rh_settings_get_format_edited_lines(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Format edited lines",
             GTK_WIDGET(self->format_edited));

    GtkWidget *formatter_row = make_path_row(
        rh_settings_get_formatter_url(self->draft), &self->formatter_url);
    grid_add(GTK_GRID(grid), row++, "Eclipse formatter XML",
             formatter_row);
    self->formatter_profile = GTK_ENTRY(make_entry(
        rh_settings_get_formatter_profile(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Formatter profile",
             GTK_WIDGET(self->formatter_profile));
    self->import_order = GTK_ENTRY(make_entry(
        rh_settings_get_import_order(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Import order (;)",
             GTK_WIDGET(self->import_order));
    self->java_compliance = GTK_ENTRY(make_entry(
        rh_settings_get_java_compliance(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Java compliance",
             GTK_WIDGET(self->java_compliance));
    GtkWidget *jdk_row = make_path_row(
        rh_settings_get_project_jdk(self->draft), &self->project_jdk);
    grid_add(GTK_GRID(grid), row++, "Project JDK", jdk_row);
    self->javadoc_location = GTK_ENTRY(make_entry(
        rh_settings_get_javadoc_location(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Javadoc location",
             GTK_WIDGET(self->javadoc_location));
    self->annotation_processing = GTK_CHECK_BUTTON(make_check(
        "Enable annotation processing",
        rh_settings_get_annotation_processing(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Annotation processing",
             GTK_WIDGET(self->annotation_processing));
    self->null_analysis = GTK_CHECK_BUTTON(make_check(
        "Enable annotation-based null analysis",
        rh_settings_get_null_analysis(self->draft)));
    grid_add(GTK_GRID(grid), row++, "Null analysis",
             GTK_WIDGET(self->null_analysis));
    add_note(box, "Java settings are forwarded to jdtls on start/apply. "
                  "Formatter XML/profile use Eclipse JDT formatter settings; "
                  "import order is a semicolon-separated prefix list such as "
                  "java;javax;org;com;.");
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
    rh_settings_set_show_startup_launcher(draft,
        gtk_check_button_get_active(self->show_startup_launcher));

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

    rh_settings_set_completion_enabled(draft,
        gtk_check_button_get_active(self->completion_enabled));
    rh_settings_set_word_completion(draft,
        gtk_check_button_get_active(self->word_completion));
    rh_settings_set_signature_help(draft,
        gtk_check_button_get_active(self->signature_help));
    rh_settings_set_inlay_hints(draft,
        gtk_check_button_get_active(self->inlay_hints));
    rh_settings_set_code_lens(draft,
        gtk_check_button_get_active(self->code_lens));
    rh_settings_set_code_folding(draft,
        gtk_check_button_get_active(self->code_folding));
    rh_settings_set_breadcrumbs(draft,
        gtk_check_button_get_active(self->breadcrumbs));
    rh_settings_set_guess_arguments(draft,
        gtk_check_button_get_active(self->guess_arguments));
    rh_settings_set_hover_delay_ms(draft,
        gtk_spin_button_get_value_as_int(self->hover_delay));
    rh_settings_set_format_on_save(draft,
        gtk_check_button_get_active(self->format_on_save));
    rh_settings_set_organize_imports_on_save(draft,
        gtk_check_button_get_active(self->organize_on_save));
    rh_settings_set_trim_whitespace_on_save(draft,
        gtk_check_button_get_active(self->trim_on_save));
    rh_settings_set_final_newline_on_save(draft,
        gtk_check_button_get_active(self->final_newline_on_save));
    rh_settings_set_cleanup_on_save(draft,
        gtk_check_button_get_active(self->cleanup_on_save));
    rh_settings_set_format_edited_lines(draft,
        gtk_check_button_get_active(self->format_edited));
    guint cleanup_selected = gtk_drop_down_get_selected(self->cleanup_profile);
    const char *cleanup_id = rh_cleanup_profile_id(cleanup_selected);
    rh_settings_set_cleanup_profile(draft,
        cleanup_id != NULL ? cleanup_id : "eclipse");
    rh_settings_set_formatter_url(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->formatter_url)));
    rh_settings_set_formatter_profile(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->formatter_profile)));
    rh_settings_set_import_order(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->import_order)));
    rh_settings_set_java_compliance(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->java_compliance)));
    rh_settings_set_project_jdk(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->project_jdk)));
    rh_settings_set_javadoc_location(draft,
        gtk_editable_get_text(GTK_EDITABLE(self->javadoc_location)));
    rh_settings_set_annotation_processing(draft,
        gtk_check_button_get_active(self->annotation_processing));
    rh_settings_set_null_analysis(draft,
        gtk_check_button_get_active(self->null_analysis));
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
    self->window = NULL;
    self->gradle_dropdown = NULL;
    self->jdk_dropdown = NULL;
    self->discovery_status = NULL;
    if (self->on_closed != NULL) {
        RhSettingsDialogClosedFunc callback = self->on_closed;
        self->on_closed = NULL;
        callback(self->closed_data);
    }
    if (self->gradle_choices != NULL) {
        g_ptr_array_unref(self->gradle_choices);
    }
    if (self->jdk_choices != NULL) {
        g_ptr_array_unref(self->jdk_choices);
    }
    rh_settings_free(self->draft);
    g_free(self);
}

/* ---- public API ------------------------------------------------------- */

RhSettingsDialog *rh_settings_dialog_present(
    GtkWindow *parent, const RhSettings *current,
    RhSettingsAppliedFunc on_applied, gpointer user_data,
    RhSettingsDialogClosedFunc on_closed, gpointer closed_data) {
    RhSettingsDialog *self = g_new0(RhSettingsDialog, 1);
    self->draft = current != NULL ? rh_settings_clone(current)
                                  : rh_settings_new();
    self->on_applied = on_applied;
    self->user_data = user_data;
    self->on_closed = on_closed;
    self->closed_data = closed_data;
    self->gradle_choices = g_ptr_array_new_with_free_func(gradle_choice_free);
    self->jdk_choices = g_ptr_array_new_with_free_func(jdk_choice_free);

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
    gtk_stack_add_titled(GTK_STACK(stack), build_java_page(self),
                         "java", "Java");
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
    return self;
}

void rh_settings_dialog_set_gradle_choices(RhSettingsDialog *dialog,
                                           const RhSettingsGradleChoice *choices,
                                           guint count) {
    if (dialog == NULL || dialog->window == NULL ||
        (choices == NULL && count > 0)) {
        return;
    }
    g_ptr_array_set_size(dialog->gradle_choices, 0);
    for (guint i = 0; i < count; i++) {
        GradleChoice *choice = g_new0(GradleChoice, 1);
        choice->home = g_strdup(choices[i].home != NULL ? choices[i].home : "");
        choice->version = g_strdup(
            choices[i].version != NULL ? choices[i].version : "");
        choice->source = g_strdup(
            choices[i].source != NULL ? choices[i].source : "");
        g_ptr_array_add(dialog->gradle_choices, choice);
    }
    rebuild_gradle_dropdown(dialog);
}

void rh_settings_dialog_set_jdk_choices(RhSettingsDialog *dialog,
                                        const RhSettingsJdkChoice *choices,
                                        guint count) {
    if (dialog == NULL || dialog->window == NULL ||
        (choices == NULL && count > 0)) {
        return;
    }
    g_ptr_array_set_size(dialog->jdk_choices, 0);
    for (guint i = 0; i < count; i++) {
        JdkChoice *choice = g_new0(JdkChoice, 1);
        choice->home = g_strdup(choices[i].home != NULL ? choices[i].home : "");
        choice->version = g_strdup(
            choices[i].version != NULL ? choices[i].version : "");
        choice->major = choices[i].major;
        choice->has_compiler = choices[i].has_compiler;
        choice->temurin = choices[i].temurin;
        choice->recommended = choices[i].recommended;
        g_ptr_array_add(dialog->jdk_choices, choice);
    }
    rebuild_jdk_dropdown(dialog);
}

void rh_settings_dialog_set_discovery_status(RhSettingsDialog *dialog,
                                             const char *text) {
    if (dialog == NULL || dialog->window == NULL ||
        dialog->discovery_status == NULL) {
        return;
    }
    gtk_label_set_text(dialog->discovery_status, text != NULL ? text : "");
}
