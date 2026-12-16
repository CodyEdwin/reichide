/*
 * reichide/core/javagen.h — Java source scaffolding for wizards.
 */
#ifndef REICHIDE_CORE_JAVAGEN_H
#define REICHIDE_CORE_JAVAGEN_H

#include <glib.h>

typedef enum {
    RH_JAVA_TYPE_CLASS = 0,
    RH_JAVA_TYPE_INTERFACE,
    RH_JAVA_TYPE_ENUM,
    RH_JAVA_TYPE_RECORD,
    RH_JAVA_TYPE_ANNOTATION,
} RhJavaTypeKind;

/* Generate a compilable Java source file. @extends_name and @interfaces are
 * optional (NULL/empty); @interfaces is comma/space separated. */
char *rh_javagen_type(const char *package_name, const char *type_name,
                      RhJavaTypeKind kind, const char *extends_name,
                      const char *interfaces, gboolean add_main,
                      gboolean add_constructor);

/* Generate a JUnit 4/5 test class with one test method. */
char *rh_javagen_junit_test(const char *package_name, const char *class_name,
                            const char *method_name, gboolean junit5);

/* Default source root under @project_root: src/main/java if it exists or the
 * project uses Gradle, otherwise the project root. Caller frees. */
char *rh_javagen_source_root(const char *project_root, gboolean test_source);

#endif /* REICHIDE_CORE_JAVAGEN_H */
