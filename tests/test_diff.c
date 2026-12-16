#include "reichide/core/diff.h"
#include "rh_test.h"

static void test_diff_basic(void) {
    GPtrArray *lines = rh_diff_lines("a\nb\nc\n", "a\nx\nc\nd\n");
    RH_CHECK(lines != NULL);
    int added = 0;
    int removed = 0;
    rh_diff_counts(lines, &added, &removed);
    RH_CHECK_INT_EQ(added, 2);
    RH_CHECK_INT_EQ(removed, 1);
    gboolean saw_delete_b = FALSE;
    gboolean saw_insert_x = FALSE;
    gboolean saw_insert_d = FALSE;
    for (guint i = 0; i < lines->len; i++) {
        RhDiffLine *line = g_ptr_array_index(lines, i);
        if (line->kind == RH_DIFF_DELETE) {
            RH_CHECK_STR_EQ(line->text, "b");
            RH_CHECK_INT_EQ(line->old_line, 2);
            saw_delete_b = TRUE;
        } else if (line->kind == RH_DIFF_INSERT) {
            if (g_strcmp0(line->text, "x") == 0) {
                RH_CHECK_INT_EQ(line->new_line, 2);
                saw_insert_x = TRUE;
            } else if (g_strcmp0(line->text, "d") == 0) {
                RH_CHECK_INT_EQ(line->new_line, 4);
                saw_insert_d = TRUE;
            }
        } else {
            RH_CHECK(line->old_line > 0 && line->new_line > 0);
        }
    }
    RH_CHECK(saw_delete_b && saw_insert_x && saw_insert_d);
    rh_diff_free(lines);
}

static void test_diff_empty_and_equal(void) {
    GPtrArray *lines = rh_diff_lines("", "");
    RH_CHECK_INT_EQ(lines->len, 0);
    rh_diff_free(lines);
    lines = rh_diff_lines("one\ntwo", "one\ntwo\nthree\n");
    int added = 0, removed = 0;
    rh_diff_counts(lines, &added, &removed);
    RH_CHECK_INT_EQ(added, 1);
    RH_CHECK_INT_EQ(removed, 0);
    rh_diff_free(lines);
}

RH_TEST_MAIN("diff", {
    RH_RUN(test_diff_basic);
    RH_RUN(test_diff_empty_and_equal);
})
