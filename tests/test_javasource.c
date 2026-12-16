#include "reichide/core/javasource.h"
#include "rh_test.h"

static const char *SAMPLE =
    "package com.example.app;\n"
    "\n"
    "// TODO outline test\n"
    "public class Demo extends Base {\n"
    "    private int count;\n"
    "    private String name = \"class Fake { }\";\n"
    "\n"
    "    public Demo() {\n"
    "        this.count = 0;\n"
    "    }\n"
    "\n"
    "    @Override\n"
    "    public String toString() {\n"
    "        Runnable r = new Runnable() {\n"
    "            public void run() { System.out.println(\"}\"); }\n"
    "        };\n"
    "        return name + count;\n"
    "    }\n"
    "\n"
    "    public static void main(String[] args) {\n"
    "        System.out.println(\"hi\");\n"
    "    }\n"
    "\n"
    "    static class Inner {\n"
    "        int value;\n"
    "    }\n"
    "}\n";

static RhJavaSymbol *find_symbol(GPtrArray *symbols, const char *name,
                                 RhJavaSymbolKind kind) {
    for (guint i = 0; i < symbols->len; i++) {
        RhJavaSymbol *s = g_ptr_array_index(symbols, i);
        if (g_strcmp0(s->name, name) == 0 && s->kind == kind) {
            return s;
        }
    }
    return NULL;
}

static void test_outline(void) {
    GPtrArray *symbols = rh_java_outline(SAMPLE);
    RH_CHECK(symbols != NULL);
    RH_CHECK(find_symbol(symbols, "Demo", RH_JAVA_KIND_CLASS) != NULL);
    RH_CHECK(find_symbol(symbols, "count", RH_JAVA_KIND_FIELD) != NULL);
    RH_CHECK(find_symbol(symbols, "name", RH_JAVA_KIND_FIELD) != NULL);
    RH_CHECK(find_symbol(symbols, "Demo", RH_JAVA_KIND_CONSTRUCTOR) != NULL);
    RH_CHECK(find_symbol(symbols, "toString", RH_JAVA_KIND_METHOD) != NULL);
    RH_CHECK(find_symbol(symbols, "main", RH_JAVA_KIND_METHOD) != NULL);
    RhJavaSymbol *inner = find_symbol(symbols, "Inner", RH_JAVA_KIND_CLASS);
    RH_CHECK(inner != NULL);
    RH_CHECK_STR_EQ(inner->container, "Demo");
    RH_CHECK(find_symbol(symbols, "run", RH_JAVA_KIND_METHOD) == NULL);
    RH_CHECK(find_symbol(symbols, "Fake", RH_JAVA_KIND_CLASS) == NULL);
    RH_CHECK(find_symbol(symbols, "println", RH_JAVA_KIND_METHOD) == NULL);
    rh_java_outline_free(symbols);
}

static void test_package_and_config(void) {
    GPtrArray *symbols = rh_java_outline(SAMPLE);
    RhJavaSymbol *demo = find_symbol(symbols, "Demo", RH_JAVA_KIND_CLASS);
    RH_CHECK(demo != NULL);
    int line_start = demo->line;
    (void)line_start;
    RhJavaSymbol *to_string =
        find_symbol(symbols, "toString", RH_JAVA_KIND_METHOD);
    RH_CHECK(to_string != NULL);
    /* Count line offset by locating "return name" position. */
    const char *ret = strstr(SAMPLE, "return name");
    int ret_char = (int)g_utf8_pointer_to_offset(SAMPLE, ret);
    char *path = rh_java_enclosing_path(SAMPLE, ret_char);
    RH_CHECK_STR_EQ(path, "Demo › toString");
    g_free(path);

    char *pkg = rh_java_package_name(SAMPLE);
    RH_CHECK_STR_EQ(pkg, "com.example.app");
    g_free(pkg);

    char *main_class = rh_java_find_main_class(SAMPLE);
    RH_CHECK_STR_EQ(main_class, "com.example.app.Demo");
    g_free(main_class);
    rh_java_outline_free(symbols);
}

static void test_test_method_at_cursor(void) {
    const char *src =
        "import org.junit.jupiter.api.Test;\n"
        "class CalcTest {\n"
        "  @Test\n"
        "  void adds() {\n"
        "    int x = 1 + 1;\n"
        "  }\n"
        "  void helper() {}\n"
        "}\n";
    const char *inside = strstr(src, "int x");
    int inside_char = (int)g_utf8_pointer_to_offset(src, inside);
    char *method = rh_java_test_method_at(src, "CalcTest", inside_char);
    RH_CHECK_STR_EQ(method, "adds");
    g_free(method);

    const char *helper = strstr(src, "helper()");
    int helper_line_pos = (int)g_utf8_pointer_to_offset(src, helper);
    method = rh_java_test_method_at(src, "CalcTest", helper_line_pos);
    RH_CHECK(method == NULL);

    method = rh_java_test_method_at("class A { void f() {} }\n", "A", 12);
    RH_CHECK(method == NULL);
    method = rh_java_test_method_at(NULL, "A", 0);
    RH_CHECK(method == NULL);
}

