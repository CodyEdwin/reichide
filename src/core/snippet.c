/*
 * reichide/core/snippet.c — LSP snippet expansion + Java placeholder defaults.
 */
#include "reichide/core/snippet.h"

#include <limits.h>
#include <string.h>

typedef struct {
    int index;
    int start;
    int end;
} ParserStop;

typedef struct {
    GString *out;
    int chars;
    int best_index;
    gboolean have_best;
    int best_start;
    int best_end;
    gboolean have_zero;
    int zero_start;
    int zero_end;
    GArray *stops; /* ParserStop, one per unique positive tabstop */
    const char *const *defaults;
    const gboolean *omit;
    guint n_placeholders;
    const RhSnippetContext *ctx;
} SnippetParser;

static void append_bytes(SnippetParser *sp, const char *data, gsize len) {
    g_string_append_len(sp->out, data, (gssize)len);
    sp->chars += (int)g_utf8_strlen(data, (gssize)len);
}

static void append_text(SnippetParser *sp, const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    append_bytes(sp, text, strlen(text));
}

static void parser_record(SnippetParser *sp, int index, int start, int end) {
    if (index < 0 || index > 100000) {
        return;
    }
    /* Empty quotes ("") or ('') keep the caret between the quotes instead of
     * selecting the quotes, matching Eclipse's argument template behavior. */
    if (end - start == 2) {
        const char *p = g_utf8_offset_to_pointer(sp->out->str, start);
        if ((p[0] == '"' && p[1] == '"') ||
            (p[0] == '\'' && p[1] == '\'')) {
            start++;
            end = start;
        }
    }
    if (index == 0) {
        if (!sp->have_zero) {
            sp->have_zero = TRUE;
            sp->zero_start = start;
            sp->zero_end = end;
        }
        return;
    }
    if (sp->stops != NULL) {
        gboolean seen = FALSE;
        for (guint i = 0; i < sp->stops->len; i++) {
            ParserStop *existing = &g_array_index(sp->stops, ParserStop, i);
            if (existing->index == index) {
                seen = TRUE;
                break;
            }
        }
        if (!seen) {
            ParserStop stop = {.index = index, .start = start, .end = end};
            g_array_append_val(sp->stops, stop);
        }
    }
    if (!sp->have_best || index < sp->best_index) {
        sp->have_best = TRUE;
        sp->best_index = index;
        sp->best_start = start;
        sp->best_end = end;
    }
}

static gint compare_parser_stops(gconstpointer a, gconstpointer b) {
    const ParserStop *sa = a;
    const ParserStop *sb = b;
    return sa->index < sb->index ? -1 : sa->index > sb->index ? 1 : 0;
}

/* Skip the raw default/choice/transform portion of ${N...} up to its closing
 * brace, respecting escapes and nested ${...} expressions. */
static const char *skip_placeholder_body(const char *p, const char *end,
                                         char kind) {
    if (kind == '|') {
        while (p < end) {
            if (*p == '\\' && p + 1 < end) {
                p += 2;
                continue;
            }
            if (*p == '|' && p + 1 < end && p[1] == '}') {
                return p + 2;
            }
            p = g_utf8_next_char(p);
        }
        return end;
    }
    int depth = 1;
    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            p += 2;
            continue;
        }
        if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            depth--;
            if (depth == 0) {
                return p + 1;
            }
        }
        p = g_utf8_next_char(p);
    }
    return end;
}

static void parser_remove_trailing_comma(SnippetParser *sp) {
    if (sp == NULL || sp->out == NULL) {
        return;
    }
    gsize len = sp->out->len;
    if (len >= 2 && sp->out->str[len - 2] == ',' &&
        sp->out->str[len - 1] == ' ') {
        g_string_truncate(sp->out, len - 2);
        sp->chars--;
        return;
    }
    if (len >= 1 && sp->out->str[len - 1] == ',') {
        g_string_truncate(sp->out, len - 1);
        sp->chars--;
    }
}

static gboolean snippet_var_is(const char *name, gsize len, const char *lit) {
    return len == strlen(lit) && g_ascii_strncasecmp(name, lit, len) == 0;
}

/* Resolve a template variable name to a newly allocated value, or NULL when
 * unknown. Known variables with missing context fields resolve to "". */
