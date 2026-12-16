/*
 * reichide/tests/test_projects.c — unit tests for core/projects.c.
 */
#include "reichide/core/projects.h"

#include "reichide/core/util.h"
#include "rh_test.h"

#include <glib/gstdio.h>
#include <string.h>

static void test_detection_and_discovery(void) {
    GError *error = NULL;
    char *ws = g_dir_make_tmp("rh-projects-XXXXXX", &error);
    RH_CHECK(ws != NULL);
    rh_test_write(ws, "app/build.gradle", "plugins {}\n");
    rh_test_write(ws, "app/settings.gradle", "rootProject.name = 'app'\n");
    rh_test_write(ws, "lib/.project", "<projectDescription/>\n");
    rh_test_write(ws, "lib/src/Main.java", "class Main {}\n");
    rh_test_write(ws, "mvn/pom.xml", "<project/>\n");
    rh_test_write(ws, "notes/readme.txt", "text\n");
    rh_test_write(ws, ".hidden/build.gradle", "ignored\n");
    rh_test_write(ws, "build/build.gradle", "ignored child build dir\n");
    char *app = g_build_filename(ws, "app", NULL);
    char *lib = g_build_filename(ws, "lib", NULL);
    char *mvn = g_build_filename(ws, "mvn", NULL);
    char *notes = g_build_filename(ws, "notes", NULL);
    RH_CHECK(rh_projects_is_project_dir(app));
    RH_CHECK(rh_projects_is_project_dir(lib));
    RH_CHECK(rh_projects_is_project_dir(mvn));
    RH_CHECK(!rh_projects_is_project_dir(notes));
    RH_CHECK(!rh_projects_is_project_dir(NULL));
    char *missing = g_build_filename(ws, "missing", NULL);
    RH_CHECK(!rh_projects_is_project_dir(missing));
    g_free(missing);

    RhProjectList *list = rh_projects_new();
    RH_CHECK_INT_EQ(rh_projects_count(list), 0);
    RH_CHECK(rh_projects_get_active(list) == NULL);
    RH_CHECK(rh_projects_get_first(list) == NULL);
    RH_CHECK(rh_projects_get_path(list, 0) == NULL);
    RH_CHECK(rh_projects_get_name(list, 0) == NULL);
    RH_CHECK(rh_projects_remove(list, ws, "app") == FALSE);

    guint added = rh_projects_discover(list, ws);
    RH_CHECK_INT_EQ(added, 3);
    RH_CHECK_INT_EQ(rh_projects_count(list), 3);
    /* Deterministic alphabetical discovery: app, lib, mvn. */
    RH_CHECK_STR_EQ(rh_projects_get_name(list, 0), "app");
    RH_CHECK_STR_EQ(rh_projects_get_name(list, 1), "lib");
    RH_CHECK_STR_EQ(rh_projects_get_name(list, 2), "mvn");
    char *app_canon = g_canonicalize_filename(app, NULL);
    char *lib_canon = g_canonicalize_filename(lib, NULL);
    RH_CHECK_STR_EQ(rh_projects_get_path(list, 0), app_canon);
    RH_CHECK_STR_EQ(rh_projects_get_path(list, 1), lib_canon);
    RH_CHECK(rh_projects_get_active(list) == NULL);
    RH_CHECK_INT_EQ(rh_projects_discover(list, ws), 0); /* idempotent */

    RH_CHECK(rh_projects_set_active(list, ws, "lib"));
    RH_CHECK_STR_EQ(rh_projects_get_active(list), lib_canon);
    RH_CHECK(rh_projects_set_active(list, ws, app_canon));
    RH_CHECK_STR_EQ(rh_projects_get_active(list), app_canon);
    RH_CHECK(!rh_projects_set_active(list, ws, notes));
    RH_CHECK_STR_EQ(rh_projects_get_active(list), app_canon);
    RH_CHECK(rh_projects_set_active(list, ws, NULL));
    RH_CHECK(rh_projects_get_active(list) == NULL);

    /* Removing a project drops its active selection; removing others works. */
    RH_CHECK(rh_projects_set_active(list, ws, "lib"));
    RH_CHECK(rh_projects_remove(list, ws, "lib"));
    RH_CHECK(rh_projects_get_active(list) == NULL);
    RH_CHECK_INT_EQ(rh_projects_count(list), 2);
    RH_CHECK(!rh_projects_remove(list, ws, "lib"));

    rh_projects_free(list);
    g_free(app_canon);
    g_free(lib_canon);
    g_free(app);
    g_free(lib);
    g_free(mvn);
    g_free(notes);
    rh_test_remove_tree(ws);
    g_free(ws);
}

