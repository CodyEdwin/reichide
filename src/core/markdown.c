/*
 * reichide/core/markdown.c — deterministic markdown/Javadoc → Pango markup.
 */
#include "reichide/core/markdown.h"

#include <string.h>

static void append_escaped(GString *out, const char *text, gsize len) {
    if (text == NULL || len == 0) {
        return;
    }
    char *escaped = g_markup_escape_text(text, (gssize)len);
    g_string_append(out, escaped);
    g_free(escaped);
}

static gboolean starts_with_at(const char *s, const char *end, const char *lit) {
    gsize n = strlen(lit);
    return (gsize)(end - s) >= n && memcmp(s, lit, n) == 0;
}

static const char *find_at(const char *s, const char *end, const char *lit) {
    gsize n = strlen(lit);
    if (n == 0) {
        return s;
    }
    for (const char *p = s; p + n <= end; p++) {
        if (memcmp(p, lit, n) == 0) {
            return p;
        }
    }
    return NULL;
}

/* Decode a few HTML entities to their UTF-8 characters. Returns bytes
 * consumed (1 when not an entity) and writes to @out. */
static gsize append_entity_or_escape(GString *out, const char *s,
                                     const char *end) {
    if (s < end && *s == '&') {
        static const struct {
            const char *name;
            const char *value;
        } entities[] = {
            {"&lt;", "<"},   {"&gt;", ">"},     {"&amp;", "&"},
            {"&quot;", "\""}, {"&#39;", "'"},    {"&apos;", "'"},
            {"&nbsp;", " "}, {"&hellip;", "…"},
        };
        for (gsize i = 0; i < G_N_ELEMENTS(entities); i++) {
            gsize n = strlen(entities[i].name);
            if ((gsize)(end - s) >= n && memcmp(s, entities[i].name, n) == 0) {
                char *escaped = g_markup_escape_text(entities[i].value, -1);
                g_string_append(out, escaped);
                g_free(escaped);
                return n;
            }
        }
    }
    /* Consume one UTF-8 character and escape it. */
    const char *next = g_utf8_next_char(s);
    if (next > end) {
        next = end;
    }
    append_escaped(out, s, (gsize)(next - s));
    return (gsize)(next - s);
}

/* Escape text but interpret the handful of HTML tags jdtls emits in
 * Javadoc (paragraphs, breaks, bold/italic, inline code, list items). */