static char *snippet_lookup_variable(const RhSnippetContext *ctx,
                                     const char *name, gsize len) {
    if (ctx == NULL) {
        return NULL;
    }
    const char *plain = "";
    if (snippet_var_is(name, len, "user") ||
        snippet_var_is(name, len, "username")) {
        return g_strdup(ctx->user != NULL ? ctx->user : plain);
    }
    if (snippet_var_is(name, len, "date") ||
        snippet_var_is(name, len, "current_date")) {
        return g_strdup(ctx->date != NULL ? ctx->date : plain);
    }
    if (snippet_var_is(name, len, "time") ||
        snippet_var_is(name, len, "current_time")) {
        return g_strdup(ctx->time != NULL ? ctx->time : plain);
    }
    if (snippet_var_is(name, len, "year") ||
        snippet_var_is(name, len, "current_year") ||
        snippet_var_is(name, len, "month") ||
        snippet_var_is(name, len, "current_month") ||
        snippet_var_is(name, len, "day") ||
        snippet_var_is(name, len, "current_day")) {
        if (ctx->date == NULL || strlen(ctx->date) < 10) {
            return g_strdup(plain);
        }
        if (snippet_var_is(name, len, "year") ||
            snippet_var_is(name, len, "current_year")) {
            return g_strndup(ctx->date, 4);
        }
        if (snippet_var_is(name, len, "month") ||
            snippet_var_is(name, len, "current_month")) {
            return g_strndup(ctx->date + 5, 2);
        }
        return g_strndup(ctx->date + 8, 2);
    }
    if (snippet_var_is(name, len, "hour") ||
        snippet_var_is(name, len, "current_hour") ||
        snippet_var_is(name, len, "minute") ||
        snippet_var_is(name, len, "current_minute") ||
        snippet_var_is(name, len, "second") ||
        snippet_var_is(name, len, "current_second")) {
        if (ctx->time == NULL || strlen(ctx->time) < 8) {
            return g_strdup(plain);
        }
        if (snippet_var_is(name, len, "hour") ||
            snippet_var_is(name, len, "current_hour")) {
            return g_strndup(ctx->time, 2);
        }
        if (snippet_var_is(name, len, "minute") ||
            snippet_var_is(name, len, "current_minute")) {
            return g_strndup(ctx->time + 3, 2);
        }
        return g_strndup(ctx->time + 6, 2);
    }
    if (snippet_var_is(name, len, "filename") ||
        snippet_var_is(name, len, "tm_filename")) {
        return g_strdup(ctx->filename != NULL ? ctx->filename : plain);
    }
    if (snippet_var_is(name, len, "filename_base") ||
        snippet_var_is(name, len, "tm_filename_base")) {
        return g_strdup(ctx->filename_base != NULL ? ctx->filename_base
                                                   : plain);
    }
    if (snippet_var_is(name, len, "directory") ||
        snippet_var_is(name, len, "tm_directory")) {
        return g_strdup(ctx->directory != NULL ? ctx->directory : plain);
    }
    if (snippet_var_is(name, len, "filepath") ||
        snippet_var_is(name, len, "tm_filepath")) {
        return g_strdup(ctx->filepath != NULL ? ctx->filepath : plain);
    }
    if (snippet_var_is(name, len, "workspace") ||
        snippet_var_is(name, len, "workspace_name") ||
        snippet_var_is(name, len, "project_name")) {
        return g_strdup(ctx->workspace != NULL ? ctx->workspace : plain);
    }
    if (snippet_var_is(name, len, "enclosing_type") ||
        snippet_var_is(name, len, "primary_type_name")) {
        return g_strdup(ctx->enclosing_type != NULL ? ctx->enclosing_type
                                                    : plain);
    }
    return NULL;
}

static void parse_fragment(const char **pp, const char *end, SnippetParser *sp,
                           gboolean stop_at_brace);

static const char *parse_choice_default(const char *p, const char *end,
                                        GString *chosen) {
    /* p points just after '|'. First option ends at unescaped ',' or '|'. */
    const char *start = p;
    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            p += 2;
            continue;
        }
        if (*p == ',' || (*p == '|' && p + 1 < end && p[1] == '}')) {
            if (chosen != NULL) {
                for (const char *q = start; q < p; q++) {
                    if (*q == '\\' && q + 1 < p) {
                        q++;
                    }
                    g_string_append_c(chosen, *q);
                }
            }
            return p;
        }
        p = g_utf8_next_char(p);
    }
    return end;
}

