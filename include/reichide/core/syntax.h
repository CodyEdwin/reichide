/*
 * reichide/core/syntax.h — dependency-free Java lexer for syntax highlighting.
 *
 * Responsibility: turn UTF-8 Java source into a flat array of classified
 * byte-range tokens. It is deliberately not a parser: no AST, no semantic
 * analysis (that is jdtls' job). The editor maps token kinds to GtkTextTags
 * and the tests verify exact offsets for tricky lexical cases.
 *
 * Offsets are byte offsets into the input buffer, sorted and non-overlapping;
 * token end is exclusive. Whitespace and plain punctuation are not emitted.
 */
#ifndef REICHIDE_CORE_SYNTAX_H
#define REICHIDE_CORE_SYNTAX_H

#include <glib.h>

typedef enum {
    RH_TOKEN_KEYWORD = 0, /* Java keyword or true/false/null */
    RH_TOKEN_STRING,      /* "..." or """text block""" */
    RH_TOKEN_CHAR,        /* '...' */
    RH_TOKEN_COMMENT,     /* // ... or / * ... * / */
    RH_TOKEN_NUMBER,      /* integer, hex, binary, float, exponent */
    RH_TOKEN_ANNOTATION,  /* @Override, @SuppressWarnings */
    RH_TOKEN_IDENTIFIER   /* other identifiers (for future semantic tags) */
} RhTokenKind;

typedef struct {
    RhTokenKind kind;
    gsize start; /* inclusive byte offset */
    gsize end;   /* exclusive byte offset */
} RhToken;

/* Lex @text (length @len bytes; may contain NUL? input is NUL-terminated but
 * @len is authoritative). Returns a new GArray of RhToken; free with
 * g_array_unref(). Never returns NULL. */
GArray *rh_syntax_java_scan(const char *text, gsize len);

/* Human-readable kind name for tests/debugging. */
const char *rh_syntax_token_kind_name(RhTokenKind kind);

#endif /* REICHIDE_CORE_SYNTAX_H */
