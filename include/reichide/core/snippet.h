/*
 * reichide/core/snippet.h — LSP snippet expansion and Java parameter defaults.
 *
 * Responsibility: expand the small LSP snippet grammar returned by jdtls
 * (`println(${1:x});`, `max(${1:a}, ${2:b})`, `$0`, choices, escapes) into
 * plain text plus a selection/caret range, and derive smart default Java
 * argument literals from completion-label parameter types. Pure string logic
 * with no GTK dependency so it is unit-tested directly.
 *
 * Ownership: rh_snippet_expand fills @out (caller frees out->text with
 * rh_snippet_result_clear). rh_snippet_java_default returns a newly allocated
 * literal. rh_snippet_param_types_from_label returns a GPtrArray of newly
 * allocated strings.
 */
#ifndef REICHIDE_CORE_SNIPPET_H
#define REICHIDE_CORE_SNIPPET_H

#include <glib.h>

typedef struct {
    int start;       /* character offset in expanded text */
    int end;
} RhSnippetStop;

typedef struct {
    char *text;      /* expanded plain text (newly allocated) */
    int sel_start;   /* initial placeholder selection start (Unicode chars) */
    int sel_end;     /* initial placeholder selection end (Unicode chars) */
    GArray *stops;   /* RhSnippetStop for each unique positive tabstop, by index */
    int exit_pos;    /* $0 position or end of expanded text (final Tab stop) */
} RhSnippetResult;

void rh_snippet_result_clear(RhSnippetResult *result);

/* Expand @snippet. Optional @placeholder_defaults (length @n_placeholders,
 * indexed by tabstop-1; NULL entry means keep embedded default) override
 * placeholder text; optional @omit_placeholder marks placeholders to drop
 * (used for trailing varargs). If no placeholder remains, an empty `()`
 * pair gets the caret placed between the parentheses. */
gboolean rh_snippet_expand(const char *snippet,
                           const char *const *placeholder_defaults,
                           const gboolean *omit_placeholder,
                           guint n_placeholders,
                           RhSnippetResult *out);

/* Template variables available to snippet expansion. All fields are borrowed
 * strings (nullable); date is YYYY-MM-DD, time is HH:MM:SS, filename_base is
 * the filename without its last extension. */
typedef struct {
    const char *user;
    const char *date;
    const char *time;
    const char *filename;
    const char *filename_base;
    const char *directory;
    const char *filepath;
    const char *workspace;
    const char *enclosing_type;
} RhSnippetContext;

/* Like rh_snippet_expand(), resolving `${name}` template variables from
 * @context (Eclipse aliases date/user/enclosing_type plus TM_FILENAME,
 * CURRENT_YEAR, etc.). Unknown variables and a NULL context keep the literal
 * `${name}` unchanged. */
gboolean rh_snippet_expand_ex(const char *snippet,
                              const char *const *placeholder_defaults,
                              const gboolean *omit_placeholder,
                              guint n_placeholders,
                              const RhSnippetContext *context,
                              RhSnippetResult *out);

/* Smart Java literal for a completion-label parameter type:
 * String/CharSequence -> "", char -> '', boolean -> false, integers -> 0,
 * float/double -> 0.0f/0.0, arrays -> new T[0], other references -> null.
 * If @cursor_inside_quotes is non-NULL it is set TRUE for "" and ''. */
char *rh_snippet_java_default(const char *type,
                              gboolean *cursor_inside_quotes);

/* Parse parameter types from a completion label such as
 * "println(String x) : void" or "ArrayList(int initialCapacity)".
 * Splits top-level commas (generic-aware) and strips parameter names. */
GPtrArray *rh_snippet_param_types_from_label(const char *label);

#endif /* REICHIDE_CORE_SNIPPET_H */