static void test_persistence_and_external(void) {
    GError *error = NULL;
    char *ws = g_dir_make_tmp("rh-projects-save-XXXXXX", &error);
    char *ext_parent = g_dir_make_tmp("rh-projects-ext-XXXXXX", &error);
    RH_CHECK(ws != NULL && ext_parent != NULL);
    rh_test_write(ws, "alpha/build.gradle", "plugins {}\n");
    rh_test_write(ext_parent, "outside/.project", "<projectDescription/>\n");
    char *outside = g_build_filename(ext_parent, "outside", NULL);
    char *outside_canon = g_canonicalize_filename(outside, NULL);

    RhProjectList *list = rh_projects_new();
    RH_CHECK(rh_projects_load(list, ws, &error)); /* missing file = empty */
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_projects_count(list), 0);
    RH_CHECK(rh_projects_add(list, ws, "alpha", &error));
    RH_CHECK(rh_projects_add(list, ws, "alpha/", &error)); /* canonical dup */
    RH_CHECK_INT_EQ(rh_projects_count(list), 1);
    RH_CHECK(rh_projects_add(list, ws, outside, &error));
    RH_CHECK_INT_EQ(rh_projects_count(list), 2);
    char *missing = g_build_filename(ws, "nope", NULL);
    RH_CHECK(!rh_projects_add(list, ws, missing, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    char *file = g_build_filename(ws, "alpha", "build.gradle", NULL);
    RH_CHECK(!rh_projects_add(list, ws, file, &error));
    g_clear_error(&error);
    RH_CHECK(rh_projects_set_active(list, ws, outside));
    RH_CHECK(rh_projects_save(list, ws, &error));
    RH_CHECK(error == NULL);

    char *ini_path = g_build_filename(ws, ".reichide", "projects.ini", NULL);
    char *ini = NULL;
    gsize ini_len = 0;
    RH_CHECK(rh_read_file(ini_path, &ini, &ini_len, &error));
    RH_CHECK(strstr(ini, "path0=alpha") != NULL);
    RH_CHECK(strstr(ini, outside_canon) != NULL);
    RH_CHECK(strstr(ini, "active=") != NULL);
    g_free(ini);

    RhProjectList *loaded = rh_projects_new();
    RH_CHECK(rh_projects_load(loaded, ws, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_projects_count(loaded), 2);
    /* Canonical workspace path stored when ws comes from mkdtemp canonical. */
    char *alpha_canon = g_build_filename(ws, "alpha", NULL);
    RH_CHECK_STR_EQ(rh_projects_get_path(loaded, 0), alpha_canon);
    RH_CHECK_STR_EQ(rh_projects_get_path(loaded, 1), outside_canon);
    RH_CHECK_STR_EQ(rh_projects_get_active(loaded), outside_canon);
    g_free(alpha_canon);

    /* Stale active and missing entries are ignored on load. */
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, "projects", "count", 3);
    g_key_file_set_string(kf, "projects", "path0", "alpha");
    g_key_file_set_string(kf, "projects", "path1", "gone");
    g_key_file_set_string(kf, "projects", "path2", "alpha");
    g_key_file_set_string(kf, "meta", "active", "gone");
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    g_key_file_free(kf);
    RH_CHECK(g_file_set_contents(ini_path, data, (gssize)len, NULL));
    g_free(data);
    RhProjectList *filtered = rh_projects_new();
    RH_CHECK(rh_projects_load(filtered, ws, &error));
    RH_CHECK_INT_EQ(rh_projects_count(filtered), 1);
    RH_CHECK(rh_projects_get_active(filtered) == NULL);
    rh_projects_free(filtered);

    /* Malformed registry reports an error and leaves the list empty. */
    RH_CHECK(g_file_set_contents(ini_path, "not a keyfile\n[[[", -1, NULL));
    RhProjectList *bad = rh_projects_new();
    RH_CHECK(rh_projects_add(bad, ws, "alpha", &error));
    error = NULL;
    RH_CHECK(!rh_projects_load(bad, ws, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK_INT_EQ(rh_projects_count(bad), 0);
    rh_projects_free(bad);

    RH_CHECK(!rh_projects_save(list, NULL, &error));
    g_clear_error(&error);
    RH_CHECK(!rh_projects_save(list, "", &error));
    g_clear_error(&error);

    rh_projects_free(list);
    rh_projects_free(loaded);
    g_free(ini_path);
    g_free(file);
    g_free(missing);
    g_free(outside_canon);
    g_free(outside);
    rh_test_remove_tree(ws);
    rh_test_remove_tree(ext_parent);
    g_free(ws);
    g_free(ext_parent);
}

static void test_workspace_project_root(void) {
    GError *error = NULL;
    char *ws = g_dir_make_tmp("rh-projects-root-XXXXXX", &error);
    RH_CHECK(ws != NULL);
    rh_test_write(ws, "build.gradle", "plugins { id 'java' }\n");
    rh_test_write(ws, "sub/build.gradle", "plugins {}\n");
    RhProjectList *list = rh_projects_new();
    guint added = rh_projects_discover(list, ws);
    RH_CHECK_INT_EQ(added, 2);
    char *ws_canon = g_canonicalize_filename(ws, NULL);
    char *sub = g_build_filename(ws, "sub", NULL);
    RH_CHECK_STR_EQ(rh_projects_get_path(list, 0), ws_canon);
    RH_CHECK_STR_EQ(rh_projects_get_path(list, 1), sub);
    RH_CHECK(rh_projects_set_active(list, ws, ws_canon));
    RH_CHECK(rh_projects_save(list, ws, &error));
    char *ini = NULL;
    char *ini_path = g_build_filename(ws, ".reichide", "projects.ini", NULL);
    RH_CHECK(rh_read_file(ini_path, &ini, NULL, &error));
    RH_CHECK(strstr(ini, "path0=.") != NULL);
    RH_CHECK(strstr(ini, "active=.") != NULL);
    g_free(ini);
    g_free(ini_path);
    RhProjectList *reloaded = rh_projects_new();
    RH_CHECK(rh_projects_load(reloaded, ws, &error));
    RH_CHECK_INT_EQ(rh_projects_count(reloaded), 2);
    RH_CHECK_STR_EQ(rh_projects_get_path(reloaded, 0), ws_canon);
    RH_CHECK_STR_EQ(rh_projects_get_active(reloaded), ws_canon);
    rh_projects_free(reloaded);
    rh_projects_free(list);
    rh_test_remove_tree(ws);
    g_free(ws_canon);
    g_free(sub);
    g_free(ws);
}

RH_TEST_MAIN("projects", {
    RH_RUN(test_detection_and_discovery);
    RH_RUN(test_persistence_and_external);
    RH_RUN(test_workspace_project_root);
})