static void test_update_package(void) {
    char *updated = rh_java_update_package(SAMPLE, "org.other");
    RH_CHECK(g_str_has_prefix(updated, "package org.other;\n\n// TODO"));
    RH_CHECK(strstr(updated, "com.example.app") == NULL);
    g_free(updated);

    char *added = rh_java_update_package("public class A {}\n", "p.q");
    RH_CHECK_STR_EQ(added, "package p.q;\n\npublic class A {}\n");
    g_free(added);

    char *removed = rh_java_update_package("package p;\n\nclass B {}\n", "");
    RH_CHECK_STR_EQ(removed, "class B {}\n");
    g_free(removed);

    char *pkg = rh_java_package_for_path("/proj/src/main/java",
                                         "/proj/src/main/java/com/acme/Foo.java");
    RH_CHECK_STR_EQ(pkg, "com.acme");
    g_free(pkg);
    pkg = rh_java_package_for_path("/proj/src/main/java", "/other/Foo.java");
    RH_CHECK_STR_EQ(pkg, "");
    g_free(pkg);
}

static void test_junit_discovery(void) {
    const char *junit5 =
        "package a;\n"
        "import org.junit.jupiter.api.Test;\n"
        "class FooTest {\n"
        "  @Test\n"
        "  void works() {}\n"
        "  @org.junit.jupiter.api.BeforeEach\n"
        "  void setup() {}\n"
        "  @ParameterizedTest\n"
        "  @ValueSource(ints = {1, 2})\n"
        "  void withArgs(int x) {}\n"
        "  class Helper { void notATest() {} }\n"
        "}\n";
    GPtrArray *tests = rh_java_find_tests(junit5, "a.FooTest");
    RH_CHECK_INT_EQ(tests->len, 2);
    RhJavaTest *t = g_ptr_array_index(tests, 0);
    RH_CHECK_STR_EQ(t->method_name, "works");
    RH_CHECK_STR_EQ(t->framework, "junit5");
    RH_CHECK_STR_EQ(t->class_name, "a.FooTest");
    t = g_ptr_array_index(tests, 1);
    RH_CHECK_STR_EQ(t->method_name, "withArgs");
    rh_java_tests_free(tests);

    const char *junit4 =
        "import org.junit.Test;\n"
        "public class BarTest {\n"
        "  @Test public void checks() {}\n"
        "}\n";
    tests = rh_java_find_tests(junit4, "BarTest");
    RH_CHECK_INT_EQ(tests->len, 1);
    t = g_ptr_array_index(tests, 0);
    RH_CHECK_STR_EQ(t->method_name, "checks");
    RH_CHECK_STR_EQ(t->framework, "junit4");
    rh_java_tests_free(tests);

    const char *junit3 =
        "public class OldTest extends junit.framework.TestCase {\n"
        "  public void testOne() {}\n"
        "  public void helper() {}\n"
        "}\n";
    tests = rh_java_find_tests(junit3, "OldTest");
    RH_CHECK_INT_EQ(tests->len, 1);
    t = g_ptr_array_index(tests, 0);
    RH_CHECK_STR_EQ(t->method_name, "testOne");
    RH_CHECK_STR_EQ(t->framework, "junit3");
    rh_java_tests_free(tests);
}

