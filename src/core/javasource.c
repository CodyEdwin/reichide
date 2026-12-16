/*
 * reichide/core/javasource.c — heuristic Java structure scanner.
 *
 * The scanner first blanks comments, strings, chars and text blocks (keeping
 * byte length and newlines intact), tokenizes the result, precomputes bracket
 * matches, and then walks declaration scopes. Heuristics are deterministic and
 * intentionally conservative: missing a nested local class is preferable to
 * emitting bogus outline rows.
 */
#include "reichide/core/javasource.h"

#include <string.h>

typedef enum {
    TOK_IDENT = 0,
    TOK_PUNCT,
} TokKind;

typedef struct {
    TokKind kind;
    int start;   /* byte offset */
    int len;     /* bytes */
    int line;    /* 1-based */
} Tok;

typedef struct {
    Tok *items;
    int len;
    int cap;
    int *match;  /* matching bracket token index or -1 */
} TokList;

static void tokens_free(TokList *tl) {
    if (tl == NULL) {
        return;
    }
    g_free(tl->items);
    g_free(tl->match);
    g_free(tl);
}

static void tokens_push(TokList *tl, TokKind kind, int start, int len,
                        int line) {
    if (tl->len == tl->cap) {
        tl->cap = tl->cap == 0 ? 128 : tl->cap * 2;
        tl->items = g_renew(Tok, tl->items, (gsize)tl->cap);
    }
    tl->items[tl->len++] = (Tok){kind, start, len, line};
}

static gboolean is_ident_start(unsigned char c) {
    return g_ascii_isalpha(c) || c == '_' || c == '$' || (c & 0x80) != 0;
}

static gboolean is_ident_part(unsigned char c) {
    return g_ascii_isalnum(c) || c == '_' || c == '$' || (c & 0x80) != 0;
}

/* Replace comment/string/char contents with spaces while preserving length
 * and line breaks. */
static char *strip_java_noise(const char *text) {
    gsize n = text != NULL ? strlen(text) : 0;
    char *out = g_malloc(n + 1);
    memcpy(out, text != NULL ? text : "", n);
    out[n] = '\0';
    gsize i = 0;
    while (i < n) {
        if (out[i] == '/' && i + 1 < n && out[i + 1] == '/') {
            while (i < n && out[i] != '\n') {
                out[i++] = ' ';
            }
            continue;
        }
        if (out[i] == '/' && i + 1 < n && out[i + 1] == '*') {
            out[i++] = ' ';
            out[i++] = ' ';
            while (i < n) {
                if (out[i] == '*' && i + 1 < n && out[i + 1] == '/') {
                    out[i++] = ' ';
                    out[i++] = ' ';
                    break;
                }
                if (out[i] != '\n') {
                    out[i] = ' ';
                }
                i++;
            }
            continue;
        }
        if (out[i] == '"' && i + 2 < n && out[i + 1] == '"' &&
            out[i + 2] == '"') {
            i += 3;
            while (i < n) {
                if (out[i] == '"' && i + 2 < n && out[i + 1] == '"' &&
                    out[i + 2] == '"') {
                    i += 3;
                    break;
                }
                if (out[i] != '\n') {
                    out[i] = ' ';
                }
                i++;
            }
            continue;
        }
        if (out[i] == '"' || out[i] == '\'') {
            char quote = out[i++];
            while (i < n) {
                if (out[i] == '\\' && i + 1 < n) {
                    out[i] = ' ';
                    if (out[i + 1] != '\n') {
                        out[i + 1] = ' ';
                    }
                    i += 2;
                    continue;
                }
                if (out[i] == quote) {
                    i++;
                    break;
                }
                if (out[i] != '\n') {
                    out[i] = ' ';
                }
                i++;
            }
            continue;
        }
        i++;
    }
    return out;
}

static TokList *tokenize(const char *cleaned) {
    TokList *tl = g_new0(TokList, 1);
    int line = 1;
    int n = (int)strlen(cleaned);
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)cleaned[i];
        if (c == '\n') {
            line++;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f') {
            i++;
            continue;
        }
        if (is_ident_start(c)) {
            int start = i;
            i++;
            while (i < n && is_ident_part((unsigned char)cleaned[i])) {
                i++;
            }
            tokens_push(tl, TOK_IDENT, start, i - start, line);
            continue;
        }
        if (g_ascii_isdigit(c)) {
            int start = i;
            i++;
            while (i < n && (g_ascii_isalnum((unsigned char)cleaned[i]) ||
                             cleaned[i] == '_' || cleaned[i] == '.')) {
                i++;
            }
            tokens_push(tl, TOK_IDENT, start, i - start, line);
            continue;
        }
        tokens_push(tl, TOK_PUNCT, i, 1, line);
        i++;
    }
    tl->match = g_new(int, MAX(tl->len, 1));
    for (int k = 0; k < tl->len; k++) {
        tl->match[k] = -1;
    }
    int *stack = g_new(int, MAX(tl->len, 1));
    int top = 0;
    for (int k = 0; k < tl->len; k++) {
        if (tl->items[k].kind != TOK_PUNCT) {
            continue;
        }
        char ch = cleaned[tl->items[k].start];
        if (ch == '(' || ch == '{' || ch == '[' || ch == '<') {
            stack[top++] = k;
        } else if (ch == ')' || ch == '}' || ch == ']' || ch == '>') {
            char open = ch == ')' ? '(' : ch == '}' ? '{' : ch == ']' ? '[' : '<';
            /* Find nearest matching opener; tolerate generics `>>`. */
            for (int s = top - 1; s >= 0; s--) {
                int idx = stack[s];
                if (tl->items[idx].kind == TOK_PUNCT &&
                    cleaned[tl->items[idx].start] == open) {
                    tl->match[idx] = k;
                    tl->match[k] = idx;
                    for (int t = s; t < top - 1; t++) {
                        stack[t] = stack[t + 1];
                    }
                    top--;
                    break;
                }
            }
        }
    }
    g_free(stack);
    return tl;
}

static gboolean tok_is(const char *cleaned, const TokList *tl, int idx,
                       const char *text) {
    if (idx < 0 || idx >= tl->len) {
        return FALSE;
    }
    const Tok *t = &tl->items[idx];
    gsize n = strlen(text);
    return (gsize)t->len == n &&
           memcmp(cleaned + t->start, text, n) == 0;
}

static char *tok_str(const char *cleaned, const TokList *tl, int idx) {
    if (idx < 0 || idx >= tl->len) {
        return g_strdup("");
    }
    return g_strndup(cleaned + tl->items[idx].start,
                     (gsize)tl->items[idx].len);
}

static int byte_to_char_offset(const char *text, int byte_offset) {
    if (byte_offset < 0) {
        return 0;
    }
    if ((gsize)byte_offset > strlen(text)) {
        byte_offset = (int)strlen(text);
    }
    return (int)g_utf8_pointer_to_offset(text, text + byte_offset);
}

static int line_for_byte(const char *text, int byte_offset) {
    int line = 1;
    int limit = MIN(byte_offset, (int)strlen(text));
    for (int i = 0; i < limit; i++) {
        if (text[i] == '\n') {
            line++;
        }
    }
    return line;
}

static gboolean is_control_keyword(const char *cleaned, const TokList *tl,
                                   int idx) {
    static const char *const keywords[] = {
        "if", "for", "while", "switch", "catch", "synchronized", "return",
        "throw", "new", "do", "else", "try", "assert", "case", "super",
        "this", "class", "interface", "enum", "record", "package", "import",
    };
    for (gsize i = 0; i < G_N_ELEMENTS(keywords); i++) {
        if (tok_is(cleaned, tl, idx, keywords[i])) {
            return TRUE;
        }
    }
    return FALSE;
}

