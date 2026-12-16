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
