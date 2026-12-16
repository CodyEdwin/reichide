#include "reichide/core/word_completion.h"
#include "rh_test.h"

static void test_extract_and_rank(void) {
    GPtrArray *words = rh_word_completions_from_text(
        "class Alpha { int beta; void gamma() { beta = beta + 1; } }");
    RH_CHECK_INT_EQ(words->len, 3);
    RH_CHECK_STR_EQ(g_ptr_array_index(words, 0), "Alpha");
    RH_CHECK_STR_EQ(g_ptr_array_index(words, 1), "beta");
    RH_CHECK_STR_EQ(g_ptr_array_index(words, 2), "gamma");
    g_ptr_array_unref(words);
}

static void test_collect_rank_and_limit(void) {
    const char *texts[] = {
        "alpha alphabet alpine beta",
        "alphabet alphaValue",
    };
    GPtrArray *candidates = rh_word_completions_collect(texts, 2, "alp", 0);
    RH_CHECK(candidates != NULL && candidates->len >= 3);
    RhWordCandidate *first = g_ptr_array_index(candidates, 0);
    const char *name = first != NULL ? first->word : "";
    RH_CHECK(g_str_has_prefix(name, "alp"));
    int prev = 0;
    for (guint i = 0; i < candidates->len; i++) {
        RhWordCandidate *c = g_ptr_array_index(candidates, i);
        RH_CHECK(c->score <= prev || i == 0);
        prev = c->score;
        RH_CHECK(g_strcmp0(c->word, "alp") != 0);
    }
    rh_word_completions_free(candidates);

    candidates = rh_word_completions_collect(texts, 2, "alp", 2);
    RH_CHECK_INT_EQ(candidates->len, 2);
    rh_word_completions_free(candidates);
}

RH_TEST_MAIN("word_completion", {
    RH_RUN(test_extract_and_rank);
    RH_RUN(test_collect_rank_and_limit);
})
