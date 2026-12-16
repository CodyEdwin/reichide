/*
 * reichide/core/word_completion.c — offline word completion from open buffers.
 */
#include "reichide/core/word_completion.h"

#include <string.h>

#include "reichide/core/fuzzy.h"

typedef struct {
    char *word;
    int count;
} WordFreq;

typedef struct {
    char *word;
    int score;
    int count;
} WordRank;

static gboolean is_java_keyword(const char *word) {
    static const char *const keywords[] = {
        "abstract", "assert", "boolean", "break", "byte", "case", "catch",
        "char", "class", "const", "continue", "default", "do", "double",
        "else", "enum", "extends", "final", "finally", "float", "for",
        "goto", "if", "implements", "import", "instanceof", "int",
        "interface", "long", "native", "new", "package", "private",
        "protected", "public", "return", "short", "static", "strictfp",
        "super", "switch", "synchronized", "this", "throw", "throws",
        "transient", "try", "void", "volatile", "while", "true", "false",
        "null", "var", "record", "sealed", "permits", "yield",
    };
    for (gsize i = 0; i < G_N_ELEMENTS(keywords); i++) {
        if (g_strcmp0(word, keywords[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean is_word_start_byte(unsigned char c) {
    return g_ascii_isalpha(c) || c == '_' || c == '$' || (c & 0x80) != 0;
}

static gboolean is_word_continue_byte(unsigned char c) {
    return g_ascii_isalnum(c) || c == '_' || c == '$' || (c & 0x80) != 0;
}

static gint compare_strings(gconstpointer a, gconstpointer b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return g_strcmp0(sa, sb);
}

static gint compare_candidates(gconstpointer a, gconstpointer b) {
    const RhWordCandidate *ca = *(const RhWordCandidate *const *)a;
    const RhWordCandidate *cb = *(const RhWordCandidate *const *)b;
    if (ca->score != cb->score) {
        return cb->score - ca->score;
    }
    return g_ascii_strcasecmp(ca->word, cb->word);
}

static void scan_text(GHashTable *freq, const char *text) {
    if (text == NULL) {
        return;
    }
    const unsigned char *p = (const unsigned char *)text;
    while (*p != '\0') {
        if (!is_word_start_byte(*p)) {
            p++;
            continue;
        }
        const unsigned char *start = p;
        p++;
        while (*p != '\0' && is_word_continue_byte(*p)) {
            p++;
        }
        gsize len = (gsize)(p - start);
        if (len == 0 || len > 64) {
            continue;
        }
        char *word = g_strndup((const char *)start, len);
        if (!g_utf8_validate(word, -1, NULL) || !(g_ascii_isalpha(word[0]) ||
                                                  word[0] == '_' ||
                                                  word[0] == '$' ||
                                                  ((unsigned char)word[0] & 0x80)) ||
            is_java_keyword(word)) {
            g_free(word);
            continue;
        }
        WordFreq *entry = g_hash_table_lookup(freq, word);
        if (entry != NULL) {
            entry->count++;
            g_free(word);
        } else {
            entry = g_new0(WordFreq, 1);
            entry->word = word;
            entry->count = 1;
            g_hash_table_insert(freq, g_strdup(word), entry);
        }
    }
}

GPtrArray *rh_word_completions_from_text(const char *text) {
    GHashTable *freq = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             g_free);
    scan_text(freq, text);
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    GHashTableIter iter;
    gpointer key = NULL;
    g_hash_table_iter_init(&iter, freq);
    while (g_hash_table_iter_next(&iter, &key, NULL)) {
        g_ptr_array_add(out, g_strdup(key));
    }
    g_hash_table_destroy(freq);
    g_ptr_array_sort(out, compare_strings);
    return out;
}

void rh_word_completions_free(GPtrArray *candidates) {
    if (candidates == NULL) {
        return;
    }
    for (guint i = 0; i < candidates->len; i++) {
        RhWordCandidate *c = g_ptr_array_index(candidates, i);
        g_free(c->word);
        g_free(c);
    }
    g_ptr_array_unref(candidates);
}

GPtrArray *rh_word_completions_collect(const char *const *texts,
                                       guint n_texts, const char *prefix,
                                       guint max_results) {
    GHashTable *freq = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             g_free);
    for (guint i = 0; i < n_texts; i++) {
        scan_text(freq, texts != NULL ? texts[i] : NULL);
    }
    const char *query = prefix != NULL ? prefix : "";
    guint limit = max_results == 0 ? 200 : max_results;
    GPtrArray *ranked = g_ptr_array_new();
    GHashTableIter iter;
    gpointer key = NULL;
    g_hash_table_iter_init(&iter, freq);
    while (g_hash_table_iter_next(&iter, &key, NULL)) {
        const char *word = key;
        const WordFreq *entry = g_hash_table_lookup(freq, word);
        if (query[0] != '\0' && g_strcmp0(word, query) == 0) {
            continue;
        }
        int score = rh_fuzzy_score(query, word);
        if (score < 0) {
            continue;
        }
        /* Prefer words that actually start with the typed prefix and words
         * seen more often across open buffers. */
        if (query[0] != '\0' &&
            g_ascii_strncasecmp(word, query, strlen(query)) == 0) {
            score += 40;
        }
        score += MIN(entry != NULL ? entry->count : 0, 20);
        RhWordCandidate *candidate = g_new0(RhWordCandidate, 1);
        candidate->word = g_strdup(word);
        candidate->score = score;
        g_ptr_array_add(ranked, candidate);
    }
    g_hash_table_destroy(freq);
    g_ptr_array_sort(ranked, compare_candidates);
    if (ranked->len > limit) {
        for (guint i = limit; i < ranked->len; i++) {
            RhWordCandidate *c = g_ptr_array_index(ranked, i);
            g_free(c->word);
            g_free(c);
        }
        g_ptr_array_set_size(ranked, limit);
    }
    return ranked;
}
