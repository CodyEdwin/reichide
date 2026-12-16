/*
 * reichide/tests/test_fileops.c — unit tests for core/fileops.c.
 */
#include "reichide/core/fileops.h"

#include "rh_test.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

static void expect_error(GError *error, GIOErrorEnum code, const char *message) {
    RH_CHECK(error != NULL);
    RH_CHECK_INT_EQ(error->code, code);
    if (message != NULL) {
        RH_CHECK_STR_EQ(error->message, message);
    }
    g_clear_error(&error);
}

static void test_validate_name(void) {
    GError *error = NULL;
    RH_CHECK(rh_fileops_validate_name("Main.java", &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_fileops_validate_name("folder name", NULL));
    RH_CHECK(!rh_fileops_validate_name(NULL, &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT, "Name is required");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT, "Name is required");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name(".", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name cannot be '.' or '..'");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("..", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name cannot be '.' or '..'");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("a/b", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name cannot contain path separators");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("a\\b", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name cannot contain path separators");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("bad\nname", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name cannot contain control characters");
    error = NULL;
    RH_CHECK(!rh_fileops_validate_name("\xFF", &error));
    expect_error(error, G_IO_ERROR_INVALID_ARGUMENT,
                 "Name must be valid UTF-8");
}

static void test_path_within(void) {
    RH_CHECK(rh_fileops_path_within("/a/b", "/a/b"));
    RH_CHECK(rh_fileops_path_within("/a/b", "/a/b/c/d.txt"));
    RH_CHECK(!rh_fileops_path_within("/a/b", "/a/bc"));
    RH_CHECK(!rh_fileops_path_within("/a/b", "/a"));
    RH_CHECK(rh_fileops_path_within("/", "/anything"));
    RH_CHECK(!rh_fileops_path_within("", "/anything"));
    RH_CHECK(!rh_fileops_path_within("/a", NULL));
    /* Lexical canonicalization removes . and .. components. */
    RH_CHECK(rh_fileops_path_within("/a/b", "/a/b/c/../d"));
    RH_CHECK(!rh_fileops_path_within("/a/b", "/a/b/../c"));
}

static void test_create_and_rename(void) {
    char *dir = g_dir_make_tmp("rh-fileops-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *file = g_build_filename(dir, "New.java", NULL);
    char *folder = g_build_filename(dir, "src", NULL);
    char *nested = g_build_filename(folder, "Nested.java", NULL);
    char *renamed = g_build_filename(dir, "Renamed.java", NULL);
    char *folder2 = g_build_filename(dir, "src2", NULL);
    GError *error = NULL;

    RH_CHECK(rh_fileops_create_file(file, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(g_file_test(file, G_FILE_TEST_IS_REGULAR));
    RH_CHECK(!rh_fileops_create_file(file, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);

    RH_CHECK(rh_fileops_create_dir(folder, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(g_file_test(folder, G_FILE_TEST_IS_DIR));
    RH_CHECK(!rh_fileops_create_dir(folder, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);

    RH_CHECK(rh_fileops_rename(file, renamed, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!g_file_test(file, G_FILE_TEST_EXISTS));
    RH_CHECK(g_file_test(renamed, G_FILE_TEST_IS_REGULAR));
    RH_CHECK(rh_fileops_rename(renamed, renamed, &error));

    RH_CHECK(rh_fileops_create_file(nested, &error));
    /* Rename folder, then check nested file moved and destination collision
     * is rejected without clobbering the existing file. */
    RH_CHECK(rh_fileops_rename(folder, folder2, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!g_file_test(folder, G_FILE_TEST_EXISTS));
    RH_CHECK(g_file_test(folder2, G_FILE_TEST_IS_DIR));
    RH_CHECK(!rh_fileops_rename(renamed, folder2, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_EXISTS);
    g_clear_error(&error);

    RH_CHECK(rh_fileops_delete(folder2, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!g_file_test(folder2, G_FILE_TEST_EXISTS));
    RH_CHECK(rh_fileops_delete(renamed, &error));
    RH_CHECK(!rh_fileops_delete(renamed, &error));
    RH_CHECK(error != NULL && error->code == G_IO_ERROR_NOT_FOUND);
    g_clear_error(&error);
    RH_CHECK(!rh_fileops_delete("/", &error));
    g_clear_error(&error);

    g_free(nested);
    g_free(folder2);
    g_free(renamed);
    g_free(folder);
    g_free(file);
    g_rmdir(dir);
    g_free(dir);
}

static void test_delete_does_not_follow_symlinks(void) {
    char *dir = g_dir_make_tmp("rh-fileops-link-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *outside_dir = g_dir_make_tmp("rh-fileops-out-XXXXXX", NULL);
    RH_CHECK(outside_dir != NULL);
    char *outside_file = g_build_filename(outside_dir, "keep.txt", NULL);
    GError *error = NULL;
    RH_CHECK(rh_fileops_create_file(outside_file, &error));
    RH_CHECK(error == NULL);

    char *tree = g_build_filename(dir, "tree", NULL);
    RH_CHECK(rh_fileops_create_dir(tree, &error));
    char *link_path = g_build_filename(tree, "link", NULL);
    RH_CHECK(symlink(outside_file, link_path) == 0);
    RH_CHECK(rh_fileops_delete(tree, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(!g_file_test(tree, G_FILE_TEST_EXISTS));
    RH_CHECK(g_file_test(outside_file, G_FILE_TEST_IS_REGULAR));

    g_free(link_path);
    g_free(tree);
    g_free(outside_file);
    g_rmdir(outside_dir);
    g_free(outside_dir);
    g_rmdir(dir);
    g_free(dir);
}

RH_TEST_MAIN("fileops", {
    RH_RUN(test_validate_name);
    RH_RUN(test_path_within);
    RH_RUN(test_create_and_rename);
    RH_RUN(test_delete_does_not_follow_symlinks);
})
