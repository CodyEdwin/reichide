#include "reichide/core/markdown.h"
#include "rh_test.h"

static void test_basic_markdown(void) {
    char *out = rh_markdown_to_pango(
        "**System.out** println inline `code` and [link](http://x)\n"
        "- item one\n# Heading");
    RH_CHECK(out != NULL);
    RH_CHECK(strstr(out, "<b>System.out</b>") != NULL);
    RH_CHECK(strstr(out, "<tt>code</tt>") != NULL);
    RH_CHECK(strstr(out, "<u>link</u>") != NULL);
    RH_CHECK(strstr(out, "• item one") != NULL);
    RH_CHECK(strstr(out, "<b>Heading</b>") != NULL);
    g_free(out);
}

static void test_escaping_and_code(void) {
    char *out = rh_markdown_to_pango(
        "if (a < b && c > d) <script>alert(1)</script>\n```\nint x = 1;\n```");
    RH_CHECK(strstr(out, "a &lt; b &amp;&amp; c &gt; d") != NULL);
    RH_CHECK(strstr(out, "<script>") == NULL);
    RH_CHECK(strstr(out, "alert(1)") != NULL);
    RH_CHECK(strstr(out, "<tt>int x = 1;</tt>") != NULL);
    g_free(out);

    out = rh_markdown_to_pango("Use {@code List<String>} and {@link Foo#bar label}");
    RH_CHECK(strstr(out, "<tt>List&lt;String&gt;</tt>") != NULL);
    RH_CHECK(strstr(out, "<u>label</u>") != NULL);
    g_free(out);
}

static void test_javadoc(void) {
    char *out = rh_markdown_to_pango(
        "<p>Prints the value.</p>\n@param value the value\n@return nothing<br>next");
    RH_CHECK(strstr(out, "Prints the value.") != NULL);
    RH_CHECK(strstr(out, "<b>@param</b> value the value") != NULL);
    RH_CHECK(strstr(out, "<b>@return</b> nothing\nnext") != NULL);
    g_free(out);
    char *plain = rh_markdown_to_plain("**bold** `code`");
    RH_CHECK_STR_EQ(plain, "bold code");
    g_free(plain);
}

RH_TEST_MAIN("markdown", {
    RH_RUN(test_basic_markdown);
    RH_RUN(test_escaping_and_code);
    RH_RUN(test_javadoc);
})
