/*
 * reichide/core/junit_results.h — Gradle/JUnit XML test result parser.
 *
 * Responsibility: parse JUnit XML reports (Gradle build/test-results/test/
 * TEST-*.xml) into failure/error entries with expected/actual values when the
 * assertion message contains the standard `expected: <...> but was: <...>`
 * form. Pure GLib markup parser, no GTK.
 */
#ifndef REICHIDE_CORE_JUNIT_RESULTS_H
#define REICHIDE_CORE_JUNIT_RESULTS_H

#include <glib.h>

typedef struct {
    char *class_name;
    char *test_name;
    char *type;     /* failure/error type attribute (may be "") */
    char *message;  /* failure message attribute (may be "") */
    char *detail;   /* element text / stack trace (may be "") */
    char *expected; /* extracted expected value or "" */
    char *actual;   /* extracted actual value or "" */
} RhJunitFailure;

void rh_junit_failure_free(gpointer data);
GPtrArray *rh_junit_failures_parse(const char *xml, guint len,
                                   GError **error);
GPtrArray *rh_junit_failures_parse_path(const char *path, GError **error);

#endif /* REICHIDE_CORE_JUNIT_RESULTS_H */
