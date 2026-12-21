/*
 * reichide/tests/test_formatter_profile.c — formatter profile import tests.
 */
#include "reichide/core/formatter_profile.h"
#include "reichide/core/util.h"

#include "rh_test.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

static void test_epf_to_xml(void) {
    const char *epf =
        "# Eclipse preferences\n"
        "org.eclipse.jdt.core.compiler.source=17\n"
        "org.eclipse.jdt.core.formatter.tabulation.char=space\n"
        "org.eclipse.jdt.core.formatter.lineSplit=100\n"
        "org.eclipse.jdt.core.formatter.keep_then_statement_on_same_line=true\n"
        "/instance/org.eclipse.jdt.core/org.eclipse.jdt.core.formatter.comment.line_length=80\n"
        "org.eclipse.jdt.core.formatter.alignment_for_arguments_in_method_invocation=16\n";
    char *xml = NULL;
    guint count = 0;
    GError *error = NULL;
    RH_CHECK(rh_formatter_epf_to_xml(epf, "Team <Style> & Co",
                                     &xml, &count, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(count, 5);
    RH_CHECK(xml != NULL);
    RH_CHECK(strstr(xml, "name=\"Team &lt;Style&gt; &amp; Co\"") != NULL);
    RH_CHECK(strstr(xml, "kind=\"CodeFormatterProfile\"") != NULL);
    RH_CHECK(strstr(xml, "id=\"org.eclipse.jdt.core.formatter.tabulation.char\" "
                         "value=\"space\"") != NULL);
    RH_CHECK(strstr(xml, "id=\"org.eclipse.jdt.core.formatter.lineSplit\" "
                         "value=\"100\"") != NULL);
    RH_CHECK(strstr(xml, "comment.line_length\" value=\"80\"") != NULL);
    RH_CHECK(strstr(xml, "compiler.source") == NULL);
    RH_CHECK(rh_formatter_xml_valid(xml, &error));
    RH_CHECK(error == NULL);
    char *name = rh_formatter_profile_name_from_xml(xml);
    RH_CHECK_STR_EQ(name, "Team <Style> & Co");
    g_free(name);
    g_free(xml);

    error = NULL;
    RH_CHECK(!rh_formatter_epf_to_xml("org.eclipse.jdt.core.compiler.source=17\n",
                                      "x", &xml, &count, &error));
    RH_CHECK(error != NULL);
    RH_CHECK(xml == NULL && count == 0);
    g_clear_error(&error);
    error = NULL;
    RH_CHECK(!rh_formatter_epf_to_xml("", NULL, &xml, NULL, &error));
    g_clear_error(&error);
}

static void test_xml_and_import(void) {
    const char *xml =
        "<?xml version=\"1.0\"?>\n<profiles version=\"13\">\n"
        "<profile kind=\"CodeFormatterProfile\" name=\"Eclipse [built-in]\">\n"
        "<setting id=\"org.eclipse.jdt.core.formatter.lineSplit\" value=\"120\"/>\n"
        "</profile>\n</profiles>\n";
    GError *error = NULL;
    RH_CHECK(rh_formatter_xml_valid(xml, &error));
    RH_CHECK(error == NULL);
    char *name = rh_formatter_profile_name_from_xml(xml);
    RH_CHECK_STR_EQ(name, "Eclipse [built-in]");
    g_free(name);
    RH_CHECK(!rh_formatter_xml_valid("<profiles><profile name=\"x\"></profile></profiles>",
                                     &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(!rh_formatter_xml_valid("<not-xml", &error));
    g_clear_error(&error);

    char *dir = g_dir_make_tmp("rh-fmt-profile-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *epf_path = g_build_filename(dir, "team.epf", NULL);
    char *xml_path = g_build_filename(dir, "formatter.xml", NULL);
    char *out_xml = g_build_filename(dir, "imported.xml", NULL);
    const char *epf =
        "org.eclipse.jdt.core.formatter.tabulation.char=tab\n"
        "org.eclipse.jdt.core.formatter.tabulation.size=4\n";
    RH_CHECK(rh_write_file_atomic(epf_path, epf, strlen(epf), &error));
    RH_CHECK(error == NULL);
    char *profile = NULL;
    RH_CHECK(rh_formatter_import_file(epf_path, out_xml, &profile, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(profile, "ReichIDE Imported");
    g_free(profile);
    char *written = NULL;
    gsize written_len = 0;
    RH_CHECK(rh_read_file(out_xml, &written, &written_len, &error));
    RH_CHECK(error == NULL);
    RH_CHECK(rh_formatter_xml_valid(written, NULL));
    RH_CHECK(strstr(written, "value=\"tab\"") != NULL);
    g_free(written);

    const char *copy_xml = NULL;
    RH_CHECK(rh_write_file_atomic(xml_path, xml, strlen(xml), &error));
    RH_CHECK(error == NULL);
    profile = NULL;
    RH_CHECK(rh_formatter_import_file(xml_path, out_xml, &profile, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(profile, "Eclipse [built-in]");
    g_free(profile);
    copy_xml = NULL;
    gsize len = 0;
    RH_CHECK(rh_read_file(out_xml, &written, &len, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_STR_EQ(written, xml);
    g_free(written);
    (void)copy_xml;

    RH_CHECK(!rh_formatter_import_file("/nonexistent-rh-fmt.epf", out_xml,
                                       NULL, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    g_remove(epf_path);
    g_remove(xml_path);
    g_remove(out_xml);
    g_free(epf_path);
    g_free(xml_path);
    g_free(out_xml);
    g_rmdir(dir);
    g_free(dir);
}

RH_TEST_MAIN("formatter-profile", {
    RH_RUN(test_epf_to_xml);
    RH_RUN(test_xml_and_import);
})
