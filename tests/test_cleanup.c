#include "reichide/core/cleanup.h"
#include "rh_test.h"

static void test_trim_and_newline(void) {
    char *out = rh_cleanup_trim_trailing_whitespace(
        "a  \t\n  b \r\nc\t\n\nlast  ");
    RH_CHECK_STR_EQ(out, "a\n  b\r\nc\n\nlast");
    g_free(out);
    out = rh_cleanup_trim_trailing_whitespace(NULL);
    RH_CHECK_STR_EQ(out, "");
    g_free(out);

    out = rh_cleanup_ensure_final_newline("x\n");
    RH_CHECK_STR_EQ(out, "x\n");
    g_free(out);
    out = rh_cleanup_ensure_final_newline("x");
    RH_CHECK_STR_EQ(out, "x\n");
    g_free(out);
    out = rh_cleanup_ensure_final_newline("");
    RH_CHECK_STR_EQ(out, "");
    g_free(out);
}

static void test_eol(void) {
    RH_CHECK_STR_EQ(rh_cleanup_detect_eol("a\r\nb\n"), "\r\n");
    RH_CHECK_STR_EQ(rh_cleanup_detect_eol("a\nb\r\n"), "\n");
    char *out = rh_cleanup_convert_eol("a\r\nb\rc\n", "\n");
    RH_CHECK_STR_EQ(out, "a\nb\nc\n");
    g_free(out);
    out = rh_cleanup_convert_eol("a\nb\n", "\r\n");
    RH_CHECK_STR_EQ(out, "a\r\nb\r\n");
    g_free(out);
}

static void test_line_range(void) {
    char *out = rh_cleanup_line_range("one\ntwo\nthree\n", 2, 3);
    RH_CHECK_STR_EQ(out, "two\nthree\n");
    g_free(out);
    out = rh_cleanup_line_range("one\ntwo", 2, 9);
    RH_CHECK_STR_EQ(out, "two");
    g_free(out);
    out = rh_cleanup_line_range("one", 5, 6);
    RH_CHECK_STR_EQ(out, "");
    g_free(out);
}

static void test_cleanup_profiles(void) {
    RH_CHECK(rh_cleanup_profile_count() >= 5);
    RH_CHECK_STR_EQ(rh_cleanup_profile_id(0), "eclipse");
    RH_CHECK_STR_EQ(rh_cleanup_profile_id(9999), NULL);
    RH_CHECK(rh_cleanup_profile_label(0) != NULL);
    RH_CHECK(rh_cleanup_profile_detail(0) != NULL);

    char *out = rh_cleanup_apply_profile("a  \nb\t", NULL);
    RH_CHECK_STR_EQ(out, "a\nb\n");
    g_free(out);
    out = rh_cleanup_apply_profile("a  \nb\t", "eclipse");
    RH_CHECK_STR_EQ(out, "a\nb\n");
    g_free(out);
    out = rh_cleanup_apply_profile("a  \nb\t", "whitespace");
    RH_CHECK_STR_EQ(out, "a\nb");
    g_free(out);
    out = rh_cleanup_apply_profile("a\r\nb \r\n", "whitespace_lf");
    RH_CHECK_STR_EQ(out, "a\nb\n");
    g_free(out);
    out = rh_cleanup_apply_profile("a\nb", "whitespace_crlf");
    RH_CHECK_STR_EQ(out, "a\r\nb\r\n");
    g_free(out);
    out = rh_cleanup_apply_profile("a  \n\n\n\nb\n\n\nc", "compact_blank");
    RH_CHECK_STR_EQ(out, "a\n\nb\n\nc\n");
    g_free(out);
    out = rh_cleanup_apply_profile("a  \n\n", "none");
    RH_CHECK_STR_EQ(out, "a  \n\n");
    g_free(out);
    out = rh_cleanup_apply_profile(NULL, "eclipse");
    RH_CHECK_STR_EQ(out, "");
    g_free(out);
    out = rh_cleanup_apply_profile("a  ", "unknown-profile");
    RH_CHECK_STR_EQ(out, "a\n");
    g_free(out);
}

RH_TEST_MAIN("cleanup", {
    RH_RUN(test_trim_and_newline);
    RH_RUN(test_eol);
    RH_RUN(test_line_range);
    RH_RUN(test_cleanup_profiles);
})
