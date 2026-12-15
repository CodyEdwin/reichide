/*
 * reichide/core/syntax.c — Java lexical scanner.
 *
 * Design notes:
 *  - Single pass, no allocations per token; the only allocation is the output
 *    GArray.
 *  - Strings/comments that are not terminated end at EOF (resilient while the
 *    user is still typing) and never loop past @len.
 *  - Identifiers accept non-ASCII bytes so UTF-8 Java identifiers are scanned
 *    as one token instead of being split into punctuation bytes.
 */
#include "reichide/core/syntax.h"

#include <string.h>

static const char *const keywords[] = {
    "abstract", "assert", "boolean", "break", "byte", "case", "catch",
    "char", "class", "const", "continue", "default", "do", "double",
    "else", "enum", "extends", "false", "final", "finally", "float",
    "for", "goto", "if", "implements", "import", "instanceof", "int",
    "interface", "long", "native", "new", "null", "package", "permits",
    "private", "protected", "public", "record", "return", "sealed",
    "short", "static", "strictfp", "super", "switch", "synchronized",
    "this", "throw", "throws", "transient", "true", "try", "var", "void",
    "volatile", "while", "yield",
};

/* Binary search in the sorted keyword table (case-sensitive). */
static gboolean is_keyword(const char *start, gsize len) {
    size_t lo = 0;
    size_t hi = G_N_ELEMENTS(keywords);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char *kw = keywords[mid];
        size_t kwlen = strlen(kw);
        int cmp = strncmp(start, kw, MIN(len, kwlen));
        if (cmp == 0 && len != kwlen) {
            cmp = len < kwlen ? -1 : 1;
        }
        if (cmp == 0) {
            return TRUE;
        }
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return FALSE;
}

static gboolean is_ident_start(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           c == '$' || c >= 0x80;
}

static gboolean is_ident_continue(unsigned char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static gsize skip_line_comment(const char *text, gsize i, gsize len) {
    i += 2;
    while (i < len && text[i] != '\n') {
        i++;
    }
    return i;
}

static gsize skip_block_comment(const char *text, gsize i, gsize len) {
    i += 2;
    while (i + 1 < len) {
        if (text[i] == '*' && text[i + 1] == '/') {
            return i + 2;
        }
        i++;
    }
    return len;
}

/* Scan a quoted literal; @quote is '"' or '\''. Backslash escapes consume
 * the following byte. Newlines end ordinary literals (avoid swallowing the
 * rest of the file while an unterminated literal is being typed). */
static gsize scan_quoted(const char *text, gsize i, gsize len, char quote) {
    i++; /* opening quote */
    while (i < len) {
        char c = text[i];
        if (c == '\\') {
            i += 2;
            if (i > len) {
                return len;
            }
            continue;
        }
        if (c == quote) {
            return i + 1;
        }
        if (c == '\n') {
            return i;
        }
        i++;
    }
    return len;
}

/* Java text block: opening triple quote, optional whitespace + newline, then
 * content until an unescaped triple quote. */
static gsize scan_text_block(const char *text, gsize i, gsize len) {
    i += 3;
    while (i < len) {
        if (text[i] == '\\') {
            i += 2;
            continue;
        }
        if (i + 2 < len && text[i] == '"' && text[i + 1] == '"' &&
            text[i + 2] == '"') {
            return i + 3;
        }
        i++;
    }
    return len;
}

/* Consume a numeric literal. This is intentionally permissive: letters are
 * consumed so hex (0xFF), binary (0b1010), suffixes (L/f/d), underscores and
 * exponents (1e-9) stay one token. */
static gsize scan_number(const char *text, gsize i, gsize len) {
    while (i < len) {
        unsigned char c = (unsigned char)text[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') || c == '_' || c == '.') {
            i++;
            continue;
        }
        if ((c == '+' || c == '-') && i > 0 &&
            (text[i - 1] == 'e' || text[i - 1] == 'E' ||
             text[i - 1] == 'p' || text[i - 1] == 'P')) {
            i++;
            continue;
        }
        break;
    }
    return i;
}

static void push_token(GArray *out, RhTokenKind kind, gsize start, gsize end) {
    RhToken token = {.kind = kind, .start = start, .end = end};
    g_array_append_val(out, token);
}

GArray *rh_syntax_java_scan(const char *text, gsize len) {
    GArray *out = g_array_new(FALSE, FALSE, sizeof(RhToken));
    if (text == NULL || len == 0) {
        return out;
    }
    gsize i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)text[i];
        if (g_ascii_isspace((char)c)) {
            i++;
            continue;
        }
        if (c == '/' && i + 1 < len && text[i + 1] == '/') {
            gsize end = skip_line_comment(text, i, len);
            push_token(out, RH_TOKEN_COMMENT, i, end);
            i = end;
            continue;
        }
        if (c == '/' && i + 1 < len && text[i + 1] == '*') {
            gsize end = skip_block_comment(text, i, len);
            push_token(out, RH_TOKEN_COMMENT, i, end);
            i = end;
            continue;
        }
        if (c == '"') {
            if (i + 2 < len && text[i + 1] == '"' && text[i + 2] == '"') {
                gsize end = scan_text_block(text, i, len);
                push_token(out, RH_TOKEN_STRING, i, end);
                i = end;
            } else {
                gsize end = scan_quoted(text, i, len, '"');
                push_token(out, RH_TOKEN_STRING, i, end);
                i = end;
            }
            continue;
        }
        if (c == '\'') {
            gsize end = scan_quoted(text, i, len, '\'');
            push_token(out, RH_TOKEN_CHAR, i, end);
            i = end;
            continue;
        }
        if (c >= '0' && c <= '9') {
            gsize end = scan_number(text, i, len);
            push_token(out, RH_TOKEN_NUMBER, i, end);
            i = end;
            continue;
        }
        if (c == '.' && i + 1 < len && text[i + 1] >= '0' &&
            text[i + 1] <= '9') {
            gsize end = scan_number(text, i, len);
            push_token(out, RH_TOKEN_NUMBER, i, end);
            i = end;
            continue;
        }
        if (c == '@' && i + 1 < len &&
            is_ident_start((unsigned char)text[i + 1])) {
            gsize end = i + 2;
            while (end < len &&
                   is_ident_continue((unsigned char)text[end])) {
                end++;
            }
            push_token(out, RH_TOKEN_ANNOTATION, i, end);
            i = end;
            continue;
        }
        if (is_ident_start(c)) {
            gsize end = i + 1;
            while (end < len &&
                   is_ident_continue((unsigned char)text[end])) {
                end++;
            }
            RhTokenKind kind = is_keyword(text + i, end - i)
                                   ? RH_TOKEN_KEYWORD
                                   : RH_TOKEN_IDENTIFIER;
            push_token(out, kind, i, end);
            i = end;
            continue;
        }
        i++; /* punctuation / unknown byte */
    }
    return out;
}

const char *rh_syntax_token_kind_name(RhTokenKind kind) {
    switch (kind) {
    case RH_TOKEN_KEYWORD:
        return "keyword";
    case RH_TOKEN_STRING:
        return "string";
    case RH_TOKEN_CHAR:
        return "char";
    case RH_TOKEN_COMMENT:
        return "comment";
    case RH_TOKEN_NUMBER:
        return "number";
    case RH_TOKEN_ANNOTATION:
        return "annotation";
    case RH_TOKEN_IDENTIFIER:
        return "identifier";
    }
    return "unknown";
}
