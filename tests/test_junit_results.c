#include "reichide/core/junit_results.h"
#include "rh_test.h"

static void test_parse_failures(void) {
    const char *xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<testsuite name=\"com.acme.CalcTest\" tests=\"3\" failures=\"2\" errors=\"1\">\n"
        "  <testcase name=\"adds\" classname=\"com.acme.CalcTest\" time=\"0.01\">\n"
        "    <failure message=\"expected: &lt;5&gt; but was: &lt;4&gt;\" type=\"org.opentest4j.AssertionFailedError\">stack line</failure>\n"
        "  </testcase>\n"
        "  <testcase name=\"passes\" classname=\"com.acme.CalcTest\" time=\"0.001\"/>\n"
        "  <testcase name=\"throws\" classname=\"com.acme.CalcTest\">\n"
        "    <error message=\"boom\" type=\"java.lang.IllegalStateException\">trace</error>\n"
        "  </testcase>\n"
        "  <testcase name=\"textCompare\" classname=\"com.acme.CalcTest\">\n"
        "    <failure message=\"expected: &lt;hello world&gt; but was: &lt;hello there&gt;\"/>\n"
        "  </testcase>\n"
        "</testsuite>\n";
    GError *error = NULL;
    GPtrArray *failures = rh_junit_failures_parse(xml, (guint)strlen(xml),
                                                  &error);
    RH_CHECK(failures != NULL);
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(failures->len, 3);
    RhJunitFailure *f = g_ptr_array_index(failures, 0);
    RH_CHECK_STR_EQ(f->class_name, "com.acme.CalcTest");
    RH_CHECK_STR_EQ(f->test_name, "adds");
    RH_CHECK_STR_EQ(f->expected, "5");
    RH_CHECK_STR_EQ(f->actual, "4");
    f = g_ptr_array_index(failures, 1);
    RH_CHECK_STR_EQ(f->test_name, "throws");
    RH_CHECK_STR_EQ(f->type, "java.lang.IllegalStateException");
    RH_CHECK_STR_EQ(f->message, "boom");
    RH_CHECK_STR_EQ(f->expected, "");
    f = g_ptr_array_index(failures, 2);
    RH_CHECK_STR_EQ(f->expected, "hello world");
    RH_CHECK_STR_EQ(f->actual, "hello there");
    g_ptr_array_unref(failures);

    RH_CHECK(rh_junit_failures_parse("<testsuite><broken", 21, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(rh_junit_failures_parse("", 0, &error) != NULL);
}

RH_TEST_MAIN("junit_results", {
    RH_RUN(test_parse_failures);
})
