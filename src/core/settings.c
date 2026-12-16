/*
 * reichide/core/settings.c — typed preferences backed by GKeyFile.
 *
 * Design notes:
 *  - The struct is private (opaque in the header) so callers cannot put the
 *    object into an inconsistent state; setters clamp/clean every value.
 *  - Load starts from defaults and overlays valid keys, so adding new settings
 *    in a future version never breaks an older file.
 *  - Validation ranges live in one place (clamp helpers) and are reused by
 *    getters/setters and by load().
 */
#include "reichide/core/settings.h"

#include "reichide/core/util.h"

#include <gio/gio.h>
#include <string.h>

#define GROUP_GENERAL "general"
#define GROUP_EDITOR "editor"
#define GROUP_GRADLE "gradle"
#define GROUP_AGENT "agent"
#define GROUP_JDTLS "jdtls"
#define GROUP_WINDOW "window"

struct _RhSettings {
    /* general */
    char *font_family;
    int font_size;
    gboolean restore_session;
    gboolean show_hidden_files;
    gboolean show_startup_launcher;
    /* editor */
    int tab_width;
    gboolean insert_spaces;
    gboolean show_line_numbers;
    gboolean highlight_current_line;
    gboolean word_wrap;
    gboolean auto_indent;
    gboolean bracket_matching;
    /* gradle */
    char *gradle_home;
    char *java_home;
    gboolean gradle_offline;
    char *gradle_jvm_args;
    char *gradle_last_task;
    char *gradle_last_args;
    /* agent */
    char *opencode_binary;
    gboolean agent_enabled;
    gboolean agent_auto_approve;
    char *agent_model;
    char *agent_mode;
    /* jdtls */
    char *jdtls_path;
    /* window */
    int window_width;
    int window_height;
    gboolean window_maximized;
    char *last_workspace;
};

/* ---- small validation helpers ----------------------------------------- */

static int clamp_int(int value, int min, int max) {
    if (value < min) {
        return min;
    }
    if (value > max) {
        return max;
    }
    return value;
}

/* Replace a string field; @value NULL means the empty string. */
static void set_string(char **slot, const char *value) {
    char *clean = rh_strdup_trim(value != NULL ? value : "");
    g_free(*slot);
    *slot = clean != NULL ? clean : g_strdup("");
}

/* ---- life cycle ------------------------------------------------------- */

RhSettings *rh_settings_new(void) {
    RhSettings *self = g_new0(RhSettings, 1);
    self->font_family = g_strdup("JetBrainsMono Nerd Font");
    self->font_size = 12;
    self->restore_session = TRUE;
    self->show_hidden_files = FALSE;
    self->show_startup_launcher = TRUE;

    self->tab_width = 4;
    self->insert_spaces = TRUE;
    self->show_line_numbers = TRUE;
    self->highlight_current_line = TRUE;
    self->word_wrap = FALSE;
    self->auto_indent = TRUE;
    self->bracket_matching = TRUE;

    self->gradle_home = g_strdup("");
    self->java_home = g_strdup("");
    self->gradle_offline = FALSE;
    self->gradle_jvm_args = g_strdup("");
    self->gradle_last_task = g_strdup("");
    self->gradle_last_args = g_strdup("");

    self->opencode_binary = g_strdup("opencode");
    self->agent_enabled = TRUE;
    self->agent_auto_approve = FALSE;
    self->agent_model = g_strdup("");
    self->agent_mode = g_strdup("");

    self->jdtls_path = g_strdup("");

    self->window_width = 1200;
    self->window_height = 780;
    self->window_maximized = FALSE;
    self->last_workspace = g_strdup("");
    return self;
}

