/*
 * reichide/tests/test_settings.c — unit tests for core/settings.c.
 */
#include "reichide/core/settings.h"
#include "reichide/core/util.h"

#include "rh_test.h"

static void test_defaults_and_clamping(void) {
    RhSettings *s = rh_settings_new();
    RH_CHECK_STR_EQ(rh_settings_get_font_family(s),
                    "JetBrainsMono Nerd Font");
    RH_CHECK_INT_EQ(rh_settings_get_font_size(s), 12);
    RH_CHECK(rh_settings_get_restore_session(s));
    RH_CHECK(!rh_settings_get_show_hidden_files(s));
    RH_CHECK(rh_settings_get_show_startup_launcher(s));
    RH_CHECK_INT_EQ(rh_settings_get_tab_width(s), 4);
    RH_CHECK(rh_settings_get_insert_spaces(s));
    RH_CHECK(rh_settings_get_show_line_numbers(s));
    RH_CHECK(rh_settings_get_highlight_current_line(s));
    RH_CHECK(!rh_settings_get_word_wrap(s));
    RH_CHECK(rh_settings_get_auto_indent(s));
    RH_CHECK(rh_settings_get_bracket_matching(s));
    RH_CHECK_STR_EQ(rh_settings_get_gradle_home(s), "");
    RH_CHECK_STR_EQ(rh_settings_get_java_home(s), "");
    RH_CHECK_STR_EQ(rh_settings_get_gradle_last_task(s), "");
    RH_CHECK_STR_EQ(rh_settings_get_gradle_last_args(s), "");
    RH_CHECK(!rh_settings_get_gradle_offline(s));
    RH_CHECK_STR_EQ(rh_settings_get_opencode_binary(s), "opencode");
    RH_CHECK(rh_settings_get_agent_enabled(s));
    RH_CHECK(!rh_settings_get_agent_auto_approve(s));
    RH_CHECK_STR_EQ(rh_settings_get_jdtls_path(s), "");
    RH_CHECK_INT_EQ(rh_settings_get_window_width(s), 1200);
    RH_CHECK_INT_EQ(rh_settings_get_window_height(s), 780);
    RH_CHECK(!rh_settings_get_window_maximized(s));

    rh_settings_set_font_size(s, 999);
    RH_CHECK_INT_EQ(rh_settings_get_font_size(s), 32);
    rh_settings_set_font_size(s, 1);
    RH_CHECK_INT_EQ(rh_settings_get_font_size(s), 8);
    rh_settings_set_tab_width(s, 0);
    RH_CHECK_INT_EQ(rh_settings_get_tab_width(s), 1);
    rh_settings_set_tab_width(s, 99);
    RH_CHECK_INT_EQ(rh_settings_get_tab_width(s), 16);
    rh_settings_set_window_width(s, 10);
    RH_CHECK_INT_EQ(rh_settings_get_window_width(s), 400);
    rh_settings_set_window_maximized(s, 123);
    RH_CHECK(rh_settings_get_window_maximized(s));
    rh_settings_set_font_family(s, "   ");
    RH_CHECK_STR_EQ(rh_settings_get_font_family(s),
                    "JetBrainsMono Nerd Font");
    rh_settings_set_opencode_binary(s, "");
    RH_CHECK_STR_EQ(rh_settings_get_opencode_binary(s), "opencode");
    rh_settings_set_agent_model(s, "  gpt-test  ");
    RH_CHECK_STR_EQ(rh_settings_get_agent_model(s), "gpt-test");
    rh_settings_free(s);
}