static char *join_tokens(const char *cleaned, const TokList *tl, int a, int b) {
    GString *out = g_string_new(NULL);
    for (int i = a; i <= b && i < tl->len; i++) {
        if (i < 0) {
            continue;
        }
        const Tok *t = &tl->items[i];
        char *part = g_strndup(cleaned + t->start, (gsize)t->len);
        if (out->len > 0 && part[0] != ')' && part[0] != ']' &&
            part[0] != ',' && part[0] != '.' && part[0] != '>' &&
            !(out->str[out->len - 1] == '(' ||
              out->str[out->len - 1] == '<' ||
              out->str[out->len - 1] == '[' ||
              out->str[out->len - 1] == '.' ||
              out->str[out->len - 1] == '@')) {
            g_string_append_c(out, ' ');
        }
        if (part[0] == '(' || part[0] == '<' || part[0] == '[' ||
            part[0] == '.' || part[0] == ',') {
            while (out->len > 0 && out->str[out->len - 1] == ' ') {
                g_string_truncate(out, out->len - 1);
            }
        }
        g_string_append(out, part);
        g_free(part);
    }
    return g_string_free(out, FALSE);
}

static void add_symbol(GPtrArray *out, const char *text, const char *cleaned,
                       const TokList *tl, int start_tok, int end_tok,
                       const char *name, const char *container,
                       RhJavaSymbolKind kind, int depth) {
    if (tl->len == 0 || start_tok < 0 || start_tok >= tl->len ||
        end_tok < start_tok || end_tok >= tl->len) {
        return;
    }
    RhJavaSymbol *sym = g_new0(RhJavaSymbol, 1);
    sym->name = g_strdup(name != NULL ? name : "");
    sym->container = g_strdup(container != NULL ? container : "");
    int detail_end = end_tok;
    sym->detail = kind == RH_JAVA_KIND_METHOD ||
                          kind == RH_JAVA_KIND_CONSTRUCTOR
                      ? join_tokens(cleaned, tl, start_tok, detail_end)
                      : g_strdup("");
    sym->kind = kind;
    int start_byte = tl->items[start_tok].start;
    int end_byte = tl->items[end_tok].start + tl->items[end_tok].len;
    sym->start_char = byte_to_char_offset(text, start_byte);
    sym->end_char = byte_to_char_offset(text, end_byte);
    sym->line = line_for_byte(text, start_byte);
    sym->depth = depth;
    g_ptr_array_add(out, sym);
}

/* Forward declaration for recursive scope walker. */
static void parse_scope(const char *text, const char *cleaned, TokList *tl,
                        int scope_start, int scope_end, const char *container,
                        int depth, gboolean type_body, GPtrArray *out);

static void parse_field_statement(const char *text, const char *cleaned,
                                  TokList *tl, int a, int b,
                                  const char *container, int depth,
                                  GPtrArray *out) {
    /* @b is the ';' token index (exclusive end). */
    int end = b - 1;
    if (end < a) {
        return;
    }
    int eq = -1;
    for (int i = a; i < b; i++) {
        if (tok_is(cleaned, tl, i, "(")) {
            return; /* method/annotation, not a field */
        }
        if (tok_is(cleaned, tl, i, "=")) {
            eq = i;
            break;
        }
    }
    int candidate_end = eq >= 0 ? eq - 1 : end;
    int name_idx = -1;
    for (int i = candidate_end; i >= a; i--) {
        if (tl->items[i].kind == TOK_IDENT &&
            !is_control_keyword(cleaned, tl, i)) {
            name_idx = i;
            break;
        }
        if (tok_is(cleaned, tl, i, "]")) {
            continue;
        }
        if (!tok_is(cleaned, tl, i, ">") && !tok_is(cleaned, tl, i, ",")) {
            if (tl->items[i].kind == TOK_IDENT) {
                break;
            }
        }
    }
    if (name_idx <= a) {
        return;
    }
    /* Need a type token before the name (at least one ident/keyword). */
    gboolean has_type = FALSE;
    for (int i = a; i < name_idx; i++) {
        if (tl->items[i].kind == TOK_IDENT) {
            const char *kw = NULL;
            static const char *const skip[] = {
                "public", "protected", "private", "static", "final",
                "transient", "volatile", "abstract", "default", "sealed",
                "synchronized", "native", "strictfp",
            };
            for (gsize k = 0; k < G_N_ELEMENTS(skip); k++) {
                if (tok_is(cleaned, tl, i, skip[k])) {
                    kw = skip[k];
                    break;
                }
            }
            if (kw == NULL) {
                has_type = TRUE;
                break;
            }
        }
    }
    if (!has_type) {
        return;
    }
    /* Skip import/package/return-like top-level pseudo-fields. */
    if (tok_is(cleaned, tl, a, "import") || tok_is(cleaned, tl, a, "package") ||
        tok_is(cleaned, tl, a, "return")) {
        return;
    }
    char *name = tok_str(cleaned, tl, name_idx);
    add_symbol(out, text, cleaned, tl, a, b - 1, name, container,
               RH_JAVA_KIND_FIELD, depth);
    g_free(name);
}