RhSettings *rh_settings_clone(const RhSettings *self) {
    g_return_val_if_fail(self != NULL, NULL);
    RhSettings *copy = g_new0(RhSettings, 1);
    copy->font_family = g_strdup(self->font_family);
    copy->font_size = self->font_size;
    copy->restore_session = self->restore_session;
    copy->show_hidden_files = self->show_hidden_files;
    copy->show_startup_launcher = self->show_startup_launcher;
    copy->tab_width = self->tab_width;
    copy->insert_spaces = self->insert_spaces;
    copy->show_line_numbers = self->show_line_numbers;
    copy->highlight_current_line = self->highlight_current_line;
    copy->word_wrap = self->word_wrap;
    copy->auto_indent = self->auto_indent;
    copy->bracket_matching = self->bracket_matching;
    copy->gradle_home = g_strdup(self->gradle_home);
    copy->java_home = g_strdup(self->java_home);
    copy->gradle_offline = self->gradle_offline;
    copy->gradle_jvm_args = g_strdup(self->gradle_jvm_args);
    copy->gradle_last_task = g_strdup(self->gradle_last_task);
    copy->gradle_last_args = g_strdup(self->gradle_last_args);
    copy->opencode_binary = g_strdup(self->opencode_binary);
    copy->agent_enabled = self->agent_enabled;
    copy->agent_auto_approve = self->agent_auto_approve;
    copy->agent_model = g_strdup(self->agent_model);
    copy->agent_mode = g_strdup(self->agent_mode);
    copy->jdtls_path = g_strdup(self->jdtls_path);
    copy->window_width = self->window_width;
    copy->window_height = self->window_height;
    copy->window_maximized = self->window_maximized;
    copy->last_workspace = g_strdup(self->last_workspace);
    return copy;
}

void rh_settings_free(RhSettings *self) {
    if (self == NULL) {
        return;
    }
    g_free(self->font_family);
    g_free(self->gradle_home);
    g_free(self->java_home);
    g_free(self->gradle_jvm_args);
    g_free(self->gradle_last_task);
    g_free(self->gradle_last_args);
    g_free(self->opencode_binary);
    g_free(self->agent_model);
    g_free(self->agent_mode);
    g_free(self->jdtls_path);
    g_free(self->last_workspace);
    g_free(self);
}

char *rh_settings_default_path(void) {
    char *dir = rh_config_dir();
    char *path = g_build_filename(dir, "settings.ini", NULL);
    g_free(dir);
    return path;
}

/* ---- load / save ------------------------------------------------------ */

/* Read a boolean key, leaving @target unchanged when absent or invalid. */
static void load_bool(GKeyFile *kf, const char *group, const char *key,
                      gboolean *target) {
    GError *error = NULL;
    gboolean value = g_key_file_get_boolean(kf, group, key, &error);
    if (error == NULL) {
        *target = value;
    }
    g_clear_error(&error);
}

/* Read an int key and clamp it to [min,max]; invalid values keep @target. */
static void load_int(GKeyFile *kf, const char *group, const char *key, int min,
                     int max, int *target) {
    GError *error = NULL;
    int value = g_key_file_get_integer(kf, group, key, &error);
    if (error == NULL) {
        *target = clamp_int(value, min, max);
    }
    g_clear_error(&error);
}

static void load_string(GKeyFile *kf, const char *group, const char *key,
                        char **target) {
    char *value = g_key_file_get_string(kf, group, key, NULL);
    if (value != NULL) {
        set_string(target, value);
        g_free(value);
    }
}