static int find_var(GPtrArray *vars, const char *name) {
    for (guint i = 0; i < vars->len; i++) {
        RhJavaVariable *v = g_ptr_array_index(vars, i);
        if (g_strcmp0(v->name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void test_variable_suggestions(void) {
    const char *src =
        "package p;\n"
        "import java.util.List;\n"
        "public class Demo {\n"
        "  private int count;\n"
        "  private String name = \"x\";\n"
        "  public void run(int arg, final String other) {\n"
        "    int local = 1;\n"
        "    final List<String> items = null;\n"
        "    for (int i = 0; i < 3; i++) {\n"
        "      int inner = i;\n"
        "      int markerInside = inner;\n"
        "      markerInside++;\n"
        "    }\n"
        "    int markerAfter = local;\n"
        "    markerAfter++;\n"
        "  }\n"
        "}\n";
    const char *inside = strstr(src, "markerInside++");
    int inside_char = (int)g_utf8_pointer_to_offset(src, inside);
    GPtrArray *vars = rh_java_variables(src, inside_char);
    RH_CHECK(vars != NULL);
    int idx = find_var(vars, "arg");
    RH_CHECK(idx >= 0);
    RhJavaVariable *v = g_ptr_array_index(vars, idx);
    RH_CHECK_INT_EQ(v->kind, RH_JAVA_VAR_PARAMETER);
    RH_CHECK_STR_EQ(v->type, "int");
    v = g_ptr_array_index(vars, find_var(vars, "other"));
    RH_CHECK_STR_EQ(v->type, "String");
    v = g_ptr_array_index(vars, find_var(vars, "local"));
    RH_CHECK_INT_EQ(v->kind, RH_JAVA_VAR_LOCAL);
    RH_CHECK_STR_EQ(v->type, "int");
    v = g_ptr_array_index(vars, find_var(vars, "items"));
    RH_CHECK_STR_EQ(v->type, "List<String>");
    v = g_ptr_array_index(vars, find_var(vars, "inner"));
    RH_CHECK_INT_EQ(v->kind, RH_JAVA_VAR_LOCAL);
    RH_CHECK(find_var(vars, "count") >= 0);
    v = g_ptr_array_index(vars, find_var(vars, "count"));
    RH_CHECK_INT_EQ(v->kind, RH_JAVA_VAR_FIELD);
    RH_CHECK_STR_EQ(v->type, "int");
    RH_CHECK(find_var(vars, "name") >= 0);
    RH_CHECK(find_var(vars, "i") >= 0);
    rh_java_variables_free(vars);

    const char *after = strstr(src, "markerAfter++");
    int after_char = (int)g_utf8_pointer_to_offset(src, after);
    vars = rh_java_variables(src, after_char);
    RH_CHECK(find_var(vars, "local") >= 0);
    RH_CHECK(find_var(vars, "count") >= 0);
    RH_CHECK(find_var(vars, "inner") < 0);
    RH_CHECK(find_var(vars, "i") < 0);
    rh_java_variables_free(vars);

    /* Comments and strings must not create bogus declarations. */
    vars = rh_java_variables("class A { void f() { int x = 1; // int y = 2;\n"
                              " String s = \"int z = 3;\"; } }", 60);
    RH_CHECK(find_var(vars, "x") >= 0);
    RH_CHECK(find_var(vars, "y") < 0);
    RH_CHECK(find_var(vars, "z") < 0);
    rh_java_variables_free(vars);

    /* Cursor at method/class boundaries stays safe. */
    vars = rh_java_variables("class A { }", 0);
    RH_CHECK(vars != NULL);
    rh_java_variables_free(vars);
    vars = rh_java_variables(NULL, 5);
    RH_CHECK(vars != NULL && vars->len == 0);
    rh_java_variables_free(vars);
}

static void test_symbol_query(void) {
    char *kind = NULL;
    char *text = NULL;
    rh_symbol_query_parse("type:App", &kind, &text);
    RH_CHECK_STR_EQ(kind, "type");
    RH_CHECK_STR_EQ(text, "App");
    g_free(kind);
    g_free(text);
    rh_symbol_query_parse("  method:  run ", &kind, &text);
    RH_CHECK_STR_EQ(kind, "method");
    RH_CHECK_STR_EQ(text, "run");
    g_free(kind);
    g_free(text);
    rh_symbol_query_parse("Foo:Bar", &kind, &text);
    RH_CHECK(kind == NULL);
    RH_CHECK_STR_EQ(text, "Foo:Bar");
    g_free(text);
    rh_symbol_query_parse("all:thing", &kind, &text);
    RH_CHECK(kind == NULL);
    RH_CHECK_STR_EQ(text, "thing");
    g_free(text);
    RH_CHECK(rh_symbol_kind_matches(5, "type"));
    RH_CHECK(rh_symbol_kind_matches(5, "class"));
    RH_CHECK(!rh_symbol_kind_matches(6, "class"));
    RH_CHECK(rh_symbol_kind_matches(9, "method"));
    RH_CHECK(rh_symbol_kind_matches(8, "field"));
    RH_CHECK(rh_symbol_kind_matches(4, "package"));
    RH_CHECK(rh_symbol_kind_matches(5, NULL));
}

RH_TEST_MAIN("javasource", {
    RH_RUN(test_outline);
    RH_RUN(test_package_and_config);
    RH_RUN(test_update_package);
    RH_RUN(test_junit_discovery);
    RH_RUN(test_symbol_query);
    RH_RUN(test_variable_suggestions);
    RH_RUN(test_test_method_at_cursor);
})
