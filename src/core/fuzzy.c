/*
 * reichide/core/fuzzy.c — subsequence fuzzy matcher with boundary bonuses.
 *
 * The dynamic program keeps, for each query prefix, the best score of an
 * alignment ending at each candidate position. Transitions are either
 * consecutive (j - 1) or a non-consecutive gap whose best predecessor can be
 * maintained as a running maximum because the gap penalty is linear
 * (-1 per skipped character), keeping the algorithm O(query * candidate).
 */
#include "reichide/core/fuzzy.h"

enum {
    SCORE_NEG = -1000000000,
    SCORE_BASE = 16,
    SCORE_BOUNDARY = 28,
    SCORE_CAMEL = 18,
    SCORE_CONSECUTIVE = 24,
    SCORE_BASENAME = 8,
    SCORE_BASENAME_PREFIX = 30,
    SCORE_BASENAME_EXACT = 60,
};

static gboolean is_word_separator(gunichar ch) {
    return ch == '/' || ch == '\\' || ch == '_' || ch == '-' ||
           ch == '.' || ch == ' ';
}

static int position_bonus(const gunichar *original, glong index,
                          glong basename_start) {
    int bonus = SCORE_BASE;
    if (index == 0 || is_word_separator(original[index - 1])) {
        bonus += SCORE_BOUNDARY;
    }
    if (index > 0 && g_unichar_isupper(original[index]) &&
        g_unichar_islower(original[index - 1])) {
        bonus += SCORE_CAMEL;
    }
    if (index >= basename_start) {
        bonus += SCORE_BASENAME;
    }
    return bonus;
}

int rh_fuzzy_score(const char *query, const char *candidate) {
    const char *q = query != NULL ? query : "";
    const char *c = candidate != NULL ? candidate : "";
    if (q[0] == '\0') {
        return 0;
    }
    if (c[0] == '\0') {
        return -1;
    }
    if (!g_utf8_validate(q, -1, NULL) || !g_utf8_validate(c, -1, NULL)) {
        return -1;
    }
    glong qn = 0;
    glong cn = 0;
    gunichar *qchars = g_utf8_to_ucs4_fast(q, -1, &qn);
    gunichar *cchars = g_utf8_to_ucs4_fast(c, -1, &cn);
    if (qn <= 0 || cn <= 0 || qn > cn) {
        g_free(qchars);
        g_free(cchars);
        return -1;
    }
    gunichar *qlow = g_new(gunichar, (gsize)qn);
    gunichar *clow = g_new(gunichar, (gsize)cn);
    for (glong i = 0; i < qn; i++) {
        qlow[i] = g_unichar_tolower(qchars[i]);
    }
    for (glong j = 0; j < cn; j++) {
        clow[j] = g_unichar_tolower(cchars[j]);
    }
    glong basename_start = 0;
    for (glong j = cn - 1; j >= 0; j--) {
        if (cchars[j] == '/' || cchars[j] == '\\') {
            basename_start = j + 1;
            break;
        }
    }

    int *prev = g_new(int, (gsize)cn);
    int *cur = g_new(int, (gsize)cn);
    for (glong j = 0; j < cn; j++) {
        if (clow[j] == qlow[0]) {
            prev[j] = position_bonus(cchars, j, basename_start);
        } else {
            prev[j] = SCORE_NEG;
        }
    }
    for (glong i = 1; i < qn; i++) {
        for (glong j = 0; j < cn; j++) {
            cur[j] = SCORE_NEG;
        }
        int best_gap = SCORE_NEG; /* max(prev[p] + p) for p <= j - 2 */
        for (glong j = 0; j < cn; j++) {
            if (j >= 2 && prev[j - 2] > SCORE_NEG / 2) {
                int value = prev[j - 2] + (int)(j - 2);
                if (value > best_gap) {
                    best_gap = value;
                }
            }
            if (clow[j] != qlow[i]) {
                continue;
            }
            int best = SCORE_NEG;
            if (j >= 1 && prev[j - 1] > SCORE_NEG / 2) {
                best = prev[j - 1] + SCORE_CONSECUTIVE;
            }
            if (best_gap > SCORE_NEG / 2) {
                /* Transition score is prev[p] - (j - p - 1)
                 * = (prev[p] + p) - j + 1. */
                int candidate_score = best_gap - (int)j + 1;
                if (candidate_score > best) {
                    best = candidate_score;
                }
            }
            if (best > SCORE_NEG / 2) {
                cur[j] = best + position_bonus(cchars, j, basename_start);
            }
        }
        int *tmp = prev;
        prev = cur;
        cur = tmp;
    }

    int best_score = SCORE_NEG;
    for (glong j = 0; j < cn; j++) {
        if (prev[j] > best_score) {
            best_score = prev[j];
        }
    }
    if (best_score <= SCORE_NEG / 2) {
        g_free(prev);
        g_free(cur);
        g_free(qlow);
        g_free(clow);
        g_free(qchars);
        g_free(cchars);
        return -1;
    }

    glong basename_len = cn - basename_start;
    if (qn <= basename_len) {
        gboolean prefix = TRUE;
        for (glong i = 0; i < qn; i++) {
            if (qlow[i] != clow[basename_start + i]) {
                prefix = FALSE;
                break;
            }
        }
        if (prefix) {
            best_score += SCORE_BASENAME_PREFIX;
            glong stem_len = basename_len;
            for (glong j = basename_len - 1; j > 0; j--) {
                if (cchars[basename_start + j] == '.') {
                    stem_len = j;
                    break;
                }
            }
            if (qn == stem_len) {
                best_score += SCORE_BASENAME_EXACT;
            }
        }
    }
    best_score -= (int)(cn / 16);
    if (best_score < 0) {
        best_score = 0;
    }

    g_free(prev);
    g_free(cur);
    g_free(qlow);
    g_free(clow);
    g_free(qchars);
    g_free(cchars);
    return best_score;
}