static void parse_scope(const char *text, const char *cleaned, TokList *tl,
                        int scope_start, int scope_end, const char *container,
                        int depth, gboolean type_body, GPtrArray *out) {
    int i = scope_start;
    int stmt_start = scope_start;
    while (i < scope_end) {
        /* Skip annotations: @Foo(...) or @interface (handled as type). */
        if (tok_is(cleaned, tl, i, "@") && i + 1 < scope_end &&
            tok_is(cleaned, tl, i + 1, "interface")) {
            /* annotation type declaration */
            int keyword = i + 1;
            int name_idx = keyword + 1;
            if (name_idx < scope_end && tl->items[name_idx].kind == TOK_IDENT) {
                int j = name_idx + 1;
                while (j < scope_end && !tok_is(cleaned, tl, j, "{") &&
                       !tok_is(cleaned, tl, j, ";")) {
                    j++;
                }
                if (j < scope_end && tok_is(cleaned, tl, j, "{") &&
                    tl->match[j] > j && tl->match[j] < scope_end) {
                    char *name = tok_str(cleaned, tl, name_idx);
                    add_symbol(out, text, cleaned, tl, stmt_start, tl->match[j],
                               name, container, RH_JAVA_KIND_ANNOTATION,
                               depth);
                    parse_scope(text, cleaned, tl, j + 1, tl->match[j], name,
                                depth + 1, TRUE, out);
                    g_free(name);
                    i = tl->match[j] + 1;
                    stmt_start = i;
                    continue;
                }
            }
        }
        if (tok_is(cleaned, tl, i, "@") && i + 1 < scope_end) {
            /* Annotation usage: @Name or @qualified.Name(args). */
            int j = i + 1;
            if (j < scope_end && tl->items[j].kind == TOK_IDENT) {
                j++;
                while (j + 1 < scope_end && tok_is(cleaned, tl, j, ".") &&
                       tl->items[j + 1].kind == TOK_IDENT) {
                    j += 2;
                }
                if (j < scope_end && tok_is(cleaned, tl, j, "(") &&
                    tl->match[j] > j) {
                    j = tl->match[j] + 1;
                }
                i = j;
                continue;
            }
        }
        if (tok_is(cleaned, tl, i, ";")) {
            if (type_body) {
                parse_field_statement(text, cleaned, tl, stmt_start, i,
                                      container, depth, out);
            }
            i++;
            stmt_start = i;
            continue;
        }
        if (tok_is(cleaned, tl, i, "}")) {
            i++;
            stmt_start = i;
            continue;
        }
        if (tok_is(cleaned, tl, i, "{")) {
            if (tl->match[i] > i && tl->match[i] < scope_end) {
                i = tl->match[i] + 1;
            } else {
                i++;
            }
            stmt_start = i;
            continue;
        }
        /* Type declaration? */
        int type_keyword = -1;
        RhJavaSymbolKind type_kind = RH_JAVA_KIND_CLASS;
        if (tok_is(cleaned, tl, i, "class")) {
            type_keyword = i;
            type_kind = RH_JAVA_KIND_CLASS;
        } else if (tok_is(cleaned, tl, i, "interface")) {
            type_keyword = i;
            type_kind = RH_JAVA_KIND_INTERFACE;
        } else if (tok_is(cleaned, tl, i, "enum")) {
            type_keyword = i;
            type_kind = RH_JAVA_KIND_ENUM;
        } else if (tok_is(cleaned, tl, i, "record") &&
                   i + 1 < scope_end && tl->items[i + 1].kind == TOK_IDENT &&
                   (i + 2 >= scope_end || tok_is(cleaned, tl, i + 2, "(") ||
                    tok_is(cleaned, tl, i + 2, "<") ||
                    tok_is(cleaned, tl, i + 2, "{"))) {
            type_keyword = i;
            type_kind = RH_JAVA_KIND_RECORD;
        }
        if (type_keyword >= 0 && type_body) {
            int name_idx = type_keyword + 1;
            if (name_idx < scope_end && tl->items[name_idx].kind == TOK_IDENT) {
                int j = name_idx + 1;
                while (j < scope_end && !tok_is(cleaned, tl, j, "{") &&
                       !tok_is(cleaned, tl, j, ";")) {
                    j++;
                }
                if (j < scope_end && tok_is(cleaned, tl, j, "{") &&
                    tl->match[j] > j && tl->match[j] < scope_end) {
                    char *name = tok_str(cleaned, tl, name_idx);
                    add_symbol(out, text, cleaned, tl, stmt_start, tl->match[j],
                               name, container, type_kind, depth);
                    parse_scope(text, cleaned, tl, j + 1, tl->match[j], name,
                                depth + 1, TRUE, out);
                    g_free(name);
                    i = tl->match[j] + 1;
                    stmt_start = i;
                    continue;
                }
            }
        }
        /* Method / constructor / annotation invocation with parens. */
        if (type_body && tok_is(cleaned, tl, i, "(")) {
            int prev = i - 1;
            if (prev >= stmt_start && tl->items[prev].kind == TOK_IDENT &&
                !is_control_keyword(cleaned, tl, prev) &&
                !(prev > stmt_start && tok_is(cleaned, tl, prev - 1, "@")) &&
                tl->match[i] > i && tl->match[i] < scope_end) {
                /* Ensure a return type or constructor name exists before. */
                gboolean has_prefix = FALSE;
                for (int k = stmt_start; k < prev; k++) {
                    if (tl->items[k].kind == TOK_IDENT) {
                        has_prefix = TRUE;
                        break;
                    }
                }
                if (has_prefix) {
                    int close = tl->match[i];
                    int j = close + 1;
                    while (j < scope_end && !tok_is(cleaned, tl, j, "{") &&
                           !tok_is(cleaned, tl, j, ";")) {
                        j++;
                    }
                    if (j < scope_end && tok_is(cleaned, tl, j, "{") &&
                        tl->match[j] > j && tl->match[j] < scope_end) {
                        char *name = tok_str(cleaned, tl, prev);
                        gboolean ctor = container != NULL &&
                                        g_strcmp0(name, container) == 0;
                        add_symbol(out, text, cleaned, tl, stmt_start,
                                   tl->match[j], name, container,
                                   ctor ? RH_JAVA_KIND_CONSTRUCTOR
                                        : RH_JAVA_KIND_METHOD,
                                   depth);
                        g_free(name);
                        i = tl->match[j] + 1;
                        stmt_start = i;
                        continue;
                    }
                    if (j < scope_end && tok_is(cleaned, tl, j, ";")) {
                        char *name = tok_str(cleaned, tl, prev);
                        gboolean ctor = container != NULL &&
                                        g_strcmp0(name, container) == 0;
                        add_symbol(out, text, cleaned, tl, stmt_start, j, name,
                                   container,
                                   ctor ? RH_JAVA_KIND_CONSTRUCTOR
                                        : RH_JAVA_KIND_METHOD,
                                   depth);
                        g_free(name);
                        i = j + 1;
                        stmt_start = i;
                        continue;
                    }
                }
            }
        }
        if (!type_body && tok_is(cleaned, tl, i, "(")) {
            /* Inside package/import? no; only called with type bodies. */
        }
        i++;
    }
}

void rh_java_symbol_free(gpointer data) {
    RhJavaSymbol *sym = data;
    if (sym == NULL) {
        return;
    }
    g_free(sym->name);
    g_free(sym->container);
    g_free(sym->detail);
    g_free(sym);
}

void rh_java_outline_free(GPtrArray *symbols) {
    if (symbols != NULL) {
        g_ptr_array_unref(symbols);
    }
}

static gint compare_symbols(gconstpointer a, gconstpointer b) {
    const RhJavaSymbol *sa = *(const RhJavaSymbol *const *)a;
    const RhJavaSymbol *sb = *(const RhJavaSymbol *const *)b;
    if (sa->start_char != sb->start_char) {
        return sa->start_char - sb->start_char;
    }
    if (sa->depth != sb->depth) {
        return sa->depth - sb->depth;
    }
    return sa->end_char - sb->end_char;
}

GPtrArray *rh_java_outline(const char *text) {
    GPtrArray *out = g_ptr_array_new_with_free_func(rh_java_symbol_free);
    if (text == NULL || text[0] == '\0') {
        return out;
    }
    char *cleaned = strip_java_noise(text);
    TokList *tl = tokenize(cleaned);
    if (tl->len > 0) {
        parse_scope(text, cleaned, tl, 0, tl->len, "", 0, TRUE, out);
    }
    g_ptr_array_sort(out, compare_symbols);
    g_free(cleaned);
    tokens_free(tl);
    return out;
}

char *rh_java_enclosing_path(const char *text, int cursor_char) {
    GPtrArray *symbols = rh_java_outline(text);
    GString *path = g_string_new(NULL);
    for (guint i = 0; i < symbols->len; i++) {
        RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
        if (sym->kind == RH_JAVA_KIND_FIELD ||
            sym->kind == RH_JAVA_KIND_PACKAGE) {
            continue;
        }
        if (cursor_char < sym->start_char || cursor_char > sym->end_char) {
            continue;
        }
        /* Only include the innermost chain: types and one method. */
        if (path->len > 0) {
            g_string_append(path, " › ");
        }
        g_string_append(path, sym->name);
    }
    if (path->len == 0 && symbols->len > 0) {
        RhJavaSymbol *first = NULL;
        for (guint i = 0; i < symbols->len; i++) {
            RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
            if (sym->kind != RH_JAVA_KIND_FIELD &&
                (first == NULL || sym->depth < first->depth)) {
                first = sym;
            }
        }
        if (first != NULL) {
            g_string_append(path, first->name);
        }
    }
    g_ptr_array_unref(symbols);
    return g_string_free(path, FALSE);
}

char *rh_java_package_name(const char *text) {
    if (text == NULL) {
        return g_strdup("");
    }
    char *cleaned = strip_java_noise(text);
    TokList *tl = tokenize(cleaned);
    GString *pkg = g_string_new(NULL);
    for (int i = 0; i < tl->len; i++) {
        if (tok_is(cleaned, tl, i, "package")) {
            for (int j = i + 1; j < tl->len; j++) {
                if (tok_is(cleaned, tl, j, ";")) {
                    break;
                }
                if (tl->items[j].kind == TOK_IDENT ||
                    tok_is(cleaned, tl, j, ".")) {
                    char *part = tok_str(cleaned, tl, j);
                    g_string_append(pkg, part);
                    g_free(part);
                }
            }
            break;
        }
        if (tok_is(cleaned, tl, i, "{") || tok_is(cleaned, tl, i, "class") ||
            tok_is(cleaned, tl, i, "interface") ||
            tok_is(cleaned, tl, i, "enum")) {
            break;
        }
    }
    g_free(cleaned);
    tokens_free(tl);
    return g_string_free(pkg, FALSE);
}