static void parse_fragment(const char **pp, const char *end, SnippetParser *sp,
                           gboolean stop_at_brace) {
    const char *p = *pp;
    while (p < end) {
        if (stop_at_brace && *p == '}') {
            p++;
            break;
        }
        if (*p == '\\' && p + 1 < end) {
            const char *next = g_utf8_next_char(p + 1);
            append_bytes(sp, p + 1, (gsize)(next - (p + 1)));
            p = next;
            continue;
        }
        if (*p == '$' && p + 1 < end) {
            if (g_ascii_isdigit(p[1])) {
                p++;
                int index = 0;
                while (p < end && g_ascii_isdigit(*p)) {
                    index = index * 10 + (*p - '0');
                    p++;
                }
                parser_record(sp, index, sp->chars, sp->chars);
                continue;
            }
            if (p[1] == '{') {
                const char *q = p + 2;
                if (q < end &&
                    (g_ascii_isalpha(*q) || *q == '_')) {
                    const char *name_start = q;
                    while (q < end &&
                           (g_ascii_isalnum(*q) || *q == '_')) {
                        q++;
                    }
                    if (q < end && *q == '}') {
                        char *value = snippet_lookup_variable(
                            sp->ctx, name_start, (gsize)(q - name_start));
                        if (value != NULL) {
                            append_text(sp, value);
                            g_free(value);
                        } else {
                            append_bytes(sp, p, (gsize)(q + 1 - p));
                        }
                        p = q + 1;
                        continue;
                    }
                }
                gboolean has_digits = FALSE;
                int index = 0;
                while (q < end && g_ascii_isdigit(*q)) {
                    has_digits = TRUE;
                    index = index * 10 + (*q - '0');
                    q++;
                }
                if (!has_digits || q >= end) {
                    append_bytes(sp, p, 2);
                    p += 2;
                    continue;
                }
                gboolean omit = sp->omit != NULL && index >= 1 &&
                    (guint)index <= sp->n_placeholders &&
                    sp->omit[index - 1];
                if (*q == '}') {
                    q++;
                    if (omit) {
                        parser_remove_trailing_comma(sp);
                    } else {
                        parser_record(sp, index, sp->chars, sp->chars);
                    }
                    p = q;
                    continue;
                }
                const char *override = NULL;
                if (sp->defaults != NULL && index >= 1 &&
                    (guint)index <= sp->n_placeholders) {
                    override = sp->defaults[index - 1];
                }
                if (*q == ':') {
                    q++;
                    if (override != NULL) {
                        q = skip_placeholder_body(q, end, ':');
                        int start = sp->chars;
                        append_text(sp, override);
                        parser_record(sp, index, start, sp->chars);
                        p = q;
                        continue;
                    }
                    if (omit) {
                        q = skip_placeholder_body(q, end, ':');
                        parser_remove_trailing_comma(sp);
                        p = q;
                        continue;
                    }
                    int start = sp->chars;
                    parse_fragment(&q, end, sp, TRUE);
                    parser_record(sp, index, start, sp->chars);
                    p = q;
                    continue;
                }
                if (*q == '|') {
                    q++;
                    GString *choice = g_string_new(NULL);
                    const char *stop = parse_choice_default(q, end, choice);
                    if (stop < end && *stop == '|' && stop + 1 < end &&
                        stop[1] == '}') {
                        stop += 2;
                    } else if (stop < end) {
                        stop = skip_placeholder_body(stop, end, '|');
                    }
                    if (omit) {
                        parser_remove_trailing_comma(sp);
                    } else if (override != NULL) {
                        int start = sp->chars;
                        append_text(sp, override);
                        parser_record(sp, index, start, sp->chars);
                    } else {
                        int start = sp->chars;
                        append_text(sp, choice->str);
                        parser_record(sp, index, start, sp->chars);
                    }
                    g_string_free(choice, TRUE);
                    p = stop;
                    continue;
                }
                if (*q == '/') {
                    q++;
                    q = skip_placeholder_body(q, end, '/');
                    if (omit) {
                        parser_remove_trailing_comma(sp);
                    } else if (override != NULL) {
                        int start = sp->chars;
                        append_text(sp, override);
                        parser_record(sp, index, start, sp->chars);
                    } else {
                        parser_record(sp, index, sp->chars, sp->chars);
                    }
                    p = q;
                    continue;
                }
                /* Unknown placeholder suffix: emit `${` literally. */
                append_bytes(sp, p, 2);
                p += 2;
                continue;
            }
        }
        const char *next = g_utf8_next_char(p);
        append_bytes(sp, p, (gsize)(next - p));
        p = next;
    }
    *pp = p;
}

void rh_snippet_result_clear(RhSnippetResult *result) {
    if (result == NULL) {
        return;
    }
    g_free(result->text);
    result->text = NULL;
    result->sel_start = 0;
    result->sel_end = 0;
    if (result->stops != NULL) {
        g_array_unref(result->stops);
        result->stops = NULL;
    }
    result->exit_pos = 0;
}

