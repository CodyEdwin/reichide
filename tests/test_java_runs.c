/*
 * reichide/tests/test_java_runs.c — unit tests for core/java_runs.c.
 */
#include "reichide/core/java_runs.h"
#include "reichide/core/util.h"

#include "rh_test.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

static void test_validation_and_crud(void) {
    RhJavaRuns *runs = rh_java_runs_new();
    RH_CHECK_INT_EQ(rh_java_runs_count(runs), 0);
    GError *error = NULL;
    RH_CHECK(!rh_java_runs_add(runs, " ", "com.example.Main", "", "", "", "",
                               &error));
    RH_CHECK(error != NULL);
    RH_CHECK_STR_EQ(error->message, "Configuration name is required");
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "", "", "", "", "", &error));
    RH_CHECK(error != NULL);
    RH_CHECK_STR_EQ(error->message, "Main class is required");
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "com..Main", "", "", "", "",
                               &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "1Bad", "", "", "", "", &error));
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "com.example.Main", "", "",
                               "/tmp", "BAD LINE", &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "com.example.Main", "", "",
                               "/tmp", "DUP=1\nDUP=2\n", &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(!rh_java_runs_add(runs, "Run", "com.example.Main", "", "",
                               "/tmp", "1BAD=1\n", &error));
    g_clear_error(&error);

    RH_CHECK(rh_java_runs_add(runs, "  App  ", " com.example.Main ",
                              " --port 8080 ", " -Xmx256m ",
                              " /work/app ",
                              "FOO=bar\n# comment\n\nEMPTY=\n", &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_java_runs_count(runs), 1);
    RhJavaRunView view;
    RH_CHECK(rh_java_runs_get(runs, 0, &view));
    RH_CHECK_STR_EQ(view.name, "App");
    RH_CHECK_STR_EQ(view.main_class, "com.example.Main");
    RH_CHECK_STR_EQ(view.args, "--port 8080");
    RH_CHECK_STR_EQ(view.vm_args, "-Xmx256m");
    RH_CHECK_STR_EQ(view.working_dir, "/work/app");
    RH_CHECK(strstr(view.env, "FOO=bar") != NULL);
    RH_CHECK(!rh_java_runs_get(runs, 1, &view));
    RH_CHECK(!rh_java_runs_get(NULL, 0, &view));

    RH_CHECK(!rh_java_runs_add(runs, "app", "com.example.Other", "", "", "",
                               "", &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);
    RH_CHECK(rh_java_runs_add(runs, "Nested", "Outer$Inner", "", "", "", "",
                              &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_java_runs_count(runs), 2);

    RH_CHECK(rh_java_runs_update(runs, 0, "APP", "com.example.Main2",
                                 "--debug", "-ea", "", "X=1", &error));
    RH_CHECK(rh_java_runs_get(runs, 0, &view));
    RH_CHECK_STR_EQ(view.name, "APP");
    RH_CHECK_STR_EQ(view.main_class, "com.example.Main2");
    RH_CHECK_STR_EQ(view.args, "--debug");
    RH_CHECK_STR_EQ(view.vm_args, "-ea");
    RH_CHECK_STR_EQ(view.working_dir, "");
    RH_CHECK_STR_EQ(view.env, "X=1");
    RH_CHECK(!rh_java_runs_update(runs, 9, "x", "A", "", "", "", "", &error));
    g_clear_error(&error);

    guint index = 99;
    RH_CHECK(rh_java_runs_find(runs, "app", &index));
    RH_CHECK_INT_EQ(index, 0);
    RH_CHECK(!rh_java_runs_find(runs, "missing", &index));
    RH_CHECK(rh_java_runs_remove(runs, 1));
    RH_CHECK_INT_EQ(rh_java_runs_count(runs), 1);
    RH_CHECK(!rh_java_runs_remove(runs, 1));
    rh_java_runs_free(runs);
}

static void test_parse_env_and_class(void) {
    char **keys = NULL;
    char **values = NULL;
    GError *error = NULL;
    RH_CHECK(rh_java_runs_parse_env(" A=1 \nB=two words\n# x\nC=\n",
                                    &keys, &values, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(keys[0], "A");
    RH_CHECK_STR_EQ(values[0], "1");
    RH_CHECK_STR_EQ(keys[1], "B");
    RH_CHECK_STR_EQ(values[1], "two words");
    RH_CHECK_STR_EQ(keys[2], "C");
    RH_CHECK_STR_EQ(values[2], "");
    RH_CHECK(keys[3] == NULL);
    g_strfreev(keys);
    g_strfreev(values);
    RH_CHECK(rh_java_runs_parse_env("", &keys, &values, &error));
    RH_CHECK(keys != NULL && keys[0] == NULL);
    g_strfreev(keys);
    g_strfreev(values);
    RH_CHECK(!rh_java_runs_parse_env("NOVALUE", NULL, NULL, &error));
    g_clear_error(&error);
    RH_CHECK(rh_java_runs_valid_main_class("com.example.Main"));
    RH_CHECK(rh_java_runs_valid_main_class("Outer$Inner"));
    RH_CHECK(!rh_java_runs_valid_main_class("com.example."));
    RH_CHECK(!rh_java_runs_valid_main_class("com.1Bad"));
}

static void test_save_load_clone(void) {
    char *dir = g_dir_make_tmp("rh-java-runs-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "nested", "java-run-configs.ini", NULL);
    RhJavaRuns *runs = rh_java_runs_new();
    RH_CHECK(rh_java_runs_load(runs, path, NULL));
    RH_CHECK_INT_EQ(rh_java_runs_count(runs), 0);
    GError *error = NULL;
    RH_CHECK(rh_java_runs_add(runs, "Server", "com.example.Server",
                              "--port 9", "-Xmx64m", "/tmp",
                              "MODE=dev\nDEBUG=1", &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_java_runs_add(runs, "Cli", "com.example.Cli", "", "", "", "",
                              &error));
    RH_CHECK(rh_java_runs_save(runs, path, &error));
    RH_CHECK(error == NULL);

    RhJavaRuns *loaded = rh_java_runs_new();
    RH_CHECK(rh_java_runs_load(loaded, path, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_java_runs_count(loaded), 2);
    RhJavaRunView view;
    RH_CHECK(rh_java_runs_get(loaded, 0, &view));
    RH_CHECK_STR_EQ(view.name, "Server");
    RH_CHECK_STR_EQ(view.main_class, "com.example.Server");
    RH_CHECK_STR_EQ(view.args, "--port 9");
    RH_CHECK_STR_EQ(view.vm_args, "-Xmx64m");
    RH_CHECK_STR_EQ(view.working_dir, "/tmp");
    RH_CHECK_STR_EQ(view.env, "MODE=dev\nDEBUG=1");

    RhJavaRuns *copy = rh_java_runs_clone(loaded);
    RH_CHECK_INT_EQ(rh_java_runs_count(copy), 2);
    RH_CHECK(rh_java_runs_remove(copy, 0));
    RH_CHECK_INT_EQ(rh_java_runs_count(loaded), 2);
    RH_CHECK_INT_EQ(rh_java_runs_count(copy), 1);

    RH_CHECK(rh_write_file_atomic(path, "[meta]\ncount=1\n", 16, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_java_runs_load(loaded, path, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK_INT_EQ(rh_java_runs_count(loaded), 0);

    rh_java_runs_free(copy);
    rh_java_runs_free(loaded);
    rh_java_runs_free(runs);
    g_remove(path);
    char *nested = g_build_filename(dir, "nested", NULL);
    g_rmdir(nested);
    g_free(nested);
    g_free(path);
    g_rmdir(dir);
    g_free(dir);
}

static void test_default_path(void) {
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    g_setenv("XDG_CONFIG_HOME", "/tmp/cfg-test", TRUE);
    char *path = rh_java_runs_default_path();
    RH_CHECK_STR_EQ(path, "/tmp/cfg-test/reichide/java-run-configs.ini");
    g_free(path);
    if (old_config != NULL) {
        g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    } else {
        g_unsetenv("XDG_CONFIG_HOME");
    }
    g_free(old_config);
}

RH_TEST_MAIN("java-runs", {
    RH_RUN(test_validation_and_crud);
    RH_RUN(test_parse_env_and_class);
    RH_RUN(test_save_load_clone);
    RH_RUN(test_default_path);
})
