#include "reichide/core/snippet.h"
#include "rh_test.h"

static void test_plain_and_empty_call(void) {
    RhSnippetResult r = {0};
    RH_CHECK(rh_snippet_expand("println", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "println");
    RH_CHECK_INT_EQ(r.sel_start, 7);
    RH_CHECK_INT_EQ(r.sel_end, 7);
    rh_snippet_result_clear(&r);

    RH_CHECK(rh_snippet_expand("println();", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "println();");
    RH_CHECK_INT_EQ(r.sel_start, 8);
    RH_CHECK_INT_EQ(r.sel_end, 8);
    rh_snippet_result_clear(&r);
}

static void test_placeholder_defaults(void) {
    RhSnippetResult r = {0};
    const char *defaults[] = {"\"\""};
    RH_CHECK(rh_snippet_expand("println(${1:x});", defaults, NULL, 1, &r));
    RH_CHECK_STR_EQ(r.text, "println(\"\");");
    /* caret between the quotes, not selecting them */
    RH_CHECK_INT_EQ(r.sel_start, 9);
    RH_CHECK_INT_EQ(r.sel_end, 9);
    RH_CHECK(r.stops != NULL && r.stops->len == 1);
    RH_CHECK_INT_EQ(((RhSnippetStop *)r.stops->data)[0].start, 9);
    RH_CHECK_INT_EQ(((RhSnippetStop *)r.stops->data)[0].end, 9);
    RH_CHECK_INT_EQ(r.exit_pos, 12);
    rh_snippet_result_clear(&r);

    const char *max_defaults[] = {"0", "0"};
    RH_CHECK(rh_snippet_expand("max(${1:a}, ${2:b})", max_defaults, NULL, 2,
                               &r));
    RH_CHECK_STR_EQ(r.text, "max(0, 0)");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 5);
    RH_CHECK(r.stops != NULL && r.stops->len == 2);
    RhSnippetStop *s1 = &g_array_index(r.stops, RhSnippetStop, 0);
    RhSnippetStop *s2 = &g_array_index(r.stops, RhSnippetStop, 1);
    RH_CHECK_INT_EQ(s1->start, 4);
    RH_CHECK_INT_EQ(s1->end, 5);
    RH_CHECK_INT_EQ(s2->start, 7);
    RH_CHECK_INT_EQ(s2->end, 8);
    RH_CHECK_INT_EQ(r.exit_pos, 9);
    rh_snippet_result_clear(&r);

    /* Without overrides the embedded parameter names are selected. */
    RH_CHECK(rh_snippet_expand("max(${1:a}, ${2:b})", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "max(a, b)");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 5);
    rh_snippet_result_clear(&r);
}

static void test_omit_choices_and_nesting(void) {
    RhSnippetResult r = {0};
    const char *dflt[] = {"\"\"", NULL};
    const gboolean omit[] = {FALSE, TRUE};
    RH_CHECK(rh_snippet_expand("printf(${1:format}, ${2:args})", dflt, omit,
                               2, &r));
    RH_CHECK_STR_EQ(r.text, "printf(\"\")");
    RH_CHECK_INT_EQ(r.sel_start, 8);
    RH_CHECK_INT_EQ(r.sel_end, 8);
    rh_snippet_result_clear(&r);

    /* Only varargs: drop the argument and place caret between (). */
    const gboolean omit_only[] = {TRUE};
    RH_CHECK(rh_snippet_expand("foo(${1:args})", NULL, omit_only, 1, &r));
    RH_CHECK_STR_EQ(r.text, "foo()");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 4);
    rh_snippet_result_clear(&r);

    RH_CHECK(rh_snippet_expand("if (${1|true,false|}) {}", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "if (true) {}");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 8);
    rh_snippet_result_clear(&r);

    RH_CHECK(rh_snippet_expand("x = $0;", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "x = ;");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 4);
    rh_snippet_result_clear(&r);

    RH_CHECK(rh_snippet_expand("a \\$ ${1:é} b", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "a $ é b");
    RH_CHECK_INT_EQ(r.sel_start, 4);
    RH_CHECK_INT_EQ(r.sel_end, 5);
    rh_snippet_result_clear(&r);
}

static void test_template_variables(void) {
    const RhSnippetContext ctx = {
        .user = "alice",
        .date = "2026-12-20",
        .time = "09:05:07",
        .filename = "Main.java",
        .filename_base = "Main",
        .directory = "/proj/src",
        .filepath = "/proj/src/Main.java",
        .workspace = "Java Game",
        .enclosing_type = "Main",
    };
    RhSnippetResult r = {0};
    RH_CHECK(rh_snippet_expand_ex(
        "${user}|${date} ${time}|${CURRENT_YEAR}-${CURRENT_MONTH}-${CURRENT_DAY}"
        "|${CURRENT_HOUR}:${CURRENT_MINUTE}:${CURRENT_SECOND}"
        "|${TM_FILENAME}|${TM_FILENAME_BASE}|${TM_DIRECTORY}|${TM_FILEPATH}"
        "|${enclosing_type}|${project_name}",
        NULL, NULL, 0, &ctx, &r));
    RH_CHECK_STR_EQ(r.text,
        "alice|2026-12-20 09:05:07|2026-12-20|09:05:07"
        "|Main.java|Main|/proj/src|/proj/src/Main.java|Main|Java Game");
    rh_snippet_result_clear(&r);

    /* Variables inside placeholders expand before selection recording. */
    RH_CHECK(rh_snippet_expand_ex("class ${1:${enclosing_type}} { $0 }",
                                  NULL, NULL, 0, &ctx, &r));
    RH_CHECK_STR_EQ(r.text, "class Main {  }");
    RH_CHECK(r.stops != NULL && r.stops->len == 1);
    RhSnippetStop *stop = &g_array_index(r.stops, RhSnippetStop, 0);
    RH_CHECK_INT_EQ(stop->start, 6);
    RH_CHECK_INT_EQ(stop->end, 10);
    rh_snippet_result_clear(&r);

    /* Unknown variables stay literal when context exists or is NULL. */
    RH_CHECK(rh_snippet_expand_ex("${doesNotExist}", NULL, NULL, 0, &ctx, &r));
    RH_CHECK_STR_EQ(r.text, "${doesNotExist}");
    rh_snippet_result_clear(&r);
    RH_CHECK(rh_snippet_expand("${user}", NULL, NULL, 0, &r));
    RH_CHECK_STR_EQ(r.text, "${user}");
    rh_snippet_result_clear(&r);
}

static void test_java_defaults_and_label_types(void) {
    gboolean inside = FALSE;
    char *lit = rh_snippet_java_default("String", &inside);
    RH_CHECK_STR_EQ(lit, "\"\"");
    RH_CHECK(inside);
    g_free(lit);

    lit = rh_snippet_java_default("char", &inside);
    RH_CHECK_STR_EQ(lit, "''");
    RH_CHECK(inside);
    g_free(lit);

    lit = rh_snippet_java_default("boolean", &inside);
    RH_CHECK_STR_EQ(lit, "false");
    RH_CHECK(!inside);
    g_free(lit);

    lit = rh_snippet_java_default("long", NULL);
    RH_CHECK_STR_EQ(lit, "0");
    g_free(lit);

    lit = rh_snippet_java_default("double", NULL);
    RH_CHECK_STR_EQ(lit, "0.0");
    g_free(lit);

    lit = rh_snippet_java_default("float", NULL);
    RH_CHECK_STR_EQ(lit, "0.0f");
    g_free(lit);

    lit = rh_snippet_java_default("char[]", NULL);
    RH_CHECK_STR_EQ(lit, "new char[0]");
    g_free(lit);

    lit = rh_snippet_java_default("List<String>", NULL);
    RH_CHECK_STR_EQ(lit, "null");
    g_free(lit);

    GPtrArray *types = rh_snippet_param_types_from_label(
        "println(String format, Object... args) : void");
    RH_CHECK_INT_EQ(types->len, 2);
    RH_CHECK_STR_EQ(g_ptr_array_index(types, 0), "String");
    RH_CHECK_STR_EQ(g_ptr_array_index(types, 1), "Object...");
    g_ptr_array_unref(types);

    types = rh_snippet_param_types_from_label(
        "foo(Map<String, List<Integer>> map, int[] values) : void");
    RH_CHECK_INT_EQ(types->len, 2);
    RH_CHECK_STR_EQ(g_ptr_array_index(types, 0), "Map<String, List<Integer>>");
    RH_CHECK_STR_EQ(g_ptr_array_index(types, 1), "int[]");
    g_ptr_array_unref(types);

    types = rh_snippet_param_types_from_label("println() : void");
    RH_CHECK_INT_EQ(types->len, 0);
    g_ptr_array_unref(types);
}

RH_TEST_MAIN("snippet", {
    RH_RUN(test_plain_and_empty_call);
    RH_RUN(test_placeholder_defaults);
    RH_RUN(test_omit_choices_and_nesting);
    RH_RUN(test_java_defaults_and_label_types);
    RH_RUN(test_template_variables);
})
