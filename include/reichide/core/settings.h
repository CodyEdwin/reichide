/*
 * reichide/core/settings.h — persisted IDE preferences.
 *
 * Responsibility: one typed, validated settings object backed by an INI
 * (GKeyFile) file at ~/.config/reichide/settings.ini. No UI code here: the
 * settings dialog reads/writes through this API, and the engine receives any
 * build/JVM/agent values it needs in explicit RPC params.
 *
 * The object is opaque; all access goes through getters/setters that enforce
 * the same ranges/valid values on load and when edited. Strings returned by
 * getters are owned by the settings object and valid until the next setter or
 * free. All functions are single-threaded (UI thread).
 */
#ifndef REICHIDE_CORE_SETTINGS_H
#define REICHIDE_CORE_SETTINGS_H

#include <glib.h>

typedef struct _RhSettings RhSettings;

/* Create a settings object pre-filled with defaults. */
RhSettings *rh_settings_new(void);

/* Deep-copy an existing settings object (used by the settings dialog so
 * Cancel never mutates live preferences). */
RhSettings *rh_settings_clone(const RhSettings *self);
void rh_settings_free(RhSettings *self);

/* Default location: $XDG_CONFIG_HOME/reichide/settings.ini. Caller frees. */
char *rh_settings_default_path(void);

/* Load @path into @self (which starts from defaults). Missing file is not an
 * error (defaults remain). Returns FALSE and fills @error if the file exists
 * but cannot be read/parsed. */
gboolean rh_settings_load(RhSettings *self, const char *path, GError **error);

/* Load from the default path; convenience for app startup. */
gboolean rh_settings_load_default(RhSettings *self, GError **error);

/* Atomically save @self to @path (creates parent directories). */
gboolean rh_settings_save(const RhSettings *self, const char *path,
                          GError **error);

/* ---- general ---------------------------------------------------------- */
const char *rh_settings_get_font_family(const RhSettings *self);
void rh_settings_set_font_family(RhSettings *self, const char *value);
int rh_settings_get_font_size(const RhSettings *self);
void rh_settings_set_font_size(RhSettings *self, int value);
gboolean rh_settings_get_restore_session(const RhSettings *self);
void rh_settings_set_restore_session(RhSettings *self, gboolean value);
gboolean rh_settings_get_show_hidden_files(const RhSettings *self);
void rh_settings_set_show_hidden_files(RhSettings *self, gboolean value);
/* Show the Workspace chooser when starting without explicit CLI paths. */
gboolean rh_settings_get_show_startup_launcher(const RhSettings *self);
void rh_settings_set_show_startup_launcher(RhSettings *self, gboolean value);

/* ---- editor ----------------------------------------------------------- */
int rh_settings_get_tab_width(const RhSettings *self);
void rh_settings_set_tab_width(RhSettings *self, int value);
gboolean rh_settings_get_insert_spaces(const RhSettings *self);
void rh_settings_set_insert_spaces(RhSettings *self, gboolean value);
gboolean rh_settings_get_show_line_numbers(const RhSettings *self);
void rh_settings_set_show_line_numbers(RhSettings *self, gboolean value);
gboolean rh_settings_get_highlight_current_line(const RhSettings *self);
void rh_settings_set_highlight_current_line(RhSettings *self,
                                            gboolean value);
gboolean rh_settings_get_word_wrap(const RhSettings *self);
void rh_settings_set_word_wrap(RhSettings *self, gboolean value);
gboolean rh_settings_get_auto_indent(const RhSettings *self);
void rh_settings_set_auto_indent(RhSettings *self, gboolean value);
gboolean rh_settings_get_bracket_matching(const RhSettings *self);
void rh_settings_set_bracket_matching(RhSettings *self, gboolean value);

/* ---- gradle ----------------------------------------------------------- */
const char *rh_settings_get_gradle_home(const RhSettings *self);
void rh_settings_set_gradle_home(RhSettings *self, const char *value);
const char *rh_settings_get_java_home(const RhSettings *self);
void rh_settings_set_java_home(RhSettings *self, const char *value);
gboolean rh_settings_get_gradle_offline(const RhSettings *self);
void rh_settings_set_gradle_offline(RhSettings *self, gboolean value);
const char *rh_settings_get_gradle_jvm_args(const RhSettings *self);
void rh_settings_set_gradle_jvm_args(RhSettings *self, const char *value);
/* Last Gradle task text and extra Gradle arguments launched (persisted for
 * Run Last Task / F9). */
const char *rh_settings_get_gradle_last_task(const RhSettings *self);
void rh_settings_set_gradle_last_task(RhSettings *self, const char *value);
const char *rh_settings_get_gradle_last_args(const RhSettings *self);
void rh_settings_set_gradle_last_args(RhSettings *self, const char *value);