gboolean rh_settings_load(RhSettings *self, const char *path, GError **error) {
    g_return_val_if_fail(self != NULL, FALSE);
    g_return_val_if_fail(path != NULL, FALSE);
    GKeyFile *kf = g_key_file_new();
    GError *local = NULL;
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, &local)) {
        if (g_error_matches(local, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
            g_error_free(local);
            g_key_file_free(kf);
            return TRUE; /* missing file: defaults are valid */
        }
        g_propagate_error(error, local);
        g_key_file_free(kf);
        return FALSE;
    }

    load_string(kf, GROUP_GENERAL, "font_family", &self->font_family);
    load_int(kf, GROUP_GENERAL, "font_size", 8, 32, &self->font_size);
    load_bool(kf, GROUP_GENERAL, "restore_session", &self->restore_session);
    load_bool(kf, GROUP_GENERAL, "show_hidden_files",
              &self->show_hidden_files);
    load_bool(kf, GROUP_GENERAL, "show_startup_launcher",
              &self->show_startup_launcher);

    load_int(kf, GROUP_EDITOR, "tab_width", 1, 16, &self->tab_width);
    load_bool(kf, GROUP_EDITOR, "insert_spaces", &self->insert_spaces);
    load_bool(kf, GROUP_EDITOR, "show_line_numbers",
              &self->show_line_numbers);
    load_bool(kf, GROUP_EDITOR, "highlight_current_line",
              &self->highlight_current_line);
    load_bool(kf, GROUP_EDITOR, "word_wrap", &self->word_wrap);
    load_bool(kf, GROUP_EDITOR, "auto_indent", &self->auto_indent);
    load_bool(kf, GROUP_EDITOR, "bracket_matching",
              &self->bracket_matching);

    load_string(kf, GROUP_GRADLE, "gradle_home", &self->gradle_home);
    load_string(kf, GROUP_GRADLE, "java_home", &self->java_home);
    load_bool(kf, GROUP_GRADLE, "offline", &self->gradle_offline);
    load_string(kf, GROUP_GRADLE, "jvm_args", &self->gradle_jvm_args);
    load_string(kf, GROUP_GRADLE, "last_task", &self->gradle_last_task);
    load_string(kf, GROUP_GRADLE, "last_args", &self->gradle_last_args);

    load_string(kf, GROUP_AGENT, "opencode_binary",
                &self->opencode_binary);
    if (self->opencode_binary[0] == '\0') {
        set_string(&self->opencode_binary, "opencode");
    }
    load_bool(kf, GROUP_AGENT, "enabled", &self->agent_enabled);
    load_bool(kf, GROUP_AGENT, "auto_approve",
              &self->agent_auto_approve);
    load_string(kf, GROUP_AGENT, "model", &self->agent_model);
    load_string(kf, GROUP_AGENT, "mode", &self->agent_mode);

    load_string(kf, GROUP_JDTLS, "path", &self->jdtls_path);

    load_int(kf, GROUP_WINDOW, "width", 400, 10000, &self->window_width);
    load_int(kf, GROUP_WINDOW, "height", 300, 10000, &self->window_height);
    load_bool(kf, GROUP_WINDOW, "maximized", &self->window_maximized);
    load_string(kf, GROUP_WINDOW, "last_workspace",
                &self->last_workspace);

    g_key_file_free(kf);
    return TRUE;
}

gboolean rh_settings_load_default(RhSettings *self, GError **error) {
    char *path = rh_settings_default_path();
    gboolean ok = rh_settings_load(self, path, error);
    g_free(path);
    return ok;
}

gboolean rh_settings_save(const RhSettings *self, const char *path,
                          GError **error) {
    g_return_val_if_fail(self != NULL, FALSE);
    g_return_val_if_fail(path != NULL, FALSE);
    GKeyFile *kf = g_key_file_new();

    g_key_file_set_string(kf, GROUP_GENERAL, "font_family",
                          self->font_family);
    g_key_file_set_integer(kf, GROUP_GENERAL, "font_size", self->font_size);
    g_key_file_set_boolean(kf, GROUP_GENERAL, "restore_session",
                           self->restore_session);
    g_key_file_set_boolean(kf, GROUP_GENERAL, "show_hidden_files",
                           self->show_hidden_files);
    g_key_file_set_boolean(kf, GROUP_GENERAL, "show_startup_launcher",
                           self->show_startup_launcher);

    g_key_file_set_integer(kf, GROUP_EDITOR, "tab_width", self->tab_width);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "insert_spaces",
                           self->insert_spaces);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "show_line_numbers",
                           self->show_line_numbers);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "highlight_current_line",
                           self->highlight_current_line);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "word_wrap", self->word_wrap);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "auto_indent", self->auto_indent);
    g_key_file_set_boolean(kf, GROUP_EDITOR, "bracket_matching",
                           self->bracket_matching);

    g_key_file_set_string(kf, GROUP_GRADLE, "gradle_home",
                          self->gradle_home);
    g_key_file_set_string(kf, GROUP_GRADLE, "java_home", self->java_home);
    g_key_file_set_boolean(kf, GROUP_GRADLE, "offline",
                           self->gradle_offline);
    g_key_file_set_string(kf, GROUP_GRADLE, "jvm_args",
                          self->gradle_jvm_args);
    g_key_file_set_string(kf, GROUP_GRADLE, "last_task",
                          self->gradle_last_task);
    g_key_file_set_string(kf, GROUP_GRADLE, "last_args",
                          self->gradle_last_args);

    g_key_file_set_string(kf, GROUP_AGENT, "opencode_binary",
                          self->opencode_binary);
    g_key_file_set_boolean(kf, GROUP_AGENT, "enabled", self->agent_enabled);
    g_key_file_set_boolean(kf, GROUP_AGENT, "auto_approve",
                           self->agent_auto_approve);
    g_key_file_set_string(kf, GROUP_AGENT, "model", self->agent_model);
    g_key_file_set_string(kf, GROUP_AGENT, "mode", self->agent_mode);

    g_key_file_set_string(kf, GROUP_JDTLS, "path", self->jdtls_path);

    g_key_file_set_integer(kf, GROUP_WINDOW, "width", self->window_width);
    g_key_file_set_integer(kf, GROUP_WINDOW, "height", self->window_height);
    g_key_file_set_boolean(kf, GROUP_WINDOW, "maximized",
                           self->window_maximized);
    g_key_file_set_string(kf, GROUP_WINDOW, "last_workspace",
                          self->last_workspace);

    gsize length = 0;
    char *data = g_key_file_to_data(kf, &length, NULL);
    g_key_file_free(kf);
    if (data == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot serialize settings");
        return FALSE;
    }
    gboolean ok = rh_write_file_atomic(path, data, length, error);
    g_free(data);
    return ok;
}

