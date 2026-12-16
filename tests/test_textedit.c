/*
 * reichide/tests/test_textedit.c — unit tests for core/textedit.c.
 */
#include "reichide/core/textedit.h"

#include "rh_test.h"

static void expect_edit(RhTextEditResult result, const char *text,
                        int sel_start, int sel_end) {
    RH_CHECK_STR_EQ(result.text, text);
    RH_CHECK_INT_EQ(result.sel_start, sel_start);
    RH_CHECK_INT_EQ(result.sel_end, sel_end);
    g_free(result.text);
}

static void test_toggle_comment(void) {
    RhTextEditResult r = rh_text_toggle_comment("foo\n", 0, 0, "//");
    expect_edit(r, "// foo\n", 3, 3);
    r = rh_text_toggle_comment("// foo\n", 3, 3, "//");
    expect_edit(r, "foo\n", 0, 0);

    /* Multi-line selection including the newline after the second line. */
    r = rh_text_toggle_comment("a\nb\nc\n", 0, 4, "//");
    expect_edit(r, "// a\n// b\nc\n", 3, 10);
    r = rh_text_toggle_comment("// a\n// b\nc\n", 3, 10, "//");
    expect_edit(r, "a\nb\nc\n", 0, 4);

    /* Blank or whitespace-only lines are left untouched. */
    r = rh_text_toggle_comment("a\n\n  \nb\n", 0, 8, "//");
    expect_edit(r, "// a\n\n  \n// b\n", 3, 14);

    /* Mixed commented/uncommented: only uncommented lines are commented. */
    r = rh_text_toggle_comment("// a\nb\n", 0, 7, "//");
    expect_edit(r, "// a\n// b\n", 0, 10);
    r = rh_text_toggle_comment("// a\n// b\n", 0, 10, "//");
    expect_edit(r, "a\nb\n", 0, 4);

    /* Indented lines keep indentation and comment after it. */
    r = rh_text_toggle_comment("  foo\n\tbar\n", 0, 10, "#");
    expect_edit(r, "  # foo\n\t# bar\n", 0, 14);

    /* UTF-8 cursor mapping. */
    r = rh_text_toggle_comment("  \xC3\xA9\n", 3, 3, "//");
    expect_edit(r, "  // \xC3\xA9\n", 6, 6);

    /* Empty prefix or whitespace-only selection is a no-op. */
    r = rh_text_toggle_comment("x", 0, 1, "");
    expect_edit(r, "x", 0, 1);
    r = rh_text_toggle_comment("  \n\n", 0, 3, "//");
    expect_edit(r, "  \n\n", 0, 3);
}

static void test_duplicate_lines(void) {
    /* Cursor inside a line duplicates the line and stays at the same column. */
    RhTextEditResult r = rh_text_duplicate_lines("a\nb\nc", 3, 3);
    expect_edit(r, "a\nb\nb\nc", 5, 5);

    /* Multi-line selection with trailing newline selects the duplicate. */
    r = rh_text_duplicate_lines("a\nb\nc\n", 0, 4);
    expect_edit(r, "a\nb\na\nb\nc\n", 4, 8);

    /* Cursor on the last line duplicates it below. */
    r = rh_text_duplicate_lines("one\ntwo", 5, 5);
    expect_edit(r, "one\ntwo\ntwo", 9, 9);

    /* UTF-8 columns follow the duplicate. */
    r = rh_text_duplicate_lines("\xC3\xA9\n\xF0\x9F\x98\x80x\n", 4, 4);
    expect_edit(r, "\xC3\xA9\n\xF0\x9F\x98\x80x\n\xF0\x9F\x98\x80x\n", 7, 7);
}

static void test_move_lines(void) {
    /* Cursor line moves down/up preserving column. */
    RhTextEditResult r = rh_text_move_lines("a\nb\nc", 0, 0, 1);
    expect_edit(r, "b\na\nc", 2, 2);
    r = rh_text_move_lines("a\nb\nc", 2, 2, -1);
    expect_edit(r, "b\na\nc", 0, 0);

    /* Multi-line block including trailing newline moves up and back down. */
    r = rh_text_move_lines("one\ntwo\nthree\nfour\n", 4, 14, -1);
    expect_edit(r, "two\nthree\none\nfour\n", 0, 10);
    r = rh_text_move_lines("two\nthree\none\nfour\n", 0, 10, 1);
    expect_edit(r, "one\ntwo\nthree\nfour\n", 4, 14);

    /* Boundaries are no-ops. */
    r = rh_text_move_lines("a\nb", 0, 0, -1);
    expect_edit(r, "a\nb", 0, 0);
    r = rh_text_move_lines("a\nb", 2, 2, 1);
    expect_edit(r, "a\nb", 2, 2);
    r = rh_text_move_lines("a\nb", 2, 2, 0);
    expect_edit(r, "a\nb", 2, 2);
}

static void test_indent_outdent(void) {
    RhTextEditResult r = rh_text_indent_lines("a\nb\n", 2, 2, "    ", FALSE);
    expect_edit(r, "a\n    b\n", 6, 6);

    r = rh_text_indent_lines("a\nb\n", 0, 4, "    ", FALSE);
    expect_edit(r, "    a\n    b\n", 4, 12);

    r = rh_text_indent_lines("    a\n  b\n\tc\n", 0, 14, "    ", TRUE);
    expect_edit(r, "a\nb\nc\n", 0, 6);

    r = rh_text_indent_lines("plain\n", 0, 0, "    ", TRUE);
    expect_edit(r, "plain\n", 0, 0);

    r = rh_text_indent_lines("plain\n", 0, 0, "", FALSE);
    expect_edit(r, "plain\n", 0, 0);

    r = rh_text_indent_lines("a\nb", 0, 0, "\t", FALSE);
    expect_edit(r, "\ta\nb", 1, 1);
}

RH_TEST_MAIN("textedit", {
    RH_RUN(test_toggle_comment);
    RH_RUN(test_duplicate_lines);
    RH_RUN(test_move_lines);
    RH_RUN(test_indent_outdent);
})