/* ---- agent / opencode ------------------------------------------------- */
const char *rh_settings_get_opencode_binary(const RhSettings *self);
void rh_settings_set_opencode_binary(RhSettings *self, const char *value);
gboolean rh_settings_get_agent_enabled(const RhSettings *self);
void rh_settings_set_agent_enabled(RhSettings *self, gboolean value);
gboolean rh_settings_get_agent_auto_approve(const RhSettings *self);
void rh_settings_set_agent_auto_approve(RhSettings *self, gboolean value);
const char *rh_settings_get_agent_model(const RhSettings *self);
void rh_settings_set_agent_model(RhSettings *self, const char *value);
const char *rh_settings_get_agent_mode(const RhSettings *self);
void rh_settings_set_agent_mode(RhSettings *self, const char *value);

/* ---- java language server (jdtls) ------------------------------------ */
const char *rh_settings_get_jdtls_path(const RhSettings *self);
void rh_settings_set_jdtls_path(RhSettings *self, const char *value);

/* ---- window / session ------------------------------------------------- */
int rh_settings_get_window_width(const RhSettings *self);
void rh_settings_set_window_width(RhSettings *self, int value);
int rh_settings_get_window_height(const RhSettings *self);
void rh_settings_set_window_height(RhSettings *self, int value);
gboolean rh_settings_get_window_maximized(const RhSettings *self);
void rh_settings_set_window_maximized(RhSettings *self, gboolean value);
const char *rh_settings_get_last_workspace(const RhSettings *self);
void rh_settings_set_last_workspace(RhSettings *self, const char *value);


/* ---- Java editor assistance / save actions --------------------------- */
int rh_settings_get_hover_delay_ms(const RhSettings *self);
void rh_settings_set_hover_delay_ms(RhSettings *self, int value);
gboolean rh_settings_get_completion_enabled(const RhSettings *self);
void rh_settings_set_completion_enabled(RhSettings *self, gboolean value);
gboolean rh_settings_get_word_completion(const RhSettings *self);
void rh_settings_set_word_completion(RhSettings *self, gboolean value);
gboolean rh_settings_get_signature_help(const RhSettings *self);
void rh_settings_set_signature_help(RhSettings *self, gboolean value);
gboolean rh_settings_get_inlay_hints(const RhSettings *self);
void rh_settings_set_inlay_hints(RhSettings *self, gboolean value);
gboolean rh_settings_get_code_lens(const RhSettings *self);
void rh_settings_set_code_lens(RhSettings *self, gboolean value);
gboolean rh_settings_get_code_folding(const RhSettings *self);
void rh_settings_set_code_folding(RhSettings *self, gboolean value);
gboolean rh_settings_get_breadcrumbs(const RhSettings *self);
void rh_settings_set_breadcrumbs(RhSettings *self, gboolean value);

gboolean rh_settings_get_format_on_save(const RhSettings *self);
void rh_settings_set_format_on_save(RhSettings *self, gboolean value);
gboolean rh_settings_get_organize_imports_on_save(const RhSettings *self);
void rh_settings_set_organize_imports_on_save(RhSettings *self, gboolean value);
gboolean rh_settings_get_trim_whitespace_on_save(const RhSettings *self);
void rh_settings_set_trim_whitespace_on_save(RhSettings *self, gboolean value);
gboolean rh_settings_get_final_newline_on_save(const RhSettings *self);
void rh_settings_set_final_newline_on_save(RhSettings *self, gboolean value);
gboolean rh_settings_get_cleanup_on_save(const RhSettings *self);
void rh_settings_set_cleanup_on_save(RhSettings *self, gboolean value);
const char *rh_settings_get_cleanup_profile(const RhSettings *self);
void rh_settings_set_cleanup_profile(RhSettings *self, const char *value);
gboolean rh_settings_get_format_edited_lines(const RhSettings *self);
void rh_settings_set_format_edited_lines(RhSettings *self, gboolean value);

/* ---- Java project / jdtls configuration ------------------------------ */
const char *rh_settings_get_formatter_url(const RhSettings *self);
void rh_settings_set_formatter_url(RhSettings *self, const char *value);
const char *rh_settings_get_formatter_profile(const RhSettings *self);
void rh_settings_set_formatter_profile(RhSettings *self, const char *value);
const char *rh_settings_get_import_order(const RhSettings *self);
void rh_settings_set_import_order(RhSettings *self, const char *value);
const char *rh_settings_get_java_compliance(const RhSettings *self);
void rh_settings_set_java_compliance(RhSettings *self, const char *value);
gboolean rh_settings_get_annotation_processing(const RhSettings *self);
void rh_settings_set_annotation_processing(RhSettings *self, gboolean value);
const char *rh_settings_get_javadoc_location(const RhSettings *self);
void rh_settings_set_javadoc_location(RhSettings *self, const char *value);
const char *rh_settings_get_project_jdk(const RhSettings *self);
void rh_settings_set_project_jdk(RhSettings *self, const char *value);
gboolean rh_settings_get_null_analysis(const RhSettings *self);
void rh_settings_set_null_analysis(RhSettings *self, gboolean value);
gboolean rh_settings_get_guess_arguments(const RhSettings *self);
void rh_settings_set_guess_arguments(RhSettings *self, gboolean value);

#endif /* REICHIDE_CORE_SETTINGS_H */
