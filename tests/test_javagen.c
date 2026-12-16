#include "reichide/core/javagen.h"
#include "rh_test.h"

static void test_type_templates(void) {
    char *src = rh_javagen_type("com.acme", "Hello", RH_JAVA_TYPE_CLASS,
                                "Base", "Runnable, AutoCloseable", TRUE, TRUE);
    RH_CHECK(strstr(src, "package com.acme;\n\n") == src);
    RH_CHECK(strstr(src, "public class Hello extends Base implements Runnable, AutoCloseable {") != NULL);
    RH_CHECK(strstr(src, "public Hello() {") != NULL);
    RH_CHECK(strstr(src, "public static void main(String[] args)") != NULL);
    g_free(src);

    src = rh_javagen_type("", "Marker", RH_JAVA_TYPE_INTERFACE, "", "Serializable",
                          FALSE, FALSE);
    RH_CHECK_STR_EQ(src, "public interface Marker extends Serializable {\n}\n");
    g_free(src);

    src = rh_javagen_type("p", "Color", RH_JAVA_TYPE_ENUM, "", "", FALSE, FALSE);
    RH_CHECK(strstr(src, "public enum Color {") != NULL);
    g_free(src);

    src = rh_javagen_type("p", "Point", RH_JAVA_TYPE_RECORD, "", "", FALSE, FALSE);
    RH_CHECK(strstr(src, "public record Point(/* fields */) {") != NULL);
    g_free(src);

    src = rh_javagen_type("p", "Tag", RH_JAVA_TYPE_ANNOTATION, "", "", FALSE, FALSE);
    RH_CHECK_STR_EQ(src, "package p;\n\npublic @interface Tag {\n}\n");
    g_free(src);
}

static void test_junit_template(void) {
    char *src = rh_javagen_junit_test("a.b", "CalcTest", "adds", TRUE);
    RH_CHECK(strstr(src, "import org.junit.jupiter.api.Test;") != NULL);
    RH_CHECK(strstr(src, "public class CalcTest {") != NULL);
    RH_CHECK(strstr(src, "    @Test\n    void adds() {") != NULL);
    g_free(src);
    src = rh_javagen_junit_test("", "OldTest", "works", FALSE);
    RH_CHECK(strstr(src, "import org.junit.Test;") != NULL);
    RH_CHECK(strstr(src, "    @Test\n    public void works() {") != NULL);
    g_free(src);
}

RH_TEST_MAIN("javagen", {
    RH_RUN(test_type_templates);
    RH_RUN(test_junit_template);
})