char *rh_java_find_main_class(const char *text) {
    if (text == NULL) {
        return NULL;
    }
    char *cleaned = strip_java_noise(text);
    GRegex *re = g_regex_new(
        "\\bstatic\\s+void\\s+main\\s*\\(\\s*(?:final\\s+)?String\\s*(?:\\[\\s*\\]|\\.\\.\\.)",
        0, 0, NULL);
    GMatchInfo *mi = NULL;
    gboolean found = g_regex_match(re, cleaned, 0, &mi);
    int match_byte = -1;
    if (found) {
        int start = 0;
        int end = 0;
        g_match_info_fetch_pos(mi, 0, &start, &end);
        match_byte = start;
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    char *result = NULL;
    if (match_byte >= 0) {
        int match_char = byte_to_char_offset(text, match_byte);
        GPtrArray *symbols = rh_java_outline(text);
        RhJavaSymbol *owner = NULL;
        for (guint i = 0; i < symbols->len; i++) {
            RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
            if (sym->kind != RH_JAVA_KIND_CLASS &&
                sym->kind != RH_JAVA_KIND_ENUM &&
                sym->kind != RH_JAVA_KIND_RECORD) {
                continue;
            }
            if (match_char >= sym->start_char && match_char <= sym->end_char) {
                if (owner == NULL || sym->end_char - sym->start_char <
                                     owner->end_char - owner->start_char) {
                    owner = sym;
                }
            }
        }
        if (owner != NULL) {
            char *pkg = rh_java_package_name(text);
            if (pkg[0] != '\0') {
                result = g_strdup_printf("%s.%s", pkg, owner->name);
            } else {
                result = g_strdup(owner->name);
            }
            g_free(pkg);
        }
        rh_java_outline_free(symbols);
    }
    g_free(cleaned);
    return result;
}

char *rh_java_test_method_at(const char *text, const char *class_name,
                             int cursor_char) {
    if (text == NULL) {
        return NULL;
    }
    GPtrArray *tests = rh_java_find_tests(text, class_name);
    if (tests == NULL || tests->len == 0) {
        if (tests != NULL) {
            rh_java_tests_free(tests);
        }
        return NULL;
    }
    int total = (int)g_utf8_strlen(text, -1);
    if (cursor_char < 0) {
        cursor_char = 0;
    }
    if (cursor_char > total) {
        cursor_char = total;
    }
    const char *cursor_ptr = g_utf8_offset_to_pointer(text, cursor_char);
    int cursor_byte = (int)(cursor_ptr - text);
    int cursor_line = line_for_byte(text, cursor_byte);
    GPtrArray *symbols = rh_java_outline(text);
    RhJavaSymbol *method = NULL;
    for (guint i = 0; symbols != NULL && i < symbols->len; i++) {
        RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
        if (sym->kind != RH_JAVA_KIND_METHOD &&
            sym->kind != RH_JAVA_KIND_CONSTRUCTOR) {
            continue;
        }
        if (cursor_char < sym->start_char || cursor_char > sym->end_char) {
            continue;
        }
        if (method == NULL ||
            (sym->end_char - sym->start_char) <
                (method->end_char - method->start_char)) {
            method = sym;
        }
    }
    char *result = NULL;
    for (guint i = 0; i < tests->len; i++) {
        RhJavaTest *t = g_ptr_array_index(tests, i);
        gboolean match = FALSE;
        if (method != NULL && g_strcmp0(method->name, t->method_name) == 0) {
            match = TRUE;
        } else if (t->line == cursor_line) {
            match = TRUE;
        }
        if (match) {
            result = g_strdup(t->method_name);
            break;
        }
    }
    if (symbols != NULL) {
        rh_java_outline_free(symbols);
    }
    rh_java_tests_free(tests);
    return result;
}

void rh_java_test_free(gpointer data) {
    RhJavaTest *t = data;
    if (t == NULL) {
        return;
    }
    g_free(t->class_name);
    g_free(t->method_name);
    g_free(t->framework);
    g_free(t);
}

void rh_java_tests_free(GPtrArray *tests) {
    if (tests != NULL) {
        g_ptr_array_unref(tests);
    }
}

static gboolean annotation_is_test(const char *name, gboolean has_jupiter,
                                   const char **framework) {
    if (name == NULL) {
        return FALSE;
    }
    const char *dot = strrchr(name, '.');
    const char *simple = dot != NULL ? dot + 1 : name;
    if (g_strcmp0(simple, "Test") == 0) {
        if (g_str_has_prefix(name, "org.junit.jupiter") || has_jupiter) {
            *framework = "junit5";
        } else {
            *framework = "junit4";
        }
        return TRUE;
    }
    if (g_strcmp0(simple, "ParameterizedTest") == 0 ||
        g_strcmp0(simple, "RepeatedTest") == 0 ||
        g_strcmp0(simple, "TestFactory") == 0 ||
        g_strcmp0(simple, "TestTemplate") == 0) {
        *framework = "junit5";
        return TRUE;
    }
    if (g_strcmp0(simple, "org.junit.jupiter.api.Test") == 0) {
        *framework = "junit5";
        return TRUE;
    }
    return FALSE;
}

GPtrArray *rh_java_find_tests(const char *text, const char *class_name) {
    GPtrArray *out = g_ptr_array_new_with_free_func(rh_java_test_free);
    if (text == NULL) {
        return out;
    }
    char *cleaned = strip_java_noise(text);
    TokList *tl = tokenize(cleaned);
    gboolean junit3 = strstr(cleaned, "extends") != NULL &&
                      strstr(cleaned, "TestCase") != NULL;
    gboolean has_jupiter = strstr(cleaned, "org.junit.jupiter") != NULL;
    const char *pending_framework = NULL;
    for (int i = 0; i < tl->len; i++) {
        if (tok_is(cleaned, tl, i, "@") && i + 1 < tl->len &&
            tl->items[i + 1].kind == TOK_IDENT) {
            int j = i + 1;
            GString *name = g_string_new(NULL);
            char *first_part = tok_str(cleaned, tl, j);
            g_string_append(name, first_part);
            g_free(first_part);
            j++;
            while (j < tl->len && tok_is(cleaned, tl, j, ".") &&
                   j + 1 < tl->len && tl->items[j + 1].kind == TOK_IDENT) {
                char *part = tok_str(cleaned, tl, j + 1);
                g_string_append_c(name, '.');
                g_string_append(name, part);
                g_free(part);
                j += 2;
            }
            const char *framework = NULL;
            if (annotation_is_test(name->str, has_jupiter, &framework)) {
                pending_framework = framework;
            }
            g_string_free(name, TRUE);
            /* Skip annotation arguments. */
            if (j < tl->len && tok_is(cleaned, tl, j, "(") &&
                tl->match[j] > j) {
                i = tl->match[j];
            }
            continue;
        }
        if (pending_framework != NULL && tl->items[i].kind == TOK_IDENT &&
            i + 1 < tl->len && tok_is(cleaned, tl, i + 1, "(") &&
            tl->match[i + 1] > i + 1 && !is_control_keyword(cleaned, tl, i)) {
            /* Next token after the method's closing ')' should be '{'. */
            int close = tl->match[i + 1];
            int k = close + 1;
            while (k < tl->len && !tok_is(cleaned, tl, k, "{") &&
                   !tok_is(cleaned, tl, k, ";")) {
                k++;
            }
            if (k < tl->len && tok_is(cleaned, tl, k, "{")) {
                RhJavaTest *t = g_new0(RhJavaTest, 1);
                t->class_name = g_strdup(class_name != NULL ? class_name : "");
                t->method_name = tok_str(cleaned, tl, i);
                t->framework = g_strdup(pending_framework);
                t->line = line_for_byte(text, tl->items[i].start);
                g_ptr_array_add(out, t);
                pending_framework = NULL;
                if (tl->match[k] > k) {
                    i = tl->match[k];
                }
                continue;
            }
        }
    }
    if (junit3) {
        GPtrArray *symbols = rh_java_outline(text);
        for (guint i = 0; i < symbols->len; i++) {
            RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
            if (sym->kind != RH_JAVA_KIND_METHOD ||
                !g_str_has_prefix(sym->name, "test")) {
                continue;
            }
            gboolean dup = FALSE;
            for (guint k = 0; k < out->len; k++) {
                RhJavaTest *existing = g_ptr_array_index(out, k);
                if (g_strcmp0(existing->method_name, sym->name) == 0) {
                    dup = TRUE;
                    break;
                }
            }
            if (dup) {
                continue;
            }
            RhJavaTest *t = g_new0(RhJavaTest, 1);
            t->class_name = g_strdup(class_name != NULL ? class_name : "");
            t->method_name = g_strdup(sym->name);
            t->framework = g_strdup("junit3");
            t->line = sym->line;
            g_ptr_array_add(out, t);
        }
        rh_java_outline_free(symbols);
    }
    g_free(cleaned);
    tokens_free(tl);
    return out;
}

char *rh_java_update_package(const char *text, const char *new_package) {
    const char *src = text != NULL ? text : "";
    const char *pkg = new_package != NULL ? new_package : "";
    gsize len = strlen(src);
    /* Find first `package` statement at top (skipping whitespace/comments). */
    const char *p = src;
    while (*p != '\0') {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (*p != '\0' && *p != '\n') {
                p++;
            }
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            const char *close = strstr(p + 2, "*/");
            p = close != NULL ? close + 2 : src + len;
            continue;
        }
        break;
    }
    const char *pkg_start = NULL;
    const char *pkg_end = NULL;
    if (g_str_has_prefix(p, "package") &&
        (p[7] == ' ' || p[7] == '\t' || p[7] == '\n' || p[7] == '\r')) {
        const char *semi = strchr(p, ';');
        if (semi != NULL) {
            pkg_start = p;
            pkg_end = semi + 1;
            while (*pkg_end == ' ' || *pkg_end == '\t') {
                pkg_end++;
            }
            if (*pkg_end == '\r') {
                pkg_end++;
            }
            if (*pkg_end == '\n') {
                pkg_end++;
            }
        }
    }
    GString *out = g_string_new(NULL);
    if (pkg_start != NULL) {
        g_string_append_len(out, src, (gssize)(pkg_start - src));
        g_string_append_len(out, pkg_end, (gssize)((src + len) - pkg_end));
    } else {
        g_string_append_len(out, src, (gssize)len);
    }
    if (pkg[0] == '\0') {
        /* Remove a leading blank line left by the deleted package statement. */
        while (out->len > 0 && out->str[0] == '\n') {
            g_string_erase(out, 0, 1);
        }
        return g_string_free(out, FALSE);
    }
    GString *result = g_string_new(NULL);
    g_string_append_printf(result, "package %s;\n", pkg);
    if (out->len > 0 && out->str[0] != '\n') {
        g_string_append_c(result, '\n');
    }
    g_string_append(result, out->str);
    g_string_free(out, TRUE);
    return g_string_free(result, FALSE);
}