static void test_roundtrip_and_clone(void) {
    GError *error = NULL;
    char *dir = g_dir_make_tmp("rh-settings-XXXXXX", &error);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "config", "settings.ini", NULL);

    RhSettings *a = rh_settings_new();
    rh_settings_set_font_family(a, "Monospace");
    rh_settings_set_font_size(a, 18);
    rh_settings_set_restore_session(a, FALSE);
    rh_settings_set_show_hidden_files(a, TRUE);
    rh_settings_set_show_startup_launcher(a, FALSE);
    rh_settings_set_tab_width(a, 2);
    rh_settings_set_insert_spaces(a, FALSE);
    rh_settings_set_show_line_numbers(a, FALSE);
    rh_settings_set_highlight_current_line(a, FALSE);
    rh_settings_set_word_wrap(a, TRUE);
    rh_settings_set_auto_indent(a, FALSE);
    rh_settings_set_bracket_matching(a, FALSE);
    rh_settings_set_gradle_home(a, "/opt/gradle");
    rh_settings_set_java_home(a, "/opt/jdk");
    rh_settings_set_gradle_offline(a, TRUE);
    rh_settings_set_gradle_jvm_args(a, "-Xmx2g");
    rh_settings_set_gradle_last_task(a, ":build test");
    rh_settings_set_gradle_last_args(a, "--info --stacktrace");
    rh_settings_set_opencode_binary(a, "/usr/local/bin/opencode");
    rh_settings_set_agent_enabled(a, FALSE);
    rh_settings_set_agent_auto_approve(a, TRUE);
    rh_settings_set_agent_model(a, "deepseek");
    rh_settings_set_agent_mode(a, "build");
    rh_settings_set_jdtls_path(a, "/opt/jdtls");
    rh_settings_set_window_width(a, 1440);
    rh_settings_set_window_height(a, 900);
    rh_settings_set_window_maximized(a, TRUE);
    rh_settings_set_last_workspace(a, "/home/reich/projects");

    RhSettings *copy = rh_settings_clone(a);
    RH_CHECK_STR_EQ(rh_settings_get_font_family(copy), "Monospace");
    RH_CHECK_INT_EQ(rh_settings_get_font_size(copy), 18);

    RH_CHECK(rh_settings_save(a, path, &error));
    RhSettings *b = rh_settings_new();
    RH_CHECK(rh_settings_load(b, path, &error));
    RH_CHECK_STR_EQ(rh_settings_get_font_family(b), "Monospace");
    RH_CHECK_INT_EQ(rh_settings_get_font_size(b), 18);
    RH_CHECK(!rh_settings_get_restore_session(b));
    RH_CHECK(rh_settings_get_show_hidden_files(b));
    RH_CHECK(!rh_settings_get_show_startup_launcher(b));
    RH_CHECK_INT_EQ(rh_settings_get_tab_width(b), 2);
    RH_CHECK(!rh_settings_get_insert_spaces(b));
    RH_CHECK(!rh_settings_get_show_line_numbers(b));
    RH_CHECK(!rh_settings_get_highlight_current_line(b));
    RH_CHECK(rh_settings_get_word_wrap(b));
    RH_CHECK(!rh_settings_get_auto_indent(b));
    RH_CHECK(!rh_settings_get_bracket_matching(b));
    RH_CHECK_STR_EQ(rh_settings_get_gradle_home(b), "/opt/gradle");
    RH_CHECK_STR_EQ(rh_settings_get_java_home(b), "/opt/jdk");
    RH_CHECK(rh_settings_get_gradle_offline(b));
    RH_CHECK_STR_EQ(rh_settings_get_gradle_jvm_args(b), "-Xmx2g");
    RH_CHECK_STR_EQ(rh_settings_get_gradle_last_task(b), ":build test");
    RH_CHECK_STR_EQ(rh_settings_get_gradle_last_args(b),
                    "--info --stacktrace");
    RH_CHECK_STR_EQ(rh_settings_get_opencode_binary(b),
                    "/usr/local/bin/opencode");
    RH_CHECK(!rh_settings_get_agent_enabled(b));
    RH_CHECK(rh_settings_get_agent_auto_approve(b));
    RH_CHECK_STR_EQ(rh_settings_get_agent_model(b), "deepseek");
    RH_CHECK_STR_EQ(rh_settings_get_agent_mode(b), "build");
    RH_CHECK_STR_EQ(rh_settings_get_jdtls_path(b), "/opt/jdtls");
    RH_CHECK_INT_EQ(rh_settings_get_window_width(b), 1440);
    RH_CHECK_INT_EQ(rh_settings_get_window_height(b), 900);
    RH_CHECK(rh_settings_get_window_maximized(b));
    RH_CHECK_STR_EQ(rh_settings_get_last_workspace(b),
                    "/home/reich/projects");

    /* Clone is independent from the original. */
    rh_settings_set_font_family(a, "Changed");
    RH_CHECK_STR_EQ(rh_settings_get_font_family(copy), "Monospace");
    rh_settings_set_show_startup_launcher(copy, TRUE);
    RH_CHECK(rh_settings_get_show_startup_launcher(copy));
    RH_CHECK(!rh_settings_get_show_startup_launcher(a));

    g_free(path);
    rh_test_remove_tree(dir);
    g_free(dir);
    rh_settings_free(a);
    rh_settings_free(b);
    rh_settings_free(copy);
}

static void test_load_edge_cases(void) {
    GError *error = NULL;
    char *dir = g_dir_make_tmp("rh-settings-edge-XXXXXX", &error);
    RH_CHECK(dir != NULL);
    char *missing = g_build_filename(dir, "missing.ini", NULL);
    RhSettings *s = rh_settings_new();
    RH_CHECK(rh_settings_load(s, missing, &error));
    RH_CHECK_INT_EQ(rh_settings_get_font_size(s), 12);
    g_free(missing);

    /* Out-of-range and unknown keys keep defaults / are ignored. */
    char *weird = g_build_filename(dir, "weird.ini", NULL);
    const char *ini =
        "[general]\nfont_size=900\nunknown_key=1\n"
        "[editor]\ntab_width=-5\n"
        "[agent]\nopencode_binary=\n";
    RH_CHECK(g_file_set_contents(weird, ini, -1, NULL));
    RhSettings *w = rh_settings_new();
    RH_CHECK(rh_settings_load(w, weird, &error));
    RH_CHECK_INT_EQ(rh_settings_get_font_size(w), 32);
    RH_CHECK_INT_EQ(rh_settings_get_tab_width(w), 1);
    RH_CHECK_STR_EQ(rh_settings_get_opencode_binary(w), "opencode");

    /* Malformed file reports an error. */
    char *bad = g_build_filename(dir, "bad.ini", NULL);
    RH_CHECK(g_file_set_contents(bad, "not a keyfile\n[[[", -1, NULL));
    error = NULL;
    RH_CHECK(!rh_settings_load(w, bad, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    g_free(weird);
    g_free(bad);
    rh_test_remove_tree(dir);
    g_free(dir);
    rh_settings_free(s);
    rh_settings_free(w);
}

static void test_default_path(void) {
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    g_setenv("XDG_CONFIG_HOME", "/tmp/rh-xdg", TRUE);
    char *path = rh_settings_default_path();
    RH_CHECK_STR_EQ(path, "/tmp/rh-xdg/reichide/settings.ini");
    g_free(path);
    if (old_config != NULL) {
        g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    } else {
        g_unsetenv("XDG_CONFIG_HOME");
    }
    g_free(old_config);
}

RH_TEST_MAIN("settings", {
    RH_RUN(test_defaults_and_clamping);
    RH_RUN(test_roundtrip_and_clone);
    RH_RUN(test_load_edge_cases);
    RH_RUN(test_default_path);
})
