/*
 * reichide/tests/test_syntax.c — unit tests for core/syntax.c.
 */
#include "reichide/core/syntax.h"

#include "rh_test.h"

/* Verify that token @i covers exactly @expected and has kind @kind. */
static void check_token(GArray *tokens, guint i, RhTokenKind kind,
                        const char *text, const char *expected) {
    RH_CHECK(i < tokens->len);
    RhToken *t = &g_array_index(tokens, RhToken, i);
    RH_CHECK_INT_EQ(t->kind, kind);
    gsize need = strlen(expected);
    RH_CHECK_INT_EQ(t->end - t->start, need);
    RH_CHECK(strncmp(text + t->start, expected, need) == 0);
}

static void test_basic_tokens(void) {
    const char *src =
        "// comment line\n"
        "/* block\n   comment */\n"
        "@Override\n"
        "public class Hello {\n"
        "  private static final int X = 0xFF + 42;\n"
        "  String s = \"hi \\\"there\\\"\" ;\n"
        "  char c = 'a';\n"
        "  double d = 1.5e-9;\n"
        "  String tb = \"\"\"\n    text block\n    \"\"\";\n"
        "  boolean ok = true;\n"
        "  int className = 1;\n"
        "}\n";
    GArray *tokens = rh_syntax_java_scan(src, strlen(src));
    RH_CHECK(tokens->len > 0);
    check_token(tokens, 0, RH_TOKEN_COMMENT, src, "// comment line");
    check_token(tokens, 1, RH_TOKEN_COMMENT, src, "/* block\n   comment */");
    check_token(tokens, 2, RH_TOKEN_ANNOTATION, src, "@Override");
    check_token(tokens, 3, RH_TOKEN_KEYWORD, src, "public");
    check_token(tokens, 4, RH_TOKEN_KEYWORD, src, "class");
    check_token(tokens, 5, RH_TOKEN_IDENTIFIER, src, "Hello");
    /* Every token end must be strictly increasing and within bounds. */
    gsize last_end = 0;
    for (guint i = 0; i < tokens->len; i++) {
        RhToken *t = &g_array_index(tokens, RhToken, i);
        RH_CHECK(t->start >= last_end);
        RH_CHECK(t->end > t->start);
        RH_CHECK(t->end <= strlen(src));
        last_end = t->end;
    }
    g_array_unref(tokens);
}

static void test_literals_and_numbers(void) {
    const char *src =
        "x = \"a\\\"b\"; y = '\\n'; n = 0b1010_0101; h = 0xCAFE; "
        "d = 12.34e+5; f = 3f; s = \"unterminated";
    GArray *tokens = rh_syntax_java_scan(src, strlen(src));
    /* Expected: x, =, string, ;, y, =, char, ;, n, =, number, ;, h, =,
     * number, ;, d, =, number, ;, f, =, number, ;, s, =, string(unterminated) */
    guint i = 0;
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "x");
    check_token(tokens, i++, RH_TOKEN_STRING, src, "\"a\\\"b\"");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "y");
    check_token(tokens, i++, RH_TOKEN_CHAR, src, "'\\n'");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "n");
    check_token(tokens, i++, RH_TOKEN_NUMBER, src, "0b1010_0101");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "h");
    check_token(tokens, i++, RH_TOKEN_NUMBER, src, "0xCAFE");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "d");
    check_token(tokens, i++, RH_TOKEN_NUMBER, src, "12.34e+5");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "f");
    check_token(tokens, i++, RH_TOKEN_NUMBER, src, "3f");
    check_token(tokens, i++, RH_TOKEN_IDENTIFIER, src, "s");
    check_token(tokens, i++, RH_TOKEN_STRING, src, "\"unterminated");
    g_array_unref(tokens);
}

static void test_edges(void) {
    GArray *empty = rh_syntax_java_scan("", 0);
    RH_CHECK_INT_EQ(empty->len, 0);
    g_array_unref(empty);
    /* NULL text is safe. */
    GArray *null_scan = rh_syntax_java_scan(NULL, 0);
    RH_CHECK_INT_EQ(null_scan->len, 0);
    g_array_unref(null_scan);
    /* Text block without closing triple quote ends at EOF. */
    const char *unterminated = "\"\"\"\nnever closed";
    GArray *tb = rh_syntax_java_scan(unterminated, strlen(unterminated));
    check_token(tb, 0, RH_TOKEN_STRING, unterminated, unterminated);
    g_array_unref(tb);
    /* Block comment without closing */ 
    const char *bc = "/* nope";
    GArray *bct = rh_syntax_java_scan(bc, strlen(bc));
    check_token(bct, 0, RH_TOKEN_COMMENT, bc, "/* nope");
    g_array_unref(bct);
    /* Unicode identifier stays one token. */
    const char *uni = "int café = 1;";
    GArray *ut = rh_syntax_java_scan(uni, strlen(uni));
    check_token(ut, 0, RH_TOKEN_KEYWORD, uni, "int");
    check_token(ut, 1, RH_TOKEN_IDENTIFIER, uni, "caf\xC3\xA9");
    check_token(ut, 2, RH_TOKEN_NUMBER, uni, "1");
    g_array_unref(ut);
    /* Keyword prefixes are identifiers. */
    const char *prefix = "className intx trueValue";
    GArray *pt = rh_syntax_java_scan(prefix, strlen(prefix));
    check_token(pt, 0, RH_TOKEN_IDENTIFIER, prefix, "className");
    check_token(pt, 1, RH_TOKEN_IDENTIFIER, prefix, "intx");
    check_token(pt, 2, RH_TOKEN_IDENTIFIER, prefix, "trueValue");
    g_array_unref(pt);
    RH_CHECK_STR_EQ(rh_syntax_token_kind_name(RH_TOKEN_KEYWORD), "keyword");
    RH_CHECK_STR_EQ(rh_syntax_token_kind_name(RH_TOKEN_COMMENT), "comment");
}

RH_TEST_MAIN("syntax", {
    RH_RUN(test_basic_tokens);
    RH_RUN(test_literals_and_numbers);
    RH_RUN(test_edges);
})