char *rh_java_package_for_path(const char *source_root, const char *path) {
    if (source_root == NULL || path == NULL || source_root[0] == '\0' ||
        path[0] == '\0') {
        return g_strdup("");
    }
    char *root = g_canonicalize_filename(source_root, NULL);
    char *full = g_canonicalize_filename(path, NULL);
    char *dir = g_path_get_dirname(full);
    GString *pkg = g_string_new(NULL);
    size_t root_len = strlen(root);
    gboolean ok = FALSE;
    if (g_strcmp0(dir, root) == 0) {
        ok = TRUE;
    } else if (strncmp(dir, root, root_len) == 0 && dir[root_len] == '/') {
        const char *rel = dir + root_len + 1;
        char **parts = g_strsplit(rel, "/", -1);
        for (guint i = 0; parts[i] != NULL; i++) {
            if (parts[i][0] == '\0' ||
                !g_regex_match_simple("^[A-Za-z_$][A-Za-z0-9_$]*$", parts[i],
                                      0, 0)) {
                ok = FALSE;
                g_strfreev(parts);
                parts = NULL;
                break;
            }
            if (pkg->len > 0) {
                g_string_append_c(pkg, '.');
            }
            g_string_append(pkg, parts[i]);
            ok = TRUE;
        }
        if (parts != NULL) {
            g_strfreev(parts);
        }
    }
    g_free(root);
    g_free(full);
    g_free(dir);
    if (!ok) {
        g_string_free(pkg, TRUE);
        return g_strdup("");
    }
    return g_string_free(pkg, FALSE);
}

void rh_symbol_query_parse(const char *raw, char **out_kind, char **out_text) {
    const char *text = raw != NULL ? raw : "";
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    const char *colon = strchr(text, ':');
    char *kind = NULL;
    if (colon != NULL && colon > text && colon - text <= 16) {
        char *prefix = g_ascii_strdown(text, (gssize)(colon - text));
        static const char *const kinds[] = {
            "type", "class", "interface", "enum", "record", "annotation",
            "method", "field", "package", "all",
        };
        for (gsize i = 0; i < G_N_ELEMENTS(kinds); i++) {
            if (g_strcmp0(prefix, kinds[i]) == 0) {
                kind = g_ascii_strdown(text, (gssize)(colon - text));
                text = colon + 1;
                break;
            }
        }
        g_free(prefix);
    }
    if (kind != NULL) {
        while (*text == ' ' || *text == '\t') {
            text++;
        }
    }
    if (g_strcmp0(kind, "all") == 0) {
        g_clear_pointer(&kind, g_free);
    }
    if (out_kind != NULL) {
        *out_kind = kind;
    } else {
        g_free(kind);
    }
    if (out_text != NULL) {
        char *trimmed = g_strstrip(g_strdup(text));
        *out_text = trimmed;
    }
}

gboolean rh_symbol_kind_matches(int lsp_kind, const char *kind_filter) {
    if (kind_filter == NULL || kind_filter[0] == '\0') {
        return TRUE;
    }
    if (g_ascii_strcasecmp(kind_filter, "type") == 0) {
        return lsp_kind == 5 || lsp_kind == 10 || lsp_kind == 11 ||
               lsp_kind == 23 || lsp_kind == 26;
    }
    if (g_ascii_strcasecmp(kind_filter, "class") == 0) {
        return lsp_kind == 5;
    }
    if (g_ascii_strcasecmp(kind_filter, "interface") == 0) {
        return lsp_kind == 11;
    }
    if (g_ascii_strcasecmp(kind_filter, "enum") == 0) {
        return lsp_kind == 10;
    }
    if (g_ascii_strcasecmp(kind_filter, "record") == 0) {
        return lsp_kind == 23;
    }
    if (g_ascii_strcasecmp(kind_filter, "annotation") == 0) {
        return lsp_kind == 26;
    }
    if (g_ascii_strcasecmp(kind_filter, "method") == 0) {
        return lsp_kind == 6 || lsp_kind == 9 || lsp_kind == 12;
    }
    if (g_ascii_strcasecmp(kind_filter, "field") == 0) {
        return lsp_kind == 7 || lsp_kind == 8 || lsp_kind == 13 ||
               lsp_kind == 14 || lsp_kind == 22;
    }
    if (g_ascii_strcasecmp(kind_filter, "package") == 0) {
        return lsp_kind == 2 || lsp_kind == 3 || lsp_kind == 4;
    }
    return TRUE;
}


