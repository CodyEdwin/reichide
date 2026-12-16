/*
 * reichide/tests/test_fuzzy.c — unit tests for core/fuzzy.c.
 */
#include "reichide/core/fuzzy.h"

#include "rh_test.h"

static void test_basic_matching(void) {
    RH_CHECK_INT_EQ(rh_fuzzy_score("", "src/App.java"), 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score(NULL, "src/App.java"), 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score("", NULL), 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score("app", NULL), -1);
    RH_CHECK_INT_EQ(rh_fuzzy_score("xyz", "src/App.java"), -1);
    RH_CHECK_INT_EQ(rh_fuzzy_score("appp", "src/App.java"), -1);
    RH_CHECK(rh_fuzzy_score("app", "src/App.java") > 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score("APP", "src/App.java"),
                    rh_fuzzy_score("app", "src/App.java"));
    /* Subsequence across path components. */
    RH_CHECK(rh_fuzzy_score("sj", "src/App.java") >= 0);
    /* Unicode case-insensitive matching. */
    RH_CHECK(rh_fuzzy_score("\xC3\xA9" "cl", "src/\xC3\x89" "clair.java") > 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score("\xC3\xA9" "x",
                                   "src/\xC3\x89" "clair.java"), -1);
    /* Invalid UTF-8 is rejected safely. */
    RH_CHECK_INT_EQ(rh_fuzzy_score("\xFF", "abc"), -1);
}

static void test_boundary_and_camel(void) {
    int separated = rh_fuzzy_score("main", "src/domain/Foo.java");
    int boundary = rh_fuzzy_score("main", "src/main/Foo.java");
    RH_CHECK(separated >= 0);
    RH_CHECK(boundary > separated);
    int camel = rh_fuzzy_score("fb", "src/FooBar.java");
    int plain = rh_fuzzy_score("fb", "src/foobarx.java");
    RH_CHECK(camel > plain);
}

static void test_basename_ranking(void) {
    int short_app = rh_fuzzy_score("app", "src/App.java");
    int long_app = rh_fuzzy_score("app", "src/application.java");
    RH_CHECK(short_app > long_app);
    int basename = rh_fuzzy_score("foo", "src/Foo.java");
    int directory = rh_fuzzy_score("foo", "src/foo/Bar.java");
    RH_CHECK(basename > directory);
    int exact_stem = rh_fuzzy_score("app", "app.java");
    int prefix_only = rh_fuzzy_score("app", "application.java");
    RH_CHECK(exact_stem > prefix_only);
    RH_CHECK(rh_fuzzy_score("gradle", "build.gradle") > 0);
}

static void test_long_candidate_clamps(void) {
    char long_name[600];
    memset(long_name, 'x', sizeof(long_name) - 2);
    long_name[sizeof(long_name) - 2] = 'a';
    long_name[sizeof(long_name) - 1] = '\0';
    int score = rh_fuzzy_score("a", long_name);
    RH_CHECK(score >= 0);
    RH_CHECK_INT_EQ(rh_fuzzy_score("b", long_name), -1);
}

RH_TEST_MAIN("fuzzy", {
    RH_RUN(test_basic_matching);
    RH_RUN(test_boundary_and_camel);
    RH_RUN(test_basename_ranking);
    RH_RUN(test_long_candidate_clamps);
})
