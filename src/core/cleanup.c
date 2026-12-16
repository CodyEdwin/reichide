/*
 * reichide/core/cleanup.c — save-action text transforms.
 */
#include "reichide/core/cleanup.h"

#include <string.h>

char *rh_cleanup_trim_trailing_whitespace(const char *text) {
    if (text == NULL) {
        return g_strdup("");
    }
    GString *out = g_string_new(NULL);
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        const char *end = nl != NULL ? nl : p + strlen(p);
        const char *trim = end;
        if (end > p && end[-1] == '\r') {
            /* Keep CR before LF; trim before it. */
            const char *cr = end - 1;
            trim = cr;
            while (trim > p && (trim[-1] == ' ' || trim[-1] == '\t')) {
                trim--;
            }
            g_string_append_len(out, p, (gssize)(trim - p));
            g_string_append_len(out, cr, (gssize)(end - cr));
        } else {
            trim = end;
            while (trim > p && (trim[-1] == ' ' || trim[-1] == '\t')) {
                trim--;
            }
            g_string_append_len(out, p, (gssize)(trim - p));
        }
        if (nl != NULL) {
            g_string_append_c(out, '\n');
            p = nl + 1;
        } else {
            break;
        }
    }
    return g_string_free(out, FALSE);
}

char *rh_cleanup_ensure_final_newline(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return g_strdup(text != NULL ? text : "");
    }
    gsize len = strlen(text);
    if (text[len - 1] == '\n') {
        return g_strdup(text);
    }
    return g_strconcat(text, "\n", NULL);
}

const char *rh_cleanup_detect_eol(const char *text) {
    if (text == NULL) {
        return "\n";
    }
    const char *lf = strchr(text, '\n');
    if (lf != NULL && lf > text && lf[-1] == '\r') {
        return "\r\n";
    }
    return "\n";
}

char *rh_cleanup_convert_eol(const char *text, const char *eol) {
    if (text == NULL) {
        return g_strdup("");
    }
    const char *target = eol != NULL && eol[0] != '\0' ? eol : "\n";
    GString *out = g_string_new(NULL);
    const char *p = text;
    while (*p != '\0') {
        if (*p == '\r' && p[1] == '\n') {
            g_string_append(out, target);
            p += 2;
        } else if (*p == '\r') {
            g_string_append(out, target);
            p++;
        } else if (*p == '\n') {
            g_string_append(out, target);
            p++;
        } else {
            g_string_append_c(out, *p++);
        }
    }
    return g_string_free(out, FALSE);
}

char *rh_cleanup_line_range(const char *text, int first_line, int last_line) {
    if (text == NULL || first_line < 1) {
        return g_strdup("");
    }
    if (last_line < first_line) {
        last_line = first_line;
    }
    int line = 1;
    const char *p = text;
    const char *start = NULL;
    const char *end = NULL;
    while (TRUE) {
        if (line == first_line) {
            start = p;
        }
        if (line == last_line) {
            const char *nl = strchr(p, '\n');
            end = nl != NULL ? nl + 1 : p + strlen(p);
            break;
        }
        const char *nl = strchr(p, '\n');
        if (nl == NULL) {
            if (line >= first_line) {
                end = p + strlen(p);
            }
            break;
        }
        p = nl + 1;
        line++;
    }
    if (start == NULL || end == NULL || end < start) {
        return g_strdup("");
    }
    return g_strndup(start, (gsize)(end - start));
}


typedef struct {
    const char *id;
    const char *label;
    const char *detail;
} CleanupProfile;

static const CleanupProfile CLEANUP_PROFILES[] = {
    {"eclipse", "Eclipse [built-in]",
     "Trim trailing whitespace and ensure final newline"},
    {"whitespace", "Whitespace only",
     "Trim trailing whitespace on each line"},
    {"whitespace_lf", "Whitespace + LF",
     "Trim whitespace, convert endings to LF, ensure final newline"},
    {"whitespace_crlf", "Whitespace + CRLF",
     "Trim whitespace, convert endings to CRLF, ensure final newline"},
    {"compact_blank", "Compact blank lines",
     "Trim whitespace, collapse repeated blank lines, final newline"},
    {"none", "No automatic cleanup", "Leave text unchanged"},
};

guint rh_cleanup_profile_count(void) {
    return G_N_ELEMENTS(CLEANUP_PROFILES);
}

const char *rh_cleanup_profile_id(guint index) {
    return index < G_N_ELEMENTS(CLEANUP_PROFILES)
               ? CLEANUP_PROFILES[index].id : NULL;
}

const char *rh_cleanup_profile_label(guint index) {
    return index < G_N_ELEMENTS(CLEANUP_PROFILES)
               ? CLEANUP_PROFILES[index].label : NULL;
}

const char *rh_cleanup_profile_detail(guint index) {
    return index < G_N_ELEMENTS(CLEANUP_PROFILES)
               ? CLEANUP_PROFILES[index].detail : NULL;
}

static char *cleanup_compact_blank_lines(const char *text) {
    if (text == NULL) {
        return g_strdup("");
    }
    GString *out = g_string_new(NULL);
    int consecutive_newlines = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '\n') {
            consecutive_newlines++;
            if (consecutive_newlines <= 2) {
                g_string_append_c(out, '\n');
            }
        } else {
            consecutive_newlines = 0;
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

char *rh_cleanup_apply_profile(const char *text, const char *profile) {
    const char *src = text != NULL ? text : "";
    if (profile == NULL || profile[0] == '\0') {
        profile = "eclipse";
    }
    if (g_ascii_strcasecmp(profile, "none") == 0) {
        return g_strdup(src);
    }
    char *trimmed = rh_cleanup_trim_trailing_whitespace(src);
    if (g_ascii_strcasecmp(profile, "whitespace") == 0) {
        return trimmed;
    }
    if (g_ascii_strcasecmp(profile, "whitespace_lf") == 0) {
        char *converted = rh_cleanup_convert_eol(trimmed, "\n");
        g_free(trimmed);
        char *result = rh_cleanup_ensure_final_newline(converted);
        g_free(converted);
        return result;
    }
    if (g_ascii_strcasecmp(profile, "whitespace_crlf") == 0) {
        char *converted = rh_cleanup_convert_eol(trimmed, "\r\n");
        g_free(trimmed);
        gsize clen = strlen(converted);
        char *result;
        if (clen == 0) {
            result = g_strdup("");
        } else if (clen >= 2 && converted[clen - 2] == '\r' &&
                   converted[clen - 1] == '\n') {
            result = g_strdup(converted);
        } else {
            result = g_strconcat(converted, "\r\n", NULL);
        }
        g_free(converted);
        return result;
    }
    if (g_ascii_strcasecmp(profile, "compact_blank") == 0) {
        char *compact = cleanup_compact_blank_lines(trimmed);
        g_free(trimmed);
        char *result = rh_cleanup_ensure_final_newline(compact);
        g_free(compact);
        return result;
    }
    /* "eclipse" and unknown ids: trim + final newline. */
    char *result = rh_cleanup_ensure_final_newline(trimmed);
    g_free(trimmed);
    return result;
}
