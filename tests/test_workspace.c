/*
 * reichide/tests/test_workspace.c — unit tests for core/workspace.c.
 */
#include "reichide/core/workspace.h"
#include "reichide/core/util.h"

#include "rh_test.h"

#include <glib/gstdio.h>
#include <unistd.h>

static void build_tree(const char *root) {
    rh_test_write(root, "src/main/java/App.java", "class App {}\n");
    rh_test_write(root, "src/main/README.md", "# readme\n");
    rh_test_write(root, "build/generated.txt", "ignored\n");
    rh_test_write(root, "out/x.txt", "ignored\n");
    rh_test_write(root, "node_modules/pkg/index.js", "ignored\n");
    rh_test_write(root, ".git/HEAD", "ref\n");
    rh_test_write(root, ".env", "SECRET=1\n");
    rh_test_write(root, "zeta.txt", "z\n");
    rh_test_write(root, "Alpha.txt", "a\n");
    g_mkdir_with_parents(g_build_filename(root, "empty_dir", NULL), 0755);
}

static void test_scan_default(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-ws-XXXXXX", &error);
    RH_CHECK(root != NULL);
    build_tree(root);
    char *link_path = g_build_filename(root, "link_to_src", NULL);
    RH_CHECK(symlink("src", link_path) == 0);

    RhScanOptions opts = rh_scan_options_default();
    RhNode *tree = rh_workspace_scan(root, &opts, &error);
    RH_CHECK(tree != NULL);
    RH_CHECK(rh_node_is_dir(tree));
    RH_CHECK_STR_EQ(rh_node_name(tree), rh_path_basename(root));
    RH_CHECK(g_path_is_absolute(rh_node_path(tree)));

    GPtrArray *children = rh_node_children(tree);
    /* dirs first: empty_dir, src, then case-folded leaves Alpha.txt,
     * link_to_src (symlink), zeta.txt */
    RH_CHECK_INT_EQ(children->len, 5);
    RH_CHECK_STR_EQ(rh_node_name(g_ptr_array_index(children, 0)),
                    "empty_dir");
    RH_CHECK_STR_EQ(rh_node_name(g_ptr_array_index(children, 1)), "src");
    RH_CHECK_STR_EQ(rh_node_name(g_ptr_array_index(children, 2)), "Alpha.txt");
    RH_CHECK_STR_EQ(rh_node_name(g_ptr_array_index(children, 3)),
                    "link_to_src");
    RH_CHECK_INT_EQ(rh_node_kind(g_ptr_array_index(children, 3)),
                    RH_NODE_SYMLINK);
    RH_CHECK_STR_EQ(rh_node_name(g_ptr_array_index(children, 4)), "zeta.txt");
    RH_CHECK_INT_EQ(rh_node_size(g_ptr_array_index(children, 2)), 2);

    /* Directories never expanded for symlinks; hidden + ignored dirs absent. */
    RH_CHECK(rh_node_find_child(tree, ".git") == NULL);
    RH_CHECK(rh_node_find_child(tree, "build") == NULL);
    RH_CHECK(rh_node_find_child(tree, "out") == NULL);
    RH_CHECK(rh_node_find_child(tree, "node_modules") == NULL);
    RH_CHECK(rh_node_find_child(tree, ".env") == NULL);
    RhNode *link = rh_node_find_child(tree, "link_to_src");
    RH_CHECK(link != NULL);
    RH_CHECK(rh_node_children(link) == NULL);
    RH_CHECK(!rh_node_is_dir(link));

    RhNode *src = rh_node_find_child(tree, "src");
    RH_CHECK(src != NULL);
    RhNode *main = rh_node_find_child(src, "main");
    RH_CHECK(main != NULL);
    RhNode *java = rh_node_find_child(main, "java");
    RH_CHECK(java != NULL);
    RhNode *app = rh_node_find_child(java, "App.java");
    RH_CHECK(app != NULL);
    RH_CHECK_INT_EQ(rh_node_kind(app), RH_NODE_FILE);
    RH_CHECK(rh_node_size(app) > 0);
    RH_CHECK(rh_node_mtime(app) > 0);

    rh_workspace_free(tree);
    g_free(link_path);
    rh_test_remove_tree(root);
    g_free(root);
}

static void test_scan_hidden(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-ws-hidden-XXXXXX", &error);
    RH_CHECK(root != NULL);
    build_tree(root);
    RhScanOptions opts = {.show_hidden = TRUE};
    RhNode *tree = rh_workspace_scan(root, &opts, &error);
    RH_CHECK(tree != NULL);
    RH_CHECK(rh_node_find_child(tree, ".env") != NULL);
    RH_CHECK(rh_node_find_child(tree, ".git") == NULL); /* VCS always ignored */
    rh_workspace_free(tree);
    rh_test_remove_tree(root);
    g_free(root);
}

static void test_errors(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-ws-err-XXXXXX", &error);
    RH_CHECK(root != NULL);
    char *missing = g_build_filename(root, "missing", NULL);
    RH_CHECK(rh_workspace_scan(missing, NULL, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    char *file = g_build_filename(root, "plain.txt", NULL);
    RH_CHECK(g_file_set_contents(file, "x", 1, NULL));
    error = NULL;
    RH_CHECK(rh_workspace_scan(file, NULL, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    RH_CHECK(rh_workspace_is_ignored_dir("build"));
    RH_CHECK(rh_workspace_is_ignored_dir(".git"));
    RH_CHECK(rh_workspace_is_ignored_dir(".reichide"));
    RH_CHECK(!rh_workspace_is_ignored_dir("src"));
    RH_CHECK(!rh_workspace_is_ignored_dir(NULL));

    g_free(missing);
    g_free(file);
    rh_test_remove_tree(root);
    g_free(root);
}

static void test_null_safety(void) {
    RH_CHECK_STR_EQ(rh_node_name(NULL), "");
    RH_CHECK_STR_EQ(rh_node_path(NULL), "");
    RH_CHECK_INT_EQ(rh_node_kind(NULL), RH_NODE_FILE);
    RH_CHECK(!rh_node_is_dir(NULL));
    RH_CHECK_INT_EQ(rh_node_size(NULL), 0);
    RH_CHECK_INT_EQ(rh_node_mtime(NULL), 0);
    RH_CHECK(rh_node_children(NULL) == NULL);
    RH_CHECK(rh_node_find_child(NULL, "x") == NULL);
    RH_CHECK(rh_node_find_child(NULL, NULL) == NULL);
    rh_workspace_free(NULL);
}

RH_TEST_MAIN("workspace", {
    RH_RUN(test_scan_default);
    RH_RUN(test_scan_hidden);
    RH_RUN(test_errors);
    RH_RUN(test_null_safety);
})
