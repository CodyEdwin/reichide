/*
 * reichide/tests/test_textpatch.c — unit tests for core/textpatch.c.
 */
#include "reichide/core/textpatch.h"

#include "rh_test.h"

static void test_basic_patches(void) {
    const char *text = "hello world\nsecond line\nthird\n";
    RhTextPatch patches[] = {
        {.start_line = 0, .start_character = 6, .end_line = 0,
         .end_character = 11, .new_text = "there"},
        {.start_line = 1, .start_character = 0, .end_line = 1,
         .end_character = 0, .new_text = "// "},
        {.start_line = 2, .start_character = 0, .end_line = 2,
         .end_character = 5, .new_text = ""},
    };
    char *out = NULL;
    GError *error = NULL;
    RH_CHECK(rh_text_apply_patches(text, patches, G_N_ELEMENTS(patches),
                                   &out, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(out, "hello there\n// second line\n\n");
    g_free(out);
    out = NULL;
    RH_CHECK(rh_text_apply_patches(text, NULL, 0, &out, &error));
    RH_CHECK_STR_EQ(out, text);
    g_free(out);
}

static void test_utf16_and_crlf(void) {
    const char *text = "a😀b\nline2\r\nend";
    /* Emoji is 2 UTF-16 units: insert after it (column 3). */
    RhTextPatch patches[] = {
        {.start_line = 0, .start_character = 3, .end_line = 0,
         .end_character = 3, .new_text = "X"},
        {.start_line = 2, .start_character = 3, .end_line = 2,
         .end_character = 3, .new_text = "!"},
        {.start_line = 1, .start_character = 5, .end_line = 1,
         .end_character = 5, .new_text = " ok"},
    };
    char *out = NULL;
    GError *error = NULL;
    RH_CHECK(rh_text_apply_patches(text, patches, 3, &out, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(out, "a😀Xb\nline2 ok\r\nend!");
    g_free(out);

    /* Replacing whole line with CRLF preserves line terminator. */
    RhTextPatch replace_line = {.start_line = 1, .start_character = 0,
                                .end_line = 1, .end_character = 5,
                                .new_text = "two"};
    out = NULL;
    RH_CHECK(rh_text_apply_patches(text, &replace_line, 1, &out, &error));
    RH_CHECK_STR_EQ(out, "a😀b\ntwo\r\nend");
    g_free(out);
}

static void test_errors(void) {
    const char *text = "one\ntwo\n";
    char *out = NULL;
    GError *error = NULL;
    RhTextPatch reversed = {.start_line = 0, .start_character = 2,
                            .end_line = 0, .end_character = 1,
                            .new_text = "x"};
    RH_CHECK(!rh_text_apply_patches(text, &reversed, 1, &out, &error));
    RH_CHECK(error != NULL && out == NULL);
    g_clear_error(&error);

    RhTextPatch missing_line = {.start_line = 9, .start_character = 0,
                                .end_line = 9, .end_character = 0,
                                .new_text = "x"};
    RH_CHECK(!rh_text_apply_patches(text, &missing_line, 1, &out, &error));
    g_clear_error(&error);

    RhTextPatch past_end = {.start_line = 0, .start_character = 4,
                            .end_line = 0, .end_character = 4,
                            .new_text = "x"};
    RH_CHECK(!rh_text_apply_patches(text, &past_end, 1, &out, &error));
    g_clear_error(&error);

    RhTextPatch split_pair = {.start_line = 0, .start_character = 1,
                              .end_line = 0, .end_character = 1,
                              .new_text = "x"};
    RH_CHECK(!rh_text_apply_patches("😀\n", &split_pair, 1, &out, &error));
    g_clear_error(&error);

    RhTextPatch overlaps[] = {
        {.start_line = 0, .start_character = 0, .end_line = 0,
         .end_character = 2, .new_text = "a"},
        {.start_line = 0, .start_character = 1, .end_line = 0,
         .end_character = 3, .new_text = "b"},
    };
    RH_CHECK(!rh_text_apply_patches(text, overlaps, 2, &out, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
}

RH_TEST_MAIN("textpatch", {
    RH_RUN(test_basic_patches);
    RH_RUN(test_utf16_and_crlf);
    RH_RUN(test_errors);
})
