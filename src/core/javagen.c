/*
 * reichide/core/javagen.c — Java source file wizard templates.
 */
#include "reichide/core/javagen.h"

#include "reichide/core/project.h"
#include <string.h>

static void append_package(GString *out, const char *package_name) {
    if (package_name != NULL && package_name[0] != '\0') {
        g_string_append_printf(out, "package %s;\n\n", package_name);
    }
}

static char *normalize_list(const char *raw) {
    if (raw == NULL) {
        return g_strdup("");
    }
    char **parts = g_strsplit_set(raw, ", ", -1);
    GString *out = g_string_new(NULL);
    for (guint i = 0; parts[i] != NULL; i++) {
        char *p = g_strstrip(parts[i]);
        if (p[0] == '\0') {
            continue;
        }
        if (out->len > 0) {
            g_string_append(out, ", ");
        }
        g_string_append(out, p);
    }
    g_strfreev(parts);
    return g_string_free(out, FALSE);
}

char *rh_javagen_type(const char *package_name, const char *type_name,
                      RhJavaTypeKind kind, const char *extends_name,
                      const char *interfaces, gboolean add_main,
                      gboolean add_constructor) {
    GString *out = g_string_new(NULL);
    append_package(out, package_name);
    if (kind == RH_JAVA_TYPE_ANNOTATION) {
        g_string_append_printf(out, "public @interface %s {\n}\n", type_name);
        return g_string_free(out, FALSE);
    }
    const char *keyword = "class";
    if (kind == RH_JAVA_TYPE_INTERFACE) {
        keyword = "interface";
    } else if (kind == RH_JAVA_TYPE_ENUM) {
        keyword = "enum";
    } else if (kind == RH_JAVA_TYPE_RECORD) {
        keyword = "record";
    }
    g_string_append_printf(out, "public %s %s", keyword, type_name);
    if (kind == RH_JAVA_TYPE_RECORD) {
        g_string_append(out, "(/* fields */)");
    }
    if (extends_name != NULL && extends_name[0] != '\0' &&
        kind == RH_JAVA_TYPE_CLASS) {
        g_string_append_printf(out, " extends %s", extends_name);
    }
    char *ifaces = normalize_list(interfaces);
    if (ifaces[0] != '\0' && kind != RH_JAVA_TYPE_ENUM) {
        g_string_append_printf(out, kind == RH_JAVA_TYPE_INTERFACE
                                        ? " extends %s" : " implements %s",
                               ifaces);
    }
    g_free(ifaces);
    g_string_append(out, " {\n");
    if (kind == RH_JAVA_TYPE_ENUM) {
        g_string_append(out, "    FIRST;\n");
    } else if (kind == RH_JAVA_TYPE_CLASS && add_constructor) {
        g_string_append_printf(out, "    public %s() {\n    }\n", type_name);
    }
    if (kind == RH_JAVA_TYPE_CLASS && add_main) {
        g_string_append(out,
            "\n    public static void main(String[] args) {\n"
            "        System.out.println(\"Hello from ");
        g_string_append(out, type_name);
        g_string_append(out, "\");\n    }\n");
    }
    g_string_append(out, "}\n");
    return g_string_free(out, FALSE);
}

char *rh_javagen_junit_test(const char *package_name, const char *class_name,
                            const char *method_name, gboolean junit5) {
    GString *out = g_string_new(NULL);
    append_package(out, package_name);
    if (junit5) {
        g_string_append(out,
            "import static org.junit.jupiter.api.Assertions.*;\n"
            "import org.junit.jupiter.api.Test;\n\n");
    } else {
        g_string_append(out,
            "import static org.junit.Assert.*;\n"
            "import org.junit.Test;\n\n");
    }
    g_string_append_printf(out, "public class %s {\n\n", class_name);
    if (junit5) {
        g_string_append_printf(out,
            "    @Test\n    void %s() {\n        // TODO: implement test\n    }\n",
            method_name);
    } else {
        g_string_append_printf(out,
            "    @Test\n    public void %s() {\n        // TODO: implement test\n    }\n",
            method_name);
    }
    g_string_append(out, "}\n");
    return g_string_free(out, FALSE);
}

char *rh_javagen_source_root(const char *project_root, gboolean test_source) {
    if (project_root == NULL) {
        return g_strdup("");
    }
    char *candidate = g_build_filename(
        project_root, "src", test_source ? "test" : "main", "java", NULL);
    if (g_file_test(candidate, G_FILE_TEST_IS_DIR) ||
        rh_project_is_gradle(project_root)) {
        return candidate;
    }
    g_free(candidate);
    return g_strdup(project_root);
}
