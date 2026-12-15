/*
 * reichide/tests/rh_test.h — tiny zero-dependency C test harness.
 *
 * Each test binary includes this header, defines test functions and ends with
 * RH_TEST_MAIN(...). A failing assertion records the location and returns
 * from the test; the runner prints a summary and exits non-zero if anything
 * failed, which keeps `make test` honest.
 */
#ifndef REICHIDE_TEST_H
#define REICHIDE_TEST_H

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int rh_tests_run = 0;
static int rh_tests_failed = 0;

#define RH_CHECK(cond)                                                         \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__,          \
                    #cond);                                                    \
            rh_tests_failed++;                                                 \
            return;                                                            \
        }                                                                      \
    } while (0)

#define RH_CHECK_STR_EQ(actual, expected)                                      \
    do {                                                                       \
        const char *rh_a = (actual);                                           \
        const char *rh_e = (expected);                                         \
        if (g_strcmp0(rh_a, rh_e) != 0) {                                      \
            fprintf(stderr, "  FAIL %s:%d: got '%s', expected '%s'\n",         \
                    __FILE__, __LINE__, rh_a ? rh_a : "(null)",                \
                    rh_e ? rh_e : "(null)");                                   \
            rh_tests_failed++;                                                 \
            return;                                                            \
        }                                                                      \
    } while (0)

#define RH_CHECK_INT_EQ(actual, expected)                                      \
    do {                                                                       \
        long long rh_a = (long long)(actual);                                  \
        long long rh_e = (long long)(expected);                                \
        if (rh_a != rh_e) {                                                    \
            fprintf(stderr, "  FAIL %s:%d: got %lld, expected %lld\n",         \
                    __FILE__, __LINE__, rh_a, rh_e);                           \
            rh_tests_failed++;                                                 \
            return;                                                            \
        }                                                                      \
    } while (0)

#define RH_RUN(fn)                                                             \
    do {                                                                       \
        int rh_before = rh_tests_failed;                                       \
        rh_tests_run++;                                                        \
        fn();                                                                  \
        if (rh_tests_failed == rh_before) {                                    \
            printf("  ok   %s\n", #fn);                                        \
        } else {                                                               \
            printf("  FAIL %s\n", #fn);                                        \
        }                                                                      \
    } while (0)

#define RH_TEST_MAIN(name, body)                                               \
    int main(void) {                                                           \
        printf("== %s ==\n", name);                                            \
        body;                                                                  \
        printf("%d run, %d failed\n", rh_tests_run, rh_tests_failed);          \
        return rh_tests_failed == 0 ? 0 : 1;                                   \
    }

/* Recursively remove a temporary directory tree created by tests. */
static inline void rh_test_remove_tree(const char *path) {
    GStatBuf st;
    if (g_lstat(path, &st) != 0) {
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        g_remove(path);
        return;
    }
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *name;
        while ((name = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, name, NULL);
            rh_test_remove_tree(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* Create a file with @content under @root/@rel, creating parent dirs. */
static inline void rh_test_write(const char *root, const char *rel,
                                 const char *content) {
    char *path = g_build_filename(root, rel, NULL);
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    GError *error = NULL;
    if (!g_file_set_contents(path, content, -1, &error)) {
        fprintf(stderr, "test setup: cannot write %s: %s\n", path,
                error ? error->message : "?");
        g_clear_error(&error);
    }
    g_free(dir);
    g_free(path);
}

#endif /* REICHIDE_TEST_H */