/* ---- general ---------------------------------------------------------- */

const char *rh_settings_get_font_family(const RhSettings *self) {
    return self->font_family;
}
void rh_settings_set_font_family(RhSettings *self, const char *value) {
    set_string(&self->font_family, value);
    if (self->font_family[0] == '\0') {
        set_string(&self->font_family, "JetBrainsMono Nerd Font");
    }
}
int rh_settings_get_font_size(const RhSettings *self) {
    return self->font_size;
}
void rh_settings_set_font_size(RhSettings *self, int value) {
    self->font_size = clamp_int(value, 8, 32);
}
gboolean rh_settings_get_restore_session(const RhSettings *self) {
    return self->restore_session;
}
void rh_settings_set_restore_session(RhSettings *self, gboolean value) {
    self->restore_session = value != FALSE;
}
gboolean rh_settings_get_show_hidden_files(const RhSettings *self) {
    return self->show_hidden_files;
}
void rh_settings_set_show_hidden_files(RhSettings *self, gboolean value) {
    self->show_hidden_files = value != FALSE;
}
gboolean rh_settings_get_show_startup_launcher(const RhSettings *self) {
    return self->show_startup_launcher;
}
void rh_settings_set_show_startup_launcher(RhSettings *self, gboolean value) {
    self->show_startup_launcher = value != FALSE;
}

/* ---- editor ----------------------------------------------------------- */

int rh_settings_get_tab_width(const RhSettings *self) {
    return self->tab_width;
}
void rh_settings_set_tab_width(RhSettings *self, int value) {
    self->tab_width = clamp_int(value, 1, 16);
}
gboolean rh_settings_get_insert_spaces(const RhSettings *self) {
    return self->insert_spaces;
}
void rh_settings_set_insert_spaces(RhSettings *self, gboolean value) {
    self->insert_spaces = value != FALSE;
}
gboolean rh_settings_get_show_line_numbers(const RhSettings *self) {
    return self->show_line_numbers;
}
void rh_settings_set_show_line_numbers(RhSettings *self, gboolean value) {
    self->show_line_numbers = value != FALSE;
}
gboolean rh_settings_get_highlight_current_line(const RhSettings *self) {
    return self->highlight_current_line;
}
void rh_settings_set_highlight_current_line(RhSettings *self, gboolean value) {
    self->highlight_current_line = value != FALSE;
}
gboolean rh_settings_get_word_wrap(const RhSettings *self) {
    return self->word_wrap;
}
void rh_settings_set_word_wrap(RhSettings *self, gboolean value) {
    self->word_wrap = value != FALSE;
}
gboolean rh_settings_get_auto_indent(const RhSettings *self) {
    return self->auto_indent;
}
void rh_settings_set_auto_indent(RhSettings *self, gboolean value) {
    self->auto_indent = value != FALSE;
}
gboolean rh_settings_get_bracket_matching(const RhSettings *self) {
    return self->bracket_matching;
}
void rh_settings_set_bracket_matching(RhSettings *self, gboolean value) {
    self->bracket_matching = value != FALSE;
}

