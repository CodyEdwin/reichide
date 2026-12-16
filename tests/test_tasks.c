#include "reichide/core/tasks.h"
#include "rh_test.h"

static void test_scan_text(void) {
    const char *text =
        "void f() {\n"
        "  // TODO: fix this\n"
        "  int TODOs = 0;\n"
        "  /* FIXME handle edge */\n"
        "  String s = \"HACK: maybe\";\n"
        "  // XXX\n"
        "}\n";
    GPtrArray *markers = rh_tasks_scan_text(text, "/tmp/A.java");
    RH_CHECK(markers != NULL);
    RH_CHECK_INT_EQ(markers->len, 4);
    RhTaskMarker *m = g_ptr_array_index(markers, 0);
    RH_CHECK_STR_EQ(m->tag, "TODO");
    RH_CHECK_STR_EQ(m->message, "fix this");
    RH_CHECK_INT_EQ(m->line, 2);
    RH_CHECK_INT_EQ(m->column, 6);
    RH_CHECK_STR_EQ(m->path, "/tmp/A.java");
    m = g_ptr_array_index(markers, 1);
    RH_CHECK_STR_EQ(m->tag, "FIXME");
    RH_CHECK_STR_EQ(m->message, "handle edge");
    RH_CHECK_INT_EQ(m->line, 4);
    m = g_ptr_array_index(markers, 2);
    RH_CHECK_STR_EQ(m->tag, "HACK");
    RH_CHECK_STR_EQ(m->message, "maybe\";");
    m = g_ptr_array_index(markers, 3);
    RH_CHECK_STR_EQ(m->tag, "XXX");
    RH_CHECK_STR_EQ(m->message, "");
    g_ptr_array_unref(markers);
}

static void test_scan_root(void) {
    char *root = g_dir_make_tmp("rh-tasks-XXXXXX", NULL);
    RH_CHECK(root != NULL);
    rh_test_write(root, "src/A.java", "// TODO first\nclass A {}\n");
    rh_test_write(root, "README.md", "FIXME: docs\n");
    rh_test_write(root, "build/B.java", "// TODO ignored dir\n");
    rh_test_write(root, "bin.dat", "a\0TODO binary");
    GError *error = NULL;
    GPtrArray *markers = rh_tasks_scan_root(root, FALSE, 0, &error);
    RH_CHECK(markers != NULL);
    RH_CHECK_INT_EQ(markers->len, 2);
    g_ptr_array_unref(markers);
    markers = rh_tasks_scan_root(root, FALSE, 1, &error);
    RH_CHECK_INT_EQ(markers->len, 1);
    g_ptr_array_unref(markers);
    RH_CHECK(rh_tasks_scan_root("/nonexistent-rh-task", FALSE, 0, &error) ==
             NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    rh_test_remove_tree(root);
    g_free(root);
}

RH_TEST_MAIN("tasks", {
    RH_RUN(test_scan_text);
    RH_RUN(test_scan_root);
})
