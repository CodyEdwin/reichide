/*
 * reichide/tests/test_run_configs.c — unit tests for core/run_configs.c.
 */
#include "reichide/core/run_configs.h"
#include "reichide/core/util.h"

#include "rh_test.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

static void test_crud_and_validation(void) {
    RhRunConfigs *configs = rh_run_configs_new();
    RH_CHECK_INT_EQ(rh_run_configs_count(configs), 0);
    GError *error = NULL;
    RH_CHECK(!rh_run_configs_add(configs, " ", "build", "", &error));
    RH_CHECK(error != NULL);
    RH_CHECK_STR_EQ(error->message, "Configuration name is required");
    g_clear_error(&error);
    RH_CHECK(!rh_run_configs_add(configs, "Build", "  ", "", &error));
    RH_CHECK(error != NULL);
    RH_CHECK_STR_EQ(error->message, "At least one Gradle task is required");
    g_clear_error(&error);

    RH_CHECK(rh_run_configs_add(configs, "  Build  ", " build test ",
                                " --info ", &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_run_configs_count(configs), 1);
    RhRunConfigView view;
    RH_CHECK(rh_run_configs_get(configs, 0, &view));
    RH_CHECK_STR_EQ(view.name, "Build");
    RH_CHECK_STR_EQ(view.tasks, "build test");
    RH_CHECK_STR_EQ(view.args, "--info");
    RH_CHECK(!rh_run_configs_get(configs, 1, &view));
    RH_CHECK(!rh_run_configs_get(NULL, 0, &view));

    RH_CHECK(!rh_run_configs_add(configs, "build", "hello", "", &error));
    RH_CHECK(error != NULL);
    RH_CHECK(error->code == G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);

    RH_CHECK(rh_run_configs_add(configs, "Quick", "hello", "", &error));
    RH_CHECK_INT_EQ(rh_run_configs_count(configs), 2);
    RH_CHECK(!rh_run_configs_update(configs, 0, "QUICK", "build", "", &error));
    RH_CHECK(error != NULL);
    RH_CHECK(error->code == G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&error);
    /* Updating an entry with its own name is allowed (case change). */
    RH_CHECK(rh_run_configs_update(configs, 0, "BUILD", "build", "--offline",
                                   &error));
    RH_CHECK(rh_run_configs_get(configs, 0, &view));
    RH_CHECK_STR_EQ(view.name, "BUILD");
    RH_CHECK_STR_EQ(view.args, "--offline");
    RH_CHECK(!rh_run_configs_update(configs, 9, "x", "y", "", &error));
    g_clear_error(&error);

    guint index = 99;
    RH_CHECK(rh_run_configs_find(configs, "build", &index));
    RH_CHECK_INT_EQ(index, 0);
    RH_CHECK(!rh_run_configs_find(configs, "missing", &index));
    RH_CHECK(rh_run_configs_remove(configs, 1));
    RH_CHECK_INT_EQ(rh_run_configs_count(configs), 1);
    RH_CHECK(!rh_run_configs_remove(configs, 1));
    rh_run_configs_free(configs);
}

static void test_save_load_and_clone(void) {
    char *dir = g_dir_make_tmp("rh-run-configs-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "nested", "run-configs.ini", NULL);
    RhRunConfigs *configs = rh_run_configs_new();
    RH_CHECK(rh_run_configs_load(configs, path, NULL));
    RH_CHECK_INT_EQ(rh_run_configs_count(configs), 0);

    GError *error = NULL;
    RH_CHECK(rh_run_configs_add(configs, "Debug tests",
                                "test --tests *Foo", "--info --debug",
                                &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_run_configs_add(configs, "Build", "build", "", &error));
    RH_CHECK(rh_run_configs_save(configs, path, &error));
    RH_CHECK(error == NULL);

    RhRunConfigs *loaded = rh_run_configs_new();
    RH_CHECK(rh_run_configs_load(loaded, path, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_run_configs_count(loaded), 2);
    RhRunConfigView view;
    RH_CHECK(rh_run_configs_get(loaded, 0, &view));
    RH_CHECK_STR_EQ(view.name, "Debug tests");
    RH_CHECK_STR_EQ(view.tasks, "test --tests *Foo");
    RH_CHECK_STR_EQ(view.args, "--info --debug");
    RH_CHECK(rh_run_configs_get(loaded, 1, &view));
    RH_CHECK_STR_EQ(view.name, "Build");
    RH_CHECK_STR_EQ(view.tasks, "build");
    RH_CHECK_STR_EQ(view.args, "");

    RhRunConfigs *copy = rh_run_configs_clone(loaded);
    RH_CHECK_INT_EQ(rh_run_configs_count(copy), 2);
    RH_CHECK(rh_run_configs_remove(copy, 0));
    RH_CHECK_INT_EQ(rh_run_configs_count(loaded), 2);
    RH_CHECK_INT_EQ(rh_run_configs_count(copy), 1);

    /* Malformed file is rejected and leaves the list empty. */
    RH_CHECK(rh_write_file_atomic(path, "[meta]\ncount=1\n", 16, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!rh_run_configs_load(loaded, path, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK_INT_EQ(rh_run_configs_count(loaded), 0);

    rh_run_configs_free(copy);
    rh_run_configs_free(loaded);
    rh_run_configs_free(configs);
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
    char *path = rh_run_configs_default_path();
    RH_CHECK_STR_EQ(path, "/tmp/cfg-test/reichide/run-configs.ini");
    g_free(path);
    if (old_config != NULL) {
        g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    } else {
        g_unsetenv("XDG_CONFIG_HOME");
    }
    g_free(old_config);
}

RH_TEST_MAIN("run-configs", {
    RH_RUN(test_crud_and_validation);
    RH_RUN(test_save_load_and_clone);
    RH_RUN(test_default_path);
})