/* ---- local variable / field suggestions ----------------------------- */

void rh_java_variable_free(gpointer data) {
    RhJavaVariable *var = data;
    if (var == NULL) {
        return;
    }
    g_free(var->name);
    g_free(var->type);
    g_free(var);
}

void rh_java_variables_free(GPtrArray *vars) {
    if (vars != NULL) {
        g_ptr_array_unref(vars);
    }
}

static gboolean java_reserved_word(const char *word) {
    static const char *const words[] = {
        "abstract", "assert", "boolean", "break", "byte", "case", "catch",
        "char", "class", "const", "continue", "default", "do", "double",
        "else", "enum", "extends", "final", "finally", "float", "for",
        "goto", "if", "implements", "import", "instanceof", "int",
        "interface", "long", "native", "new", "package", "private",
        "protected", "public", "return", "short", "static", "strictfp",
        "super", "switch", "synchronized", "this", "throw", "throws",
        "transient", "try", "void", "volatile", "while", "true", "false",
        "null", "record", "sealed", "permits", "yield",
    };
    for (gsize i = 0; i < G_N_ELEMENTS(words); i++) {
        if (g_strcmp0(word, words[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean java_modifier_word(const char *word) {
    static const char *const words[] = {
        "public", "protected", "private", "static", "final", "transient",
        "volatile", "abstract", "default", "sealed", "synchronized",
        "native", "strictfp",
    };
    for (gsize i = 0; i < G_N_ELEMENTS(words); i++) {
        if (g_strcmp0(word, words[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean java_primitive_word(const char *word) {
    static const char *const words[] = {
        "boolean", "byte", "char", "short", "int", "long", "float", "double",
    };
    for (gsize i = 0; i < G_N_ELEMENTS(words); i++) {
        if (g_strcmp0(word, words[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean tok_is_word_ident(const char *cleaned, const TokList *tl,
                                  int idx) {
    if (idx < 0 || idx >= tl->len || tl->items[idx].kind != TOK_IDENT) {
        return FALSE;
    }
    unsigned char c = (unsigned char)cleaned[tl->items[idx].start];
    return !g_ascii_isdigit(c);
}

static char *join_type_tokens(const char *cleaned, const TokList *tl,
                              int a, int b) {
    GString *out = g_string_new(NULL);
    for (int i = a; i < b && i < tl->len; i++) {
        if (i < 0) {
            continue;
        }
        char *part = tok_str(cleaned, tl, i);
        if (out->len > 0 && part[0] != '\0') {
            char last = out->str[out->len - 1];
            gboolean no_space = part[0] == '.' || part[0] == ',' ||
                                part[0] == '>' || part[0] == ']' ||
                                part[0] == '[' || part[0] == ')' ||
                                part[0] == '?' || part[0] == '&';
            if (last == '.' || last == '<' || last == '[' || last == '(' ||
                last == '@' || last == '?' || last == '&') {
                no_space = TRUE;
            }
            if (part[0] == '<' || part[0] == '>') {
                no_space = TRUE;
            }
            if (!no_space) {
                g_string_append_c(out, ' ');
            }
        }
        g_string_append(out, part);
        g_free(part);
        if (tok_is(cleaned, tl, i, ",")) {
            g_string_append_c(out, ' ');
        }
    }
    return g_string_free(out, FALSE);
}

/* Skip annotations/modifiers starting at @p within [@p, @end). */
static int skip_annotations_modifiers(const char *cleaned, const TokList *tl,
                                      int p, int end) {
    while (p < end) {
        if (tok_is(cleaned, tl, p, "@")) {
            p++;
            if (p < end && tok_is_word_ident(cleaned, tl, p)) {
                p++;
                while (p + 1 < end && tok_is(cleaned, tl, p, ".") &&
                       tok_is_word_ident(cleaned, tl, p + 1)) {
                    p += 2;
                }
                if (p < end && tok_is(cleaned, tl, p, "(") &&
                    tl->match[p] > p) {
                    p = tl->match[p] + 1;
                }
            }
            continue;
        }
        if (tok_is_word_ident(cleaned, tl, p)) {
            char *w = tok_str(cleaned, tl, p);
            gboolean mod = java_modifier_word(w);
            g_free(w);
            if (mod) {
                p++;
                continue;
            }
        }
        break;
    }
    return p;
}

static int find_top_level(const char *cleaned, const TokList *tl, int a,
                          int end, const char *needle, gboolean stop_at_assign) {
    int angle = 0;
    int square = 0;
    for (int i = a; i < end; i++) {
        if (tok_is(cleaned, tl, i, "<")) {
            angle++;
        } else if (tok_is(cleaned, tl, i, ">")) {
            if (angle > 0) {
                angle--;
            }
        } else if (tok_is(cleaned, tl, i, "[")) {
            square++;
        } else if (tok_is(cleaned, tl, i, "]")) {
            if (square > 0) {
                square--;
            }
        }
        if (angle != 0 || square != 0) {
            continue;
        }
        if (tok_is(cleaned, tl, i, needle)) {
            return i;
        }
        if (stop_at_assign && tok_is(cleaned, tl, i, "=")) {
            return i;
        }
    }
    return -1;
}

static gboolean variable_name_ok(const char *cleaned, const TokList *tl,
                                 int idx) {
    if (!tok_is_word_ident(cleaned, tl, idx)) {
        return FALSE;
    }
    char *name = tok_str(cleaned, tl, idx);
    gboolean ok = name[0] != '\0' && !java_reserved_word(name) &&
                  !java_modifier_word(name);
    if (ok && g_strcmp0(name, "var") != 0) {
        /* identifiers starting with digit were already rejected */
    }
    g_free(name);
    return ok;
}

static gboolean name_present(GPtrArray *out, const char *name) {
    for (guint i = 0; out != NULL && i < out->len; i++) {
        RhJavaVariable *var = g_ptr_array_index(out, i);
        if (g_strcmp0(var->name, name) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

typedef struct {
    RhJavaVariable *var;
    int depth;
} ScopedVar;

/* scoped is a GArray of ScopedVar. */
static gboolean scoped_has_name(GArray *scoped, const char *name) {
    for (guint i = 0; scoped != NULL && i < scoped->len; i++) {
        ScopedVar *sv = &g_array_index(scoped, ScopedVar, i);
        if (g_strcmp0(sv->var->name, name) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static void scoped_remove_from(GArray *scoped, int depth) {
    for (guint i = scoped->len; i > 0; i--) {
        ScopedVar *sv = &g_array_index(scoped, ScopedVar, i - 1);
        if (sv->depth >= depth) {
            rh_java_variable_free(sv->var);
            g_array_remove_index(scoped, i - 1);
        }
    }
}

static void append_variable(GPtrArray *out, const char *name,
                            const char *type, RhJavaVarKind kind,
                            int line) {
    RhJavaVariable *var = g_new0(RhJavaVariable, 1);
    var->name = g_strdup(name);
    var->type = g_strdup(type != NULL ? type : "");
    var->kind = kind;
    var->line = line;
    g_ptr_array_add(out, var);
}

/* Parse one declaration part [a,@b) (no top-level commas) and append the
 * variable. @inherited_type is used for subsequent comma-separated names.
 * *out_type is set to the parsed type for reuse by later parts. */
static void parse_decl_part(const char *cleaned, const TokList *tl, int a,
                            int b, RhJavaVarKind kind, int line_hint,
                            const char *inherited_type, char **out_type,
                            GPtrArray *out) {
    if (out_type != NULL) {
        *out_type = NULL;
    }
    if (a < 0 || b <= a) {
        return;
    }
    int p = skip_annotations_modifiers(cleaned, tl, a, b);
    if (p >= b) {
        return;
    }
    int assign = find_top_level(cleaned, tl, p, b, "=", FALSE);
    int decl_end = assign >= 0 ? assign : b;
    /* Trim trailing array brackets and find the declared name. */
    int name_idx = decl_end - 1;
    while (name_idx >= p && tok_is(cleaned, tl, name_idx, "]")) {
        int open = tl->match[name_idx];
        if (open < p) {
            return;
        }
        name_idx = open - 1;
    }
    if (name_idx < p || !variable_name_ok(cleaned, tl, name_idx)) {
        return;
    }
    /* Reject method calls / casts before the name. */
    for (int i = p; i < name_idx; i++) {
        if (tok_is(cleaned, tl, i, "(") || tok_is(cleaned, tl, i, ")") ||
            tok_is(cleaned, tl, i, "+") || tok_is(cleaned, tl, i, "-") ||
            tok_is(cleaned, tl, i, "*") || tok_is(cleaned, tl, i, "/") ||
            tok_is(cleaned, tl, i, "%") || tok_is(cleaned, tl, i, "!") ||
            tok_is(cleaned, tl, i, "~")) {
            return;
        }
        if (tok_is_word_ident(cleaned, tl, i)) {
            char *w = tok_str(cleaned, tl, i);
            gboolean bad = java_reserved_word(w) && !java_primitive_word(w) &&
                           g_strcmp0(w, "var") != 0;
            g_free(w);
            if (bad && i == p) {
                return;
            }
        }
    }
    /* Word boundary sanity: predecessor is not member access. */
    if (name_idx > p && (tok_is(cleaned, tl, name_idx - 1, ".") ||
                         tok_is(cleaned, tl, name_idx - 1, "::"))) {
        return;
    }
    char *name = tok_str(cleaned, tl, name_idx);
    char *type = NULL;
    if (p == name_idx) {
        if (inherited_type == NULL || inherited_type[0] == '\0') {
            g_free(name);
            return;
        }
        type = g_strdup(inherited_type);
    } else {
        if (!tok_is_word_ident(cleaned, tl, p)) {
            g_free(name);
            return;
        }
        char *first = tok_str(cleaned, tl, p);
        gboolean first_ok = tok_is_word_ident(cleaned, tl, p) &&
            (!java_reserved_word(first) || java_primitive_word(first) ||
             g_strcmp0(first, "var") == 0);
        g_free(first);
        if (!first_ok) {
            g_free(name);
            return;
        }
        type = join_type_tokens(cleaned, tl, p, name_idx);
        if (type[0] == '\0') {
            g_free(type);
            g_free(name);
            return;
        }
    }
    int line = line_hint > 0 ? line_hint : tl->items[name_idx].line;
    if (!name_present(out, name)) {
        append_variable(out, name, type, kind, line);
    }
    if (out_type != NULL) {
        *out_type = g_strdup(type);
    }
    g_free(type);
    g_free(name);
}

static void move_vars_to_scoped(GPtrArray *tmp, GArray *scoped, int depth,
                                GPtrArray *out) {
    for (guint v = 0; v < tmp->len; v++) {
        RhJavaVariable *var = g_ptr_array_index(tmp, v);
        if (scoped_has_name(scoped, var->name) ||
            name_present(out, var->name)) {
            continue;
        }
        RhJavaVariable *copy = g_new0(RhJavaVariable, 1);
        copy->name = g_strdup(var->name);
        copy->type = g_strdup(var->type);
        copy->kind = var->kind;
        copy->line = var->line;
        ScopedVar sv = {.var = copy, .depth = depth};
        g_array_append_val(scoped, sv);
    }
    g_ptr_array_unref(tmp);
}

/* Parse comma-separated declarations in token range [a,@b). */
static void parse_decl_list(const char *cleaned, const TokList *tl, int a,
                            int b, RhJavaVarKind kind, int line_hint,
                            GPtrArray *out) {
    if (a >= b) {
        return;
    }
    int angle = 0;
    int square = 0;
    int start = a;
    char *inherited_type = NULL;
    for (int i = a; i <= b; i++) {
        gboolean at_end = i == b;
        gboolean split = FALSE;
        if (!at_end) {
            if (tok_is(cleaned, tl, i, "<")) {
                angle++;
            } else if (tok_is(cleaned, tl, i, ">")) {
                if (angle > 0) {
                    angle--;
                }
            } else if (tok_is(cleaned, tl, i, "[")) {
                square++;
            } else if (tok_is(cleaned, tl, i, "]")) {
                if (square > 0) {
                    square--;
                }
            }
            if (angle == 0 && square == 0 &&
                tok_is(cleaned, tl, i, ",")) {
                split = TRUE;
            }
        }
        if (at_end || split) {
            char *part_type = NULL;
            parse_decl_part(cleaned, tl, start, i, kind, line_hint,
                            inherited_type, &part_type, out);
            if (part_type != NULL) {
                g_clear_pointer(&inherited_type, g_free);
                inherited_type = g_strdup(part_type);
                g_free(part_type);
            }
            start = i + 1;
        }
    }
    g_free(inherited_type);
}

static int find_token_at_or_after_byte(const TokList *tl, int byte_off,
                                       int from) {
    for (int i = from; i < tl->len; i++) {
        if (tl->items[i].start >= byte_off) {
            return i;
        }
    }
    return tl->len;
}

GPtrArray *rh_java_variables(const char *text, int cursor_char) {
    GPtrArray *out = g_ptr_array_new_with_free_func(rh_java_variable_free);
    if (text == NULL || text[0] == '\0') {
        return out;
    }
    int total_chars = (int)g_utf8_strlen(text, -1);
    if (cursor_char < 0) {
        cursor_char = 0;
    }
    if (cursor_char > total_chars) {
        cursor_char = total_chars;
    }
    const char *cursor_ptr = g_utf8_offset_to_pointer(text, cursor_char);
    int cursor_byte = (int)(cursor_ptr - text);

    GPtrArray *symbols = rh_java_outline(text);
    char *cleaned = strip_java_noise(text);
    TokList *tl = tokenize(cleaned);
    GArray *local_vars = g_array_new(FALSE, FALSE, sizeof(ScopedVar));

    /* Innermost method/constructor containing the cursor. */
    RhJavaSymbol *method = NULL;
    for (guint i = 0; i < symbols->len; i++) {
        RhJavaSymbol *sym = g_ptr_array_index(symbols, i);
        if (sym->kind != RH_JAVA_KIND_METHOD &&
            sym->kind != RH_JAVA_KIND_CONSTRUCTOR) {
            continue;
        }
        if (cursor_char < sym->start_char || cursor_char > sym->end_char) {
            continue;
        }
        if (method == NULL ||
            (sym->end_char - sym->start_char) <
                (method->end_char - method->start_char)) {
            method = sym;
        }
    }
    if (method != NULL) {
        int sym_start_byte = (int)(g_utf8_offset_to_pointer(
            text, method->start_char) - text);
        int sym_end_byte = (int)(g_utf8_offset_to_pointer(
            text, method->end_char) - text);
        int open = -1;
        for (int i = 0; i < tl->len; i++) {
            if (tl->items[i].start < sym_start_byte) {
                continue;
            }
            if (tl->items[i].start >= sym_end_byte) {
                break;
            }
            if (tok_is(cleaned, tl, i, method->name) &&
                i + 1 < tl->len && tok_is(cleaned, tl, i + 1, "(")) {
                open = i + 1;
                break;
            }
        }
        if (open > 0 && tl->match[open] > open) {
            int close = tl->match[open];
            parse_decl_list(cleaned, tl, open + 1, close,
                            RH_JAVA_VAR_PARAMETER, 0, out);
            int body = -1;
            for (int i = close + 1; i < tl->len &&
                 tl->items[i].start < sym_end_byte; i++) {
                if (tok_is(cleaned, tl, i, "{") && tl->match[i] > i) {
                    body = i;
                    break;
                }
            }
            if (body > 0) {
                int body_close = tl->match[body];
                int depth = 1;
                int stmt_start = body + 1;
                for (int k = body + 1; k < body_close; k++) {
                    if (tl->items[k].start >= cursor_byte) {
                        break;
                    }
                    if ((tok_is(cleaned, tl, k, "for") ||
                         tok_is(cleaned, tl, k, "catch") ||
                         tok_is(cleaned, tl, k, "try")) &&
                        k + 1 < tl->len &&
                        tok_is(cleaned, tl, k + 1, "(") &&
                        tl->match[k + 1] > k + 1) {
                        int hopen = k + 1;
                        int hclose = tl->match[hopen];
                        if (tok_is(cleaned, tl, k, "for")) {
                            int colon = -1;
                            int angle = 0;
                            int nested = 0;
                            for (int j = hopen + 1; j < hclose; j++) {
                                if (tok_is(cleaned, tl, j, "<")) {
                                    angle++;
                                } else if (tok_is(cleaned, tl, j, ">")) {
                                    if (angle > 0) {
                                        angle--;
                                    }
                                } else if (tok_is(cleaned, tl, j, "(") ||
                                           tok_is(cleaned, tl, j, "[")) {
                                    nested++;
                                } else if (tok_is(cleaned, tl, j, ")") ||
                                           tok_is(cleaned, tl, j, "]")) {
                                    if (nested > 0) {
                                        nested--;
                                    }
                                }
                                if (angle == 0 && nested == 0 &&
                                    tok_is(cleaned, tl, j, ":")) {
                                    colon = j;
                                    break;
                                }
                            }
                            if (colon > 0) {
                                GPtrArray *tmp = g_ptr_array_new_with_free_func(
                                    rh_java_variable_free);
                                parse_decl_list(cleaned, tl, hopen + 1, colon,
                                                RH_JAVA_VAR_LOCAL, 0, tmp);
                                move_vars_to_scoped(tmp, local_vars,
                                                    depth + 1, out);
                            } else {
                                int semi = -1;
                                for (int j = hopen + 1; j < hclose; j++) {
                                    if (tok_is(cleaned, tl, j, ";")) {
                                        semi = j;
                                        break;
                                    }
                                }
                                int end = semi > 0 ? semi : hclose;
                                GPtrArray *tmp = g_ptr_array_new_with_free_func(
                                    rh_java_variable_free);
                                parse_decl_list(cleaned, tl, hopen + 1, end,
                                                RH_JAVA_VAR_LOCAL, 0, tmp);
                                move_vars_to_scoped(tmp, local_vars,
                                                    depth + 1, out);
                            }
                        } else if (tok_is(cleaned, tl, k, "catch")) {
                            GPtrArray *tmp = g_ptr_array_new_with_free_func(
                                rh_java_variable_free);
                            parse_decl_list(cleaned, tl, hopen + 1, hclose,
                                            RH_JAVA_VAR_PARAMETER, 0, tmp);
                            move_vars_to_scoped(tmp, local_vars, depth + 1,
                                                out);
                        } else {
                            /* try-with-resources: semicolon separated */
                            int start = hopen + 1;
                            for (int j = hopen + 1; j <= hclose; j++) {
                                if (j == hclose || tok_is(cleaned, tl, j, ";")) {
                                    GPtrArray *tmp = g_ptr_array_new_with_free_func(
                                        rh_java_variable_free);
                                    parse_decl_list(cleaned, tl, start, j,
                                                    RH_JAVA_VAR_LOCAL, 0,
                                                    tmp);
                                    move_vars_to_scoped(tmp, local_vars,
                                                        depth + 1, out);
                                    start = j + 1;
                                }
                            }
                        }
                        k = hclose;
                        stmt_start = k + 1;
                        continue;
                    }
                    if (tok_is(cleaned, tl, k, "{")) {
                        depth++;
                        stmt_start = k + 1;
                        continue;
                    }
                    if (tok_is(cleaned, tl, k, "}")) {
                        scoped_remove_from(local_vars, depth);
                        if (depth > 1) {
                            depth--;
                        }
                        stmt_start = k + 1;
                        continue;
                    }
                    if (tok_is(cleaned, tl, k, ";")) {
                        GPtrArray *tmp = g_ptr_array_new_with_free_func(
                            rh_java_variable_free);
                        parse_decl_list(cleaned, tl, stmt_start, k,
                                        RH_JAVA_VAR_LOCAL, 0, tmp);
                        for (guint v = 0; v < tmp->len; v++) {
                            RhJavaVariable *var = g_ptr_array_index(tmp, v);
                            if (scoped_has_name(local_vars, var->name) ||
                                name_present(out, var->name)) {
                                continue;
                            }
                            ScopedVar sv = {
                                .var = g_memdup2(var, sizeof(*var)),
                                .depth = depth,
                            };
                            sv.var->name = g_strdup(var->name);
                            sv.var->type = g_strdup(var->type);
                            g_array_append_val(local_vars, sv);
                        }
                        g_ptr_array_unref(tmp);
                        stmt_start = k + 1;
                        continue;
                    }
                }
                for (guint v = 0; v < local_vars->len; v++) {
                    ScopedVar *sv = &g_array_index(local_vars, ScopedVar, v);
                    if (!name_present(out, sv->var->name)) {
                        append_variable(out, sv->var->name, sv->var->type,
                                        sv->var->kind, sv->var->line);
                    }
                }
            }
        }
    }
    for (guint v = 0; v < local_vars->len; v++) {
        ScopedVar *sv = &g_array_index(local_vars, ScopedVar, v);
        rh_java_variable_free(sv->var);
    }
    g_array_free(local_vars, TRUE);

    /* Fields of types whose scope encloses the cursor. A field belongs to
     * the smallest type symbol that contains its declaration, so nested or
     * sibling types never leak fields into each other. */
    for (guint f = 0; f < symbols->len; f++) {
        RhJavaSymbol *field = g_ptr_array_index(symbols, f);
        if (field->kind != RH_JAVA_KIND_FIELD ||
            name_present(out, field->name)) {
            continue;
        }
        RhJavaSymbol *owner = NULL;
        for (guint t = 0; t < symbols->len; t++) {
            RhJavaSymbol *type = g_ptr_array_index(symbols, t);
            if (type->kind != RH_JAVA_KIND_CLASS &&
                type->kind != RH_JAVA_KIND_INTERFACE &&
                type->kind != RH_JAVA_KIND_ENUM &&
                type->kind != RH_JAVA_KIND_RECORD &&
                type->kind != RH_JAVA_KIND_ANNOTATION) {
                continue;
            }
            if (field->start_char < type->start_char ||
                field->start_char > type->end_char) {
                continue;
            }
            if (owner == NULL ||
                (type->end_char - type->start_char) <
                    (owner->end_char - owner->start_char)) {
                owner = type;
            }
        }
        if (owner == NULL || cursor_char < owner->start_char ||
            cursor_char > owner->end_char) {
            continue;
        }
        int byte_start = (int)(g_utf8_offset_to_pointer(
            text, field->start_char) - text);
        int tok = find_token_at_or_after_byte(tl, byte_start, 0);
        int semi = -1;
        for (int j = tok; j < tl->len; j++) {
            if (tok_is(cleaned, tl, j, ";")) {
                semi = j;
                break;
            }
            if (tl->items[j].start > byte_start + 2000) {
                break;
            }
        }
        if (semi > tok) {
            parse_decl_list(cleaned, tl, tok, semi, RH_JAVA_VAR_FIELD,
                            field->line, out);
        }
    }

    g_free(cleaned);
    tokens_free(tl);
    rh_java_outline_free(symbols);
    return out;
}
