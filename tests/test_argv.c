/*
 * reichide/tests/test_argv.c — unit tests for core/argv.c.
 */
#include "reichide/core/argv.h"

#include "rh_test.h"

static void check_tokens(GPtrArray *tokens, const char *const *expected,
                         guint count) {
    RH_CHECK(tokens != NULL);
    RH_CHECK_INT_EQ(tokens->len, count);
    for (guint i = 0; i < count; i++) {
        RH_CHECK_STR_EQ(g_ptr_array_index(tokens, i), expected[i]);
    }
}

static void test_split_basic(void) {
    GPtrArray *t = rh_argv_split("  hello\t--info  --stacktrace\n", NULL);
    const char *expected[] = {"hello", "--info", "--stacktrace"};
    check_tokens(t, expected, 3);
    g_ptr_array_unref(t);

    t = rh_argv_split("", NULL);
    RH_CHECK_INT_EQ(t->len, 0);
    g_ptr_array_unref(t);
    t = rh_argv_split("   \t\n", NULL);
    RH_CHECK_INT_EQ(t->len, 0);
    g_ptr_array_unref(t);
    t = rh_argv_split(NULL, NULL);
    RH_CHECK_INT_EQ(t->len, 0);
    g_ptr_array_unref(t);
}

static void test_split_quotes_and_escapes(void) {
    GPtrArray *t = rh_argv_split(
        "-Pmsg=\"hello world\" --args='a b' -Ppath=/tmp/a\\ b", NULL);
    const char *expected[] = {"-Pmsg=hello world", "--args=a b",
                              "-Ppath=/tmp/a b"};
    check_tokens(t, expected, 3);
    g_ptr_array_unref(t);

    t = rh_argv_split("\"a\\\"b\\\\c\" '' \"\"", NULL);
    const char *expected2[] = {"a\"b\\c", "", ""};
    check_tokens(t, expected2, 3);
    g_ptr_array_unref(t);

    /* UTF-8 bytes pass through unchanged. */
    t = rh_argv_split("--info -Pname=\xC3\xA9" "clair", NULL);
    const char *expected3[] = {"--info", "-Pname=\xC3\xA9" "clair"};
    check_tokens(t, expected3, 2);
    g_ptr_array_unref(t);
}

static void test_split_errors(void) {
    GError *error = NULL;
    GPtrArray *t = rh_argv_split("hello \"unterminated", &error);
    RH_CHECK(t == NULL);
    RH_CHECK(error != NULL);
    RH_CHECK_STR_EQ(error->message, "Unterminated quote in arguments");
    g_clear_error(&error);

    t = rh_argv_split("hello 'unterminated", &error);
    RH_CHECK(t == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
}

RH_TEST_MAIN("argv", {
    RH_RUN(test_split_basic);
    RH_RUN(test_split_quotes_and_escapes);
    RH_RUN(test_split_errors);
})