gboolean rh_snippet_expand_ex(const char *snippet,
                              const char *const *placeholder_defaults,
                              const gboolean *omit_placeholder,
                              guint n_placeholders,
                              const RhSnippetContext *context,
                              RhSnippetResult *out) {
    if (out == NULL || snippet == NULL) {
        return FALSE;
    }
    out->text = NULL;
    out->sel_start = 0;
    out->sel_end = 0;
    out->stops = NULL;
    out->exit_pos = 0;
    if (!g_utf8_validate(snippet, -1, NULL)) {
        return FALSE;
    }
    SnippetParser sp = {
        .out = g_string_new(NULL),
        .best_index = INT_MAX,
        .stops = g_array_new(FALSE, FALSE, sizeof(ParserStop)),
        .defaults = placeholder_defaults,
        .omit = omit_placeholder,
        .n_placeholders = n_placeholders,
        .ctx = context,
    };
    const char *p = snippet;
    const char *end = snippet + strlen(snippet);
    parse_fragment(&p, end, &sp, FALSE);
    if (sp.have_best) {
        out->sel_start = sp.best_start;
        out->sel_end = sp.best_end;
    } else if (sp.have_zero) {
        out->sel_start = sp.zero_start;
        out->sel_end = sp.zero_end;
    } else {
        int fallback = sp.chars;
        const char *paren = g_strstr_len(sp.out->str, -1, "()");
        if (paren != NULL) {
            fallback = (int)g_utf8_strlen(sp.out->str,
                                          (gssize)(paren - sp.out->str)) + 1;
        }
        out->sel_start = fallback;
        out->sel_end = fallback;
    }
    g_array_sort(sp.stops, compare_parser_stops);
    out->stops = g_array_new(FALSE, FALSE, sizeof(RhSnippetStop));
    for (guint i = 0; i < sp.stops->len; i++) {
        ParserStop *ps = &g_array_index(sp.stops, ParserStop, i);
        RhSnippetStop stop = {.start = ps->start, .end = ps->end};
        g_array_append_val(out->stops, stop);
    }
    g_array_unref(sp.stops);
    out->exit_pos = sp.have_zero ? sp.zero_start : sp.chars;
    out->text = g_string_free(sp.out, FALSE);
    return TRUE;
}

gboolean rh_snippet_expand(const char *snippet,
                           const char *const *placeholder_defaults,
                           const gboolean *omit_placeholder,
                           guint n_placeholders,
                           RhSnippetResult *out) {
    return rh_snippet_expand_ex(snippet, placeholder_defaults,
                                omit_placeholder, n_placeholders, NULL, out);
}

static char *trimmed_copy(const char *start, const char *end) {
    while (start < end && g_ascii_isspace(*start)) {
        start++;
    }
    while (end > start && g_ascii_isspace(end[-1])) {
        end--;
    }
    return g_strndup(start, (gsize)(end - start));
}

char *rh_snippet_java_default(const char *type,
                              gboolean *cursor_inside_quotes) {
    if (cursor_inside_quotes != NULL) {
        *cursor_inside_quotes = FALSE;
    }
    if (type == NULL) {
        return g_strdup("null");
    }
    char *clean = g_strdup(type);
    g_strstrip(clean);
    /* Drop leading annotations/final modifiers on parameter types. */
    while (clean[0] == '@') {
        char *space = strchr(clean, ' ');
        if (space == NULL) {
            break;
        }
        memmove(clean, space + 1, strlen(space + 1) + 1);
        g_strstrip(clean);
    }
    if (g_str_has_prefix(clean, "final ")) {
        memmove(clean, clean + 6, strlen(clean + 6) + 1);
    }
    gboolean varargs = g_str_has_suffix(clean, "...");
    if (varargs) {
        clean[strlen(clean) - 3] = '\0';
    }
    /* Array types -> new T[0] for primitive/simple element types. */
    gsize len = strlen(clean);
    if (len >= 2 && strcmp(clean + len - 2, "[]") == 0) {
        char *base = g_strndup(clean, len - 2);
        g_strstrip(base);
        gboolean simple = base[0] != '\0' && strchr(base, '<') == NULL &&
            strchr(base, '.') == NULL && strchr(base, ' ') == NULL &&
            strchr(base, ',') == NULL && strchr(base, '?') == NULL;
        char *result = NULL;
        if (simple) {
            result = g_strdup_printf("new %s[0]", base);
        } else {
            result = g_strdup("null");
        }
        g_free(base);
        g_free(clean);
        return result;
    }
    const char *base = clean;
    const char *dot = strrchr(base, '.');
    if (dot != NULL) {
        base = dot + 1;
    }
    char *result = NULL;
    if (strcmp(base, "String") == 0 || strcmp(base, "CharSequence") == 0) {
        result = g_strdup("\"\"");
        if (cursor_inside_quotes != NULL) {
            *cursor_inside_quotes = TRUE;
        }
    } else if (strcmp(base, "char") == 0 || strcmp(base, "Character") == 0) {
        result = g_strdup("''");
        if (cursor_inside_quotes != NULL) {
            *cursor_inside_quotes = TRUE;
        }
    } else if (strcmp(base, "boolean") == 0 ||
               strcmp(base, "Boolean") == 0) {
        result = g_strdup("false");
    } else if (strcmp(base, "byte") == 0 || strcmp(base, "short") == 0 ||
               strcmp(base, "int") == 0 || strcmp(base, "long") == 0 ||
               strcmp(base, "Byte") == 0 || strcmp(base, "Short") == 0 ||
               strcmp(base, "Integer") == 0 || strcmp(base, "Long") == 0) {
        result = g_strdup("0");
    } else if (strcmp(base, "float") == 0 || strcmp(base, "Float") == 0) {
        result = g_strdup("0.0f");
    } else if (strcmp(base, "double") == 0 || strcmp(base, "Double") == 0) {
        result = g_strdup("0.0");
    } else {
        result = g_strdup(varargs ? "null" : "null");
    }
    g_free(clean);
    return result;
}

