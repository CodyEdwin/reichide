/*
 * reichide/core/javasource.h — lightweight Java source analysis.
 *
 * Responsibility: fast, dependency-free structural analysis of Java source
 * for UI features that must work even while jdtls is starting: outline and
 * breadcrumb trees, enclosing-scope lookup, main-class detection, JUnit test
 * discovery, and package declaration rewriting when files move.
 *
 * This is intentionally a heuristic scanner (comments and literals stripped,
 * brace matching and token lookahead), not a full parser; jdtls remains the
 * authoritative semantic model. All returned text/arrays are newly allocated.
 */
#ifndef REICHIDE_CORE_JAVASOURCE_H
#define REICHIDE_CORE_JAVASOURCE_H

#include <glib.h>

typedef enum {
    RH_JAVA_KIND_PACKAGE = 0,
    RH_JAVA_KIND_CLASS,
    RH_JAVA_KIND_INTERFACE,
    RH_JAVA_KIND_ENUM,
    RH_JAVA_KIND_RECORD,
    RH_JAVA_KIND_ANNOTATION,
    RH_JAVA_KIND_METHOD,
    RH_JAVA_KIND_CONSTRUCTOR,
    RH_JAVA_KIND_FIELD,
} RhJavaSymbolKind;

typedef struct {
    char *name;
    char *container;   /* enclosing type or empty */
    char *detail;      /* signature/detail or empty */
    RhJavaSymbolKind kind;
    int line;          /* 1-based */
    int start_char;    /* 0-based codepoint offset of declaration */
    int end_char;      /* exclusive codepoint offset of declaration body */
    int depth;
} RhJavaSymbol;

/* Free one symbol (used as GPtrArray free func); rh_java_outline_free frees
 * the whole array. */
void rh_java_symbol_free(gpointer data);
void rh_java_outline_free(GPtrArray *symbols);

/* Parse @text into RhJavaSymbol* (ordered by start offset). */
GPtrArray *rh_java_outline(const char *text);

/* "Type › method" path of the declarations enclosing @cursor_char (codepoint
 * offset), or an empty string when none. Caller frees. */
char *rh_java_enclosing_path(const char *text, int cursor_char);

/* Package statement of @text ("" when absent/default). Caller frees. */
char *rh_java_package_name(const char *text);

/* Find a class carrying `public static void main(String[] ...)`; returns the
 * fully-qualified class name or NULL when absent. Caller frees. */
char *rh_java_find_main_class(const char *text);

typedef struct {
    char *class_name;  /* simple or fully-qualified name supplied by caller */
    char *method_name;
    char *framework;   /* "junit4", "junit5", or "junit3" */
    int line;          /* 1-based line of the method declaration */
} RhJavaTest;

void rh_java_test_free(gpointer data);
void rh_java_tests_free(GPtrArray *tests);

/* Discover JUnit 4/5 annotated test methods and JUnit 3 TestCase methods.
 * @class_name is recorded on each test (pass NULL to omit). */
GPtrArray *rh_java_find_tests(const char *text, const char *class_name);

/* If @cursor_char (codepoint offset) is inside a JUnit test method in @text,
 * return that test method's name. Caller frees; NULL when not in a test. */
char *rh_java_test_method_at(const char *text, const char *class_name,
                             int cursor_char);

/* Rewrite/insert/remove the package declaration for a moved file. Returns a
 * newly allocated text; @new_package may be NULL/empty to remove it. */
char *rh_java_update_package(const char *text, const char *new_package);

/* Guess the package for a file at @path given @source_root (the directory
 * containing the package hierarchy). Returns "" when not under source_root. */
char *rh_java_package_for_path(const char *source_root, const char *path);

/* ---- local variable / field suggestions ----------------------------- */

typedef enum {
    RH_JAVA_VAR_FIELD = 0,
    RH_JAVA_VAR_LOCAL,
    RH_JAVA_VAR_PARAMETER,
} RhJavaVarKind;

typedef struct {
    char *name;   /* declared identifier */
    char *type;   /* declared type text (best-effort, may be "") */
    RhJavaVarKind kind;
    int line;     /* 1-based declaration line */
} RhJavaVariable;

void rh_java_variable_free(gpointer data);
void rh_java_variables_free(GPtrArray *vars);

/* Collect fields of enclosing types plus parameters and local variables in
 * scope at @cursor_char (codepoint offset) in @text. Used by completion
 * fallback to suggest local/field names; deterministic declaration order
 * (parameters, locals, then fields), deduplicated by name. Caller frees with
 * rh_java_variables_free(). */
GPtrArray *rh_java_variables(const char *text, int cursor_char);

/* ---- symbol query filters ------------------------------------------- */

/* Parse a symbol search query with optional kind filter prefixes:
 * `type:`, `class:`, `interface:`, `enum:`, `record:`, `method:`,
 * `field:`, `package:` (case-insensitive). If no prefix is present @out_kind
 * is NULL and @out_text is the trimmed query. Caller frees both outputs. */
void rh_symbol_query_parse(const char *raw, char **out_kind, char **out_text);

/* TRUE when an LSP SymbolKind integer matches @kind_filter or when
 * @kind_filter is NULL/empty. */
gboolean rh_symbol_kind_matches(int lsp_kind, const char *kind_filter);

#endif /* REICHIDE_CORE_JAVASOURCE_H */
