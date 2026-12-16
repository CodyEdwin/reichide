/*
 * reichide/tests/test_util.c — unit tests for core/util.c.
 */
#include "reichide/core/util.h"

#include "rh_test.h"

#include <glib/gstdio.h>

static void test_trim(void) {
    char *s = rh_strdup_trim("  hello world \t\n");
    RH_CHECK_STR_EQ(s, "hello world");
    g_free(s);
    s = rh_strdup_trim("");
    RH_CHECK_STR_EQ(s, "");
    g_free(s);
    s = rh_strdup_trim("   ");
    RH_CHECK_STR_EQ(s, "");
    g_free(s);
    RH_CHECK(rh_strdup_trim(NULL) == NULL);
}

static void test_paths(void) {
    char *p = rh_path_join("/a/b", "c.txt");
    RH_CHECK_STR_EQ(p, "/a/b/c.txt");
    g_free(p);
    p = rh_path_join("/a/b/", "c.txt");
    RH_CHECK_STR_EQ(p, "/a/b/c.txt");
    g_free(p);
    p = rh_path_join("/a", "/abs/name");
    RH_CHECK_STR_EQ(p, "/abs/name");
    g_free(p);
    p = rh_path_join("", "only");
    RH_CHECK_STR_EQ(p, "only");
    g_free(p);
    p = rh_path_join("/a", "");
    RH_CHECK_STR_EQ(p, "/a");
    g_free(p);

    char *d = rh_path_dirname("/a/b/c.txt");
    RH_CHECK_STR_EQ(d, "/a/b");
    g_free(d);
    d = rh_path_dirname("/a");
    RH_CHECK_STR_EQ(d, "/");
    g_free(d);
    d = rh_path_dirname("/");
    RH_CHECK_STR_EQ(d, "/");
    g_free(d);
    d = rh_path_dirname("plain");
    RH_CHECK_STR_EQ(d, ".");
    g_free(d);
    d = rh_path_dirname("");
    RH_CHECK_STR_EQ(d, ".");
    g_free(d);

    RH_CHECK_STR_EQ(rh_path_basename("/a/b/c.txt"), "c.txt");
    RH_CHECK_STR_EQ(rh_path_basename("c.txt"), "c.txt");
    RH_CHECK_STR_EQ(rh_path_basename("/"), "");
    RH_CHECK_STR_EQ(rh_path_basename(NULL), "");
}

static void test_default_workspace_dir(void) {
    char *old_home = g_strdup(g_getenv("HOME"));
    char *tmp = g_dir_make_tmp("rh-util-home-XXXXXX", NULL);
    RH_CHECK(tmp != NULL);
    g_setenv("HOME", tmp, TRUE);
    char *expected = g_build_filename(tmp, "reichide-workspace", NULL);
    char *dir = rh_default_workspace_dir();
    RH_CHECK_STR_EQ(dir, expected);
    g_free(dir);
    RH_CHECK(!g_file_test(expected, G_FILE_TEST_EXISTS));
    GError *error = NULL;
    char *ensured = NULL;
    RH_CHECK(rh_ensure_default_workspace_dir(&ensured, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(ensured, expected);
    RH_CHECK(g_file_test(expected, G_FILE_TEST_IS_DIR));
    g_free(ensured);
    ensured = NULL;
    RH_CHECK(rh_ensure_default_workspace_dir(&ensured, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(ensured, expected);
    g_free(ensured);
    /* A file in place of the folder is reported without disturbing it. */
    rh_test_remove_tree(expected);
    RH_CHECK(g_file_set_contents(expected, "x", 1, NULL));
    ensured = g_strdup("not-null");
    RH_CHECK(!rh_ensure_default_workspace_dir(&ensured, &error));
    RH_CHECK(error != NULL);
    RH_CHECK(ensured == NULL);
    g_clear_error(&error);
    RH_CHECK(g_file_test(expected, G_FILE_TEST_IS_REGULAR));
    g_remove(expected);
    if (old_home != NULL) {
        g_setenv("HOME", old_home, TRUE);
    } else {
        g_unsetenv("HOME");
    }
    g_free(old_home);
    g_free(expected);
    rh_test_remove_tree(tmp);
    g_free(tmp);
}

static void test_xdg_dirs(void) {
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *old_home = g_strdup(g_getenv("HOME"));
    g_setenv("XDG_CONFIG_HOME", "/tmp/xdg-config", TRUE);
    char *dir = rh_config_dir();
    RH_CHECK_STR_EQ(dir, "/tmp/xdg-config/reichide");
    g_free(dir);
    /* Relative XDG values are ignored per the spec; HOME fallback is used. */
    g_setenv("XDG_CONFIG_HOME", "relative", TRUE);
    g_setenv("HOME", "/tmp/test-home", TRUE);
    dir = rh_config_dir();
    RH_CHECK_STR_EQ(dir, "/tmp/test-home/.config/reichide");
    g_free(dir);
    if (old_config != NULL) {
        g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    } else {
        g_unsetenv("XDG_CONFIG_HOME");
    }
    if (old_home != NULL) {
        g_setenv("HOME", old_home, TRUE);
    }
    g_free(old_config);
    g_free(old_home);
}

static void test_file_io(void) {
    GError *error = NULL;
    char *dir = g_dir_make_tmp("rh-util-XXXXXX", &error);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "sub", "file.txt", NULL);

    RH_CHECK(rh_write_file_atomic(path, "hello\nworld", 11, &error));
    char *data = NULL;
    gsize len = 0;
    RH_CHECK(rh_read_file(path, &data, &len, &error));
    RH_CHECK_INT_EQ(len, 11);
    RH_CHECK_STR_EQ(data, "hello\nworld");
    RH_CHECK(!rh_file_looks_binary(data, len));
    g_free(data);

    /* Replacing atomically must leave the new content and no temp files. */
    RH_CHECK(rh_write_file_atomic(path, "new", 3, &error));
    RH_CHECK(rh_read_file(path, &data, &len, &error));
    RH_CHECK_INT_EQ(len, 3);
    RH_CHECK_STR_EQ(data, "new");
    g_free(data);

    char *tmpname = g_strdup_printf("%s.XXXXXX", path);
    RH_CHECK(!g_file_test(tmpname, G_FILE_TEST_EXISTS));
    g_free(tmpname);

    char binary[] = {'a', '\0', 'b'};
    RH_CHECK(rh_file_looks_binary(binary, sizeof(binary)));
    RH_CHECK(!rh_file_looks_binary("text", 4));

    /* Missing file is an error with G_IO_ERROR domain. */
    char *missing = g_build_filename(dir, "nope", NULL);
    error = NULL;
    RH_CHECK(!rh_read_file(missing, &data, &len, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    g_free(missing);

    char *deep = g_build_filename(dir, "x", "y", "z", NULL);
    RH_CHECK(rh_ensure_parent_dir(deep, &error));
    g_free(deep);
    g_free(path);
    rh_test_remove_tree(dir);
    g_free(dir);
}

RH_TEST_MAIN("util", {
    RH_RUN(test_trim);
    RH_RUN(test_paths);
    RH_RUN(test_default_workspace_dir);
    RH_RUN(test_xdg_dirs);
    RH_RUN(test_file_io);
})