static void split_type_and_name(const char *chunk, char **out_type,
                                char **out_name) {
    gsize len = strlen(chunk);
    int angle = 0;
    gsize last_space = (gsize)-1;
    for (gsize i = 0; i < len; i++) {
        char c = chunk[i];
        if (c == '<') {
            angle++;
        } else if (c == '>' && angle > 0) {
            angle--;
        } else if (g_ascii_isspace(c) && angle == 0) {
            last_space = i;
        }
    }
    if (last_space == (gsize)-1) {
        *out_type = g_strdup(chunk);
        *out_name = g_strdup("");
        return;
    }
    *out_type = trimmed_copy(chunk, chunk + last_space);
    *out_name = trimmed_copy(chunk + last_space + 1, chunk + len);
    /* If the suffix after the last space is not an identifier (e.g. a
     * multi-word type or generic), treat the whole chunk as a type. */
    gboolean name_ok = (*out_name)[0] != '\0';
    for (const char *p = *out_name; *p != '\0' && name_ok; p++) {
        if (!(g_ascii_isalnum(*p) || *p == '_' || *p == '$')) {
            name_ok = FALSE;
        }
    }
    if (!name_ok) {
        g_free(*out_type);
        g_free(*out_name);
        *out_type = trimmed_copy(chunk, chunk + len);
        *out_name = g_strdup("");
    }
}

GPtrArray *rh_snippet_param_types_from_label(const char *label) {
    GPtrArray *types = g_ptr_array_new_with_free_func(g_free);
    if (label == NULL) {
        return types;
    }
    const char *open = strchr(label, '(');
    if (open == NULL) {
        return types;
    }
    const char *p = open + 1;
    const char *end = p + strlen(p);
    const char *close = NULL;
    int paren = 0;
    int angle = 0;
    for (const char *q = p; q < end; q++) {
        if (*q == '<') {
            angle++;
        } else if (*q == '>' && angle > 0) {
            angle--;
        } else if (angle == 0 && *q == '(') {
            paren++;
        } else if (angle == 0 && *q == ')') {
            if (paren == 0) {
                close = q;
                break;
            }
            paren--;
        }
    }
    if (close == NULL) {
        return types;
    }
    const char *start = p;
    angle = 0;
    paren = 0;
    int bracket = 0;
    for (const char *q = p; q <= close; q++) {
        char c = (q < close) ? *q : ',';
        if (c == '<') {
            angle++;
        } else if (c == '>' && angle > 0) {
            angle--;
        } else if (c == '(') {
            paren++;
        } else if (c == ')' && paren > 0) {
            paren--;
        } else if (c == '[') {
            bracket++;
        } else if (c == ']' && bracket > 0) {
            bracket--;
        }
        if (c == ',' && angle == 0 && paren == 0 && bracket == 0) {
            char *chunk = trimmed_copy(start, q);
            if (chunk[0] != '\0') {
                char *type = NULL;
                char *name = NULL;
                split_type_and_name(chunk, &type, &name);
                if (type != NULL && type[0] != '\0') {
                    g_ptr_array_add(types, g_strdup(type));
                }
                g_free(type);
                g_free(name);
            }
            g_free(chunk);
            start = q + 1;
        }
    }
    return types;
}
