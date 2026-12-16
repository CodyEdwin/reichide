#include "reichide/core/templates.h"
#include "rh_test.h"

static void test_catalog(void) {
    RH_CHECK(rh_surround_template_count() >= 8);
    RH_CHECK_STR_EQ(rh_surround_template_id(0), "if");
    RH_CHECK(rh_surround_template_label(0) != NULL);
    RH_CHECK(rh_surround_template_detail(0) != NULL);
    RH_CHECK(rh_surround_template_id(9999) == NULL);

    RhSnippetResult out = {0};
    RH_CHECK(!rh_surround_build("does-not-exist", "x", "", "    ", &out));
    RH_CHECK(!rh_surround_build(NULL, "x", "", "    ", &out));
    RH_CHECK(!rh_surround_build("if", "x", "", "    ", NULL));
}

static void test_if_with_selection(void) {
    RhSnippetResult out = {0};
    const char *sel = "    foo();\n    bar();";
    RH_CHECK(rh_surround_build("if", sel, "    ", "    ", &out));
    RH_CHECK_STR_EQ(out.text,
        "    if (condition) {\n"
        "        foo();\n"
        "        bar();\n"
        "    }");
    RH_CHECK(out.stops != NULL && out.stops->len == 1);
    RhSnippetStop *s = &g_array_index(out.stops, RhSnippetStop, 0);
    RH_CHECK_INT_EQ(s->start, 8);
    RH_CHECK_INT_EQ(s->end, 17);
    RH_CHECK_INT_EQ(out.sel_start, 8);
    RH_CHECK_INT_EQ(out.sel_end, 17);
    RH_CHECK_INT_EQ(out.exit_pos, (int)g_utf8_strlen(out.text, -1));
    rh_snippet_result_clear(&out);
}

static void test_empty_selection_and_crlf(void) {
    RhSnippetResult out = {0};
    RH_CHECK(rh_surround_build("if", "", "", "  ", &out));
    RH_CHECK_STR_EQ(out.text, "if (condition) {\n  \n}");
    RH_CHECK(out.stops != NULL && out.stops->len == 2);
    RhSnippetStop *cond = &g_array_index(out.stops, RhSnippetStop, 0);
    RhSnippetStop *body = &g_array_index(out.stops, RhSnippetStop, 1);
    RH_CHECK_INT_EQ(cond->start, 4);
    RH_CHECK_INT_EQ(cond->end, 13);
    RH_CHECK_INT_EQ(body->start, 19);
    RH_CHECK_INT_EQ(body->end, 19);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("block", "x;\r\ny;", "\t", "\t", &out));
    RH_CHECK_STR_EQ(out.text, "\t{\n\t\tx;\n\t\ty;\n\t}");
    RH_CHECK(out.stops != NULL && out.stops->len == 0);
    rh_snippet_result_clear(&out);
}

static void test_templates_and_placeholders(void) {
    RhSnippetResult out = {0};
    RH_CHECK(rh_surround_build("for", "work();", "  ", "    ", &out));
    RH_CHECK(strstr(out.text, "for (int i = 0; i < limit; i++) {") != NULL);
    RH_CHECK(strstr(out.text, "      work();") != NULL);
    RH_CHECK(out.stops != NULL && out.stops->len == 3);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("do_while", "", "", "    ", &out));
    RH_CHECK_STR_EQ(out.text, "do {\n    \n} while (condition);");
    RH_CHECK(out.stops != NULL && out.stops->len == 2);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("try_catch", "risky();", "", "  ", &out));
    RH_CHECK(strstr(out.text, "} catch (Exception e) {") != NULL);
    RH_CHECK(strstr(out.text, "  risky();") != NULL);
    RH_CHECK(out.stops != NULL && out.stops->len == 1);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("for_each", "sum += n;", "", "    ", &out));
    RH_CHECK(strstr(out.text, "for (Type item : collection) {") != NULL);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("try_resources", "use(r);", "", "    ", &out));
    RH_CHECK(strstr(out.text, "try (AutoCloseable resource) {") != NULL);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("synchronized", "count++;", "", "    ", &out));
    RH_CHECK(strstr(out.text, "synchronized (lock) {") != NULL);
    rh_snippet_result_clear(&out);

    RH_CHECK(rh_surround_build("if_else", "a();", "", "    ", &out));
    RH_CHECK(strstr(out.text, "} else {") != NULL);
    RH_CHECK(out.stops != NULL && out.stops->len == 2);
    rh_snippet_result_clear(&out);

    /* Snippet metacharacters in the selected source are handled verbatim. */
    RH_CHECK(rh_surround_build("if", "x = \"${\";", "", "  ", &out));
    RH_CHECK(strstr(out.text, "  x = \"${\";") != NULL);
    rh_snippet_result_clear(&out);
}

RH_TEST_MAIN("templates", {
    RH_RUN(test_catalog);
    RH_RUN(test_if_with_selection);
    RH_RUN(test_empty_selection_and_crlf);
    RH_RUN(test_templates_and_placeholders);
})