/* ---- gradle ----------------------------------------------------------- */

const char *rh_settings_get_gradle_home(const RhSettings *self) {
    return self->gradle_home;
}
void rh_settings_set_gradle_home(RhSettings *self, const char *value) {
    set_string(&self->gradle_home, value);
}
const char *rh_settings_get_java_home(const RhSettings *self) {
    return self->java_home;
}
void rh_settings_set_java_home(RhSettings *self, const char *value) {
    set_string(&self->java_home, value);
}
gboolean rh_settings_get_gradle_offline(const RhSettings *self) {
    return self->gradle_offline;
}
void rh_settings_set_gradle_offline(RhSettings *self, gboolean value) {
    self->gradle_offline = value != FALSE;
}
const char *rh_settings_get_gradle_jvm_args(const RhSettings *self) {
    return self->gradle_jvm_args;
}
void rh_settings_set_gradle_jvm_args(RhSettings *self, const char *value) {
    set_string(&self->gradle_jvm_args, value);
}
const char *rh_settings_get_gradle_last_task(const RhSettings *self) {
    return self->gradle_last_task;
}
void rh_settings_set_gradle_last_task(RhSettings *self, const char *value) {
    set_string(&self->gradle_last_task, value);
}
const char *rh_settings_get_gradle_last_args(const RhSettings *self) {
    return self->gradle_last_args;
}
void rh_settings_set_gradle_last_args(RhSettings *self, const char *value) {
    set_string(&self->gradle_last_args, value);
}

/* ---- agent / opencode ------------------------------------------------- */

const char *rh_settings_get_opencode_binary(const RhSettings *self) {
    return self->opencode_binary;
}
void rh_settings_set_opencode_binary(RhSettings *self, const char *value) {
    set_string(&self->opencode_binary, value);
    if (self->opencode_binary[0] == '\0') {
        set_string(&self->opencode_binary, "opencode");
    }
}
gboolean rh_settings_get_agent_enabled(const RhSettings *self) {
    return self->agent_enabled;
}
void rh_settings_set_agent_enabled(RhSettings *self, gboolean value) {
    self->agent_enabled = value != FALSE;
}
gboolean rh_settings_get_agent_auto_approve(const RhSettings *self) {
    return self->agent_auto_approve;
}
void rh_settings_set_agent_auto_approve(RhSettings *self, gboolean value) {
    self->agent_auto_approve = value != FALSE;
}
const char *rh_settings_get_agent_model(const RhSettings *self) {
    return self->agent_model;
}
void rh_settings_set_agent_model(RhSettings *self, const char *value) {
    set_string(&self->agent_model, value);
}
const char *rh_settings_get_agent_mode(const RhSettings *self) {
    return self->agent_mode;
}
void rh_settings_set_agent_mode(RhSettings *self, const char *value) {
    set_string(&self->agent_mode, value);
}

/* ---- jdtls ------------------------------------------------------------ */

const char *rh_settings_get_jdtls_path(const RhSettings *self) {
    return self->jdtls_path;
}
void rh_settings_set_jdtls_path(RhSettings *self, const char *value) {
    set_string(&self->jdtls_path, value);
}

/* ---- window / session ------------------------------------------------- */

int rh_settings_get_window_width(const RhSettings *self) {
    return self->window_width;
}
void rh_settings_set_window_width(RhSettings *self, int value) {
    self->window_width = clamp_int(value, 400, 10000);
}
int rh_settings_get_window_height(const RhSettings *self) {
    return self->window_height;
}
void rh_settings_set_window_height(RhSettings *self, int value) {
    self->window_height = clamp_int(value, 300, 10000);
}
gboolean rh_settings_get_window_maximized(const RhSettings *self) {
    return self->window_maximized;
}
void rh_settings_set_window_maximized(RhSettings *self, gboolean value) {
    self->window_maximized = value != FALSE;
}
const char *rh_settings_get_last_workspace(const RhSettings *self) {
    return self->last_workspace;
}
void rh_settings_set_last_workspace(RhSettings *self, const char *value) {
    set_string(&self->last_workspace, value);
}
