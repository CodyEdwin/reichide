#include "reichide/core/multicursor.h"
#include "rh_test.h"

static void test_insert(void) {
    int pos[] = {0, 2, 4};
    int out[] = {0, 0, 0};
    char *text = rh_multicursor_insert("abcd", pos, 3, "X", out);
    RH_CHECK_STR_EQ(text, "XabXcdX");
    RH_CHECK_INT_EQ(out[0], 1);
    RH_CHECK_INT_EQ(out[1], 4);
    RH_CHECK_INT_EQ(out[2], 7);
    g_free(text);

    /* Multi-byte characters count as one cursor column. */
    int pos2[] = {1};
    int out2[] = {0};
    text = rh_multicursor_insert("héllo", pos2, 1, "!", out2);
    RH_CHECK_STR_EQ(text, "h!éllo");
    RH_CHECK_INT_EQ(out2[0], 2);
    g_free(text);
}

static void test_backspace_and_delete(void) {
    int pos[] = {1, 3, 5};
    int out[] = {0, 0, 0};
    char *text = rh_multicursor_backspace("abcde", pos, 3, out);
    RH_CHECK_STR_EQ(text, "bd");
    RH_CHECK_INT_EQ(out[0], 0);
    RH_CHECK_INT_EQ(out[1], 1);
    RH_CHECK_INT_EQ(out[2], 2);
    g_free(text);

    int pos2[] = {0, 2, 4};
    int out2[] = {0, 0, 0};
    text = rh_multicursor_delete("abcde", pos2, 3, out2);
    RH_CHECK_STR_EQ(text, "bd");
    RH_CHECK_INT_EQ(out2[0], 0);
    RH_CHECK_INT_EQ(out2[1], 1);
    RH_CHECK_INT_EQ(out2[2], 2);
    g_free(text);

    /* Adjacent cursors deleting overlapping chars do not double-delete. */
    int pos3[] = {1, 2};
    int out3[] = {0, 0};
    text = rh_multicursor_backspace("abc", pos3, 2, out3);
    RH_CHECK_STR_EQ(text, "c");
    RH_CHECK_INT_EQ(out3[0], 0);
    RH_CHECK_INT_EQ(out3[1], 0);
    g_free(text);

    /* Cursor at 0 backspace is a no-op. */
    int pos4[] = {0, 2};
    int out4[] = {0, 0};
    text = rh_multicursor_backspace("abc", pos4, 2, out4);
    RH_CHECK_STR_EQ(text, "ac");
    RH_CHECK_INT_EQ(out4[0], 0);
    RH_CHECK_INT_EQ(out4[1], 1);
    g_free(text);
}

RH_TEST_MAIN("multicursor", {
    RH_RUN(test_insert);
    RH_RUN(test_backspace_and_delete);
})