static void append_javadoc_text(GString *out, const char *s, const char *end) {
    while (s < end) {
        if (*s == '<') {
            const char *close = memchr(s, '>', (gsize)(end - s));
            if (close != NULL) {
                gsize n = (gsize)(close - s + 1);
                if (n == 4 && g_ascii_strncasecmp(s, "<br>", 4) == 0) {
                    g_string_append_c(out, '\n');
                    s = close + 1;
                    continue;
                }
                if (g_ascii_strncasecmp(s, "<p>", 3) == 0 && n == 3) {
                    g_string_append(out, "\n\n");
                    s = close + 1;
                    continue;
                }
                if (g_ascii_strncasecmp(s, "<p", 2) == 0 && n == 4 &&
                    g_ascii_strncasecmp(s, "<p/>", 4) == 0) {
                    g_string_append(out, "\n\n");
                    s = close + 1;
                    continue;
                }
                if (n == 4 && g_ascii_strncasecmp(s, "</p>", 4) == 0) {
                    g_string_append(out, "\n");
                    s = close + 1;
                    continue;
                }
                if ((n == 4 && g_ascii_strncasecmp(s, "<li>", 4) == 0) ||
                    (n == 9 && g_ascii_strncasecmp(s, "<li", 3) == 0)) {
                    g_string_append(out, "• ");
                    s = close + 1;
                    continue;
                }
                if ((n == 3 && g_ascii_strncasecmp(s, "<b>", 3) == 0) ||
                    (n == 8 && g_ascii_strncasecmp(s, "<strong>", 8) == 0)) {
                    g_string_append(out, "<b>");
                    s = close + 1;
                    continue;
                }
                if ((n == 4 && g_ascii_strncasecmp(s, "</b>", 4) == 0) ||
                    (n == 9 && g_ascii_strncasecmp(s, "</strong>", 9) == 0)) {
                    g_string_append(out, "</b>");
                    s = close + 1;
                    continue;
                }
                if ((n == 3 && g_ascii_strncasecmp(s, "<i>", 3) == 0) ||
                    (n == 4 && g_ascii_strncasecmp(s, "<em>", 4) == 0)) {
                    g_string_append(out, "<i>");
                    s = close + 1;
                    continue;
                }
                if ((n == 4 && g_ascii_strncasecmp(s, "</i>", 4) == 0) ||
                    (n == 5 && g_ascii_strncasecmp(s, "</em>", 5) == 0)) {
                    g_string_append(out, "</i>");
                    s = close + 1;
                    continue;
                }
                if ((n >= 6 && g_ascii_strncasecmp(s, "<code>", 6) == 0) ||
                    (n >= 7 && g_ascii_strncasecmp(s, "<code ", 6) == 0)) {
                    g_string_append(out, "<tt>");
                    s = close + 1;
                    continue;
                }
                if (n == 7 && g_ascii_strncasecmp(s, "</code>", 7) == 0) {
                    g_string_append(out, "</tt>");
                    s = close + 1;
                    continue;
                }
                if ((n == 3 && g_ascii_strncasecmp(s, "<a ", 3) == 0) ||
                    (n == 6 && g_ascii_strncasecmp(s, "</a>", 4) == 0) ||
                    (n == 5 && g_ascii_strncasecmp(s, "</p>", 4) == 0) ||
                    (n == 5 && g_ascii_strncasecmp(s, "<ul>", 4) == 0) ||
                    (n == 6 && g_ascii_strncasecmp(s, "</ul>", 5) == 0) ||
                    (n == 5 && g_ascii_strncasecmp(s, "<ol>", 4) == 0) ||
                    (n == 6 && g_ascii_strncasecmp(s, "</ol>", 5) == 0)) {
                    s = close + 1;
                    continue;
                }
                if (n >= 5 && g_ascii_strncasecmp(s, "<pre", 4) == 0) {
                    g_string_append(out, "\n<tt>");
                    s = close + 1;
                    continue;
                }
                if (n == 6 && g_ascii_strncasecmp(s, "</pre>", 6) == 0) {
                    g_string_append(out, "</tt>\n");
                    s = close + 1;
                    continue;
                }
                /* Drop any other HTML-ish tag but keep generic comparisons
                 * like "a < b" as literal text. Tags must start with a
                 * letter, '/', or '!'. */
                if (s + 1 < close &&
                    (g_ascii_isalpha(s[1]) || s[1] == '/' || s[1] == '!')) {
                    s = close + 1;
                    continue;
                }
            }
        }
        if (starts_with_at(s, end, "{@code ")) {
            const char *body = s + 7;
            const char *close = find_at(body, end, "}");
            if (close != NULL) {
                g_string_append(out, "<tt>");
                append_escaped(out, body, (gsize)(close - body));
                g_string_append(out, "</tt>");
                s = close + 1;
                continue;
            }
        }
        if (starts_with_at(s, end, "{@literal ")) {
            const char *body = s + 10;
            const char *close = find_at(body, end, "}");
            if (close != NULL) {
                append_escaped(out, body, (gsize)(close - body));
                s = close + 1;
                continue;
            }
        }
        if (starts_with_at(s, end, "{@linkplain ") ||
            starts_with_at(s, end, "{@link ")) {
            const char *body = s + (s[7] == 'p' ? 12 : 7);
            const char *close = find_at(body, end, "}");
            if (close != NULL) {
                const char *space = memchr(body, ' ', (gsize)(close - body));
                const char *text = space != NULL ? space + 1 : body;
                while (text < close && *text == ' ') {
                    text++;
                }
                if (text < close) {
                    g_string_append(out, "<u>");
                    append_escaped(out, text, (gsize)(close - text));
                    g_string_append(out, "</u>");
                } else {
                    append_escaped(out, body, (gsize)(close - body));
                }
                s = close + 1;
                continue;
            }
        }
        if (*s == '`') {
            const char *close = memchr(s + 1, '`', (gsize)(end - s - 1));
            if (close != NULL) {
                g_string_append(out, "<tt>");
                append_escaped(out, s + 1, (gsize)(close - s - 1));
                g_string_append(out, "</tt>");
                s = close + 1;
                continue;
            }
        }
        s += append_entity_or_escape(out, s, end);
    }
}

static gboolean find_closing_delim(const char *s, const char *end,
                                   const char *delim, const char **out) {
    gsize n = strlen(delim);
    for (const char *p = s; p + n <= end; p++) {
        if (memcmp(p, delim, n) == 0) {
            *out = p;
            return TRUE;
        }
    }
    return FALSE;
}

static void inline_markdown(GString *out, const char *s, const char *end) {
    while (s < end) {
        if (*s == '[') {
            const char *rb = memchr(s, ']', (gsize)(end - s));
            if (rb != NULL && rb + 1 < end && rb[1] == '(') {
                const char *rp = memchr(rb + 2, ')', (gsize)(end - (rb + 2)));
                if (rp != NULL) {
                    g_string_append(out, "<u>");
                    append_javadoc_text(out, s + 1, rb);
                    g_string_append(out, "</u>");
                    s = rp + 1;
                    continue;
                }
            }
        }
        if (starts_with_at(s, end, "**")) {
            const char *close = NULL;
            if (find_closing_delim(s + 2, end, "**", &close) &&
                close > s + 2) {
                g_string_append(out, "<b>");
                append_javadoc_text(out, s + 2, close);
                g_string_append(out, "</b>");
                s = close + 2;
                continue;
            }
        }
        if (starts_with_at(s, end, "__")) {
            const char *close = NULL;
            if (find_closing_delim(s + 2, end, "__", &close) &&
                close > s + 2) {
                g_string_append(out, "<b>");
                append_javadoc_text(out, s + 2, close);
                g_string_append(out, "</b>");
                s = close + 2;
                continue;
            }
        }
        if (*s == '*' || *s == '_') {
            gboolean word_boundary =
                *s == '*' || s + 1 == end || !g_ascii_isalnum(s[1]);
            if (word_boundary && s + 1 < end && s[1] != *s &&
                s[1] != ' ') {
                const char *close = NULL;
                char delim[2] = {*s, '\0'};
                if (find_closing_delim(s + 1, end, delim, &close) &&
                    close > s + 1 && close[-1] != ' ') {
                    g_string_append(out, "<i>");
                    append_javadoc_text(out, s + 1, close);
                    g_string_append(out, "</i>");
                    s = close + 1;
                    continue;
                }
            }
        }
        if (*s == '`') {
            const char *close = memchr(s + 1, '`', (gsize)(end - s - 1));
            if (close != NULL) {
                g_string_append(out, "<tt>");
                append_escaped(out, s + 1, (gsize)(close - s - 1));
                g_string_append(out, "</tt>");
                s = close + 1;
                continue;
            }
        }
        if (*s == '<') {
            const char *close = memchr(s, '>', (gsize)(end - s));
            if (close != NULL && s + 1 < close &&
                (g_ascii_isalpha(s[1]) || s[1] == '/' || s[1] == '!')) {
                append_javadoc_text(out, s, close + 1);
                s = close + 1;
                continue;
            }
        }
        if (starts_with_at(s, end, "{@")) {
            const char *close = find_at(s, end, "}");
            if (close != NULL) {
                append_javadoc_text(out, s, close + 1);
                s = close + 1;
                continue;
            }
        }
        s += append_entity_or_escape(out, s, end);
    }
}

static void append_inline_line(GString *out, const char *line, const char *end,
                               gboolean force_tt) {
    /* Trim trailing \r */
    if (end > line && end[-1] == '\r') {
        end--;
    }
    if (force_tt) {
        g_string_append(out, "<tt>");
        append_escaped(out, line, (gsize)(end - line));
        g_string_append(out, "</tt>");
        return;
    }
    inline_markdown(out, line, end);
}

static gboolean is_fence(const char *line, const char *end) {
    const char *p = line;
    while (p < end && (*p == ' ' || *p == '\t')) {
        p++;
    }
    return (end - p) >= 3 && p[0] == '`' && p[1] == '`' && p[2] == '`';
}

char *rh_markdown_to_pango(const char *markdown) {
    if (markdown == NULL) {
        return g_strdup("");
    }
    GString *out = g_string_new(NULL);
    const char *p = markdown;
    gboolean in_fence = FALSE;
    gboolean first_line = TRUE;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        const char *line_end = nl != NULL ? nl : p + strlen(p);
        const char *content_end = line_end;
        gboolean is_blank = TRUE;
        for (const char *q = p; q < content_end; q++) {
            if (*q != ' ' && *q != '\t' && *q != '\r') {
                is_blank = FALSE;
                break;
            }
        }
        if (is_fence(p, content_end)) {
            in_fence = !in_fence;
            if (!in_fence) {
                g_string_append_c(out, '\n');
            }
            p = nl != NULL ? nl + 1 : line_end;
            first_line = FALSE;
            continue;
        }
        if (!first_line) {
            g_string_append_c(out, '\n');
        }
        first_line = FALSE;
        if (in_fence) {
            append_inline_line(out, p, content_end, TRUE);
        } else if (is_blank) {
            /* Preserve paragraph breaks as a newline; avoid huge gaps. */
        } else {
            const char *t = p;
            while (t < content_end && (*t == ' ' || *t == '\t')) {
                t++;
            }
            gsize lead = (gsize)(t - p);
            gsize rest = (gsize)(content_end - t);
            if (rest >= 1 && t[0] == '#') {
                while (t < content_end && *t == '#') {
                    t++;
                }
                while (t < content_end && *t == ' ') {
                    t++;
                }
                g_string_append(out, "<b>");
                append_inline_line(out, t, content_end, FALSE);
                g_string_append(out, "</b>");
            } else if (rest >= 2 && (t[0] == '-' || t[0] == '*') &&
                       t[1] == ' ') {
                g_string_append(out, "• ");
                append_inline_line(out, t + 2, content_end, FALSE);
            } else if (rest >= 2 && g_ascii_isdigit(t[0]) &&
                       t[1] == '.' && rest >= 3 && t[2] == ' ') {
                append_escaped(out, t, 2);
                g_string_append_c(out, ' ');
                append_inline_line(out, t + 3, content_end, FALSE);
            } else if (rest > 0 && t[0] == '@') {
                const char *tag_end = t;
                while (tag_end < content_end && *tag_end != ' ' &&
                       *tag_end != '\t') {
                    tag_end++;
                }
                g_string_append(out, "<b>");
                append_escaped(out, t, (gsize)(tag_end - t));
                g_string_append(out, "</b>");
                if (tag_end < content_end) {
                    append_inline_line(out, tag_end, content_end, FALSE);
                }
            } else {
                if (lead > 0 && rest > 0) {
                    /* Keep modest indentation for code-ish continuation. */
                    g_string_append(out, "  ");
                }
                append_inline_line(out, t, content_end, FALSE);
            }
        }
        p = nl != NULL ? nl + 1 : line_end;
    }
    return g_string_free(out, FALSE);
}

char *rh_markdown_to_plain(const char *markdown) {
    char *pango = rh_markdown_to_pango(markdown);
    char *plain = NULL;
    /* Strip the small set of Pango tags we emit. */
    GRegex *re = g_regex_new("</?(?:b|i|tt|u)>", 0, 0, NULL);
    plain = g_regex_replace_literal(re, pango, -1, 0, "", 0, NULL);
    g_regex_unref(re);
    g_free(pango);
    return plain != NULL ? plain : g_strdup("");
}
