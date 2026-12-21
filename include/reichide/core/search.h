/*
 * reichide/core/search.h — text pattern matching and workspace search/replace.
 *
 * Responsibility: pure, UI-independent search primitives shared by the editor
 * find/replace module and project-wide search. Two layers:
 *   - RhTextPattern: compiled literal/regex pattern over an in-memory UTF-8
 *     text (byte offsets in, byte offsets out). Literal patterns escape regex
 *     metacharacters; literal replacements are inserted verbatim while regex
 *     replacements expand $1/backreferences.
 *   - rh_search_run()/rh_search_replace(): walk a workspace using the same
 *     hidden/ignored-directory rules as the explorer (symlinks are never
 *     followed), scan non-binary files up to a size cap, and produce matches
 *     or atomically rewrite files. Replace skips files that are binary/too
 *     large/unreadable; write failures abort with an error.
 *
 * Ownership: RhTextPattern/RhSearchResult are opaque and freed with their
 * matching free functions. RhSearchMatch pointers returned by
 * rh_search_result_get() are borrowed until the result is freed. Queries,
 * option strings and replacement text are borrowed for the call only.
 * Thread-safety: distinct objects are independent and can be used from a
 * worker thread; a given RhTextPattern is not mutated by the query helpers
 * but callers must not use one object from multiple threads concurrently.
 */
#ifndef REICHIDE_CORE_SEARCH_H
#define REICHIDE_CORE_SEARCH_H

#include <glib.h>

typedef struct _RhTextPattern RhTextPattern;

/* ---- in-memory pattern matching -------------------------------------- */

/* Compile @query. If @regex is FALSE every character is literal; otherwise
 * @query is a GLib/GRegex regular expression (multiline enabled). Matching is
 * case-insensitive unless @case_sensitive is TRUE. Returns NULL and sets
 * @error for empty queries or invalid regex syntax. */
RhTextPattern *rh_text_pattern_new(const char *query, gboolean regex,
                                   gboolean case_sensitive, GError **error);
/* Like rh_text_pattern_new(), with an optional whole-word constraint: matches
 * must not be immediately preceded or followed by a word character. */
RhTextPattern *rh_text_pattern_new_ex(const char *query, gboolean regex,
                                      gboolean case_sensitive,
                                      gboolean whole_word, GError **error);
void rh_text_pattern_free(RhTextPattern *self);

/* Find the first non-empty match whose byte start is >= @from. Returns TRUE
 * and stores byte offsets when found. Empty regex matches are ignored. */
gboolean rh_text_pattern_next(RhTextPattern *self, const char *text, gsize len,
                              gsize from, gsize *match_start,
                              gsize *match_end);

/* Find the last non-empty match whose byte start is strictly < @before.
 * Passing a value greater than @len returns the final match. */
gboolean rh_text_pattern_prev(RhTextPattern *self, const char *text, gsize len,
                              gsize before, gsize *match_start,
                              gsize *match_end);

/* Count non-empty matches, stopping once @limit matches are found. @limit 0
 * means no limit. */
guint rh_text_pattern_count(RhTextPattern *self, const char *text, gsize len,
                            guint limit);

/* Replace every non-empty match in @text and return a newly allocated string
 * (also when there are zero matches). *@out_count receives the number of
 * replacements. On error returns NULL and sets @error. */
char *rh_text_pattern_replace_all(RhTextPattern *self, const char *text,
                                  gsize len, const char *replacement,
                                  guint *out_count, GError **error);

/* ---- workspace search ------------------------------------------------ */

typedef struct {
    const char *query;        /* required, non-empty */
    gboolean regex;           /* treat query as regex */
    gboolean case_sensitive;
    gboolean include_hidden;  /* include dot-files (ignored dirs stay hidden) */
    guint max_results;        /* 0 = 2000 */
    gsize max_file_size;      /* 0 = 2 MiB; larger files are skipped */
    const char *file_patterns;/* optional comma-separated globs (*.java,*.md) */
    gboolean include_archives;/* also scan text entries in workspace .jar/.zip */
    gboolean whole_word;      /* match whole words only */
} RhSearchOptions;

RhSearchOptions rh_search_options_default(void);

typedef struct {
    char *path;     /* canonical absolute path (owned by result) */
    char *entry;    /* archive entry name for .jar/.zip matches, else NULL */
    int line;       /* 1-based (line within entry for archives) */
    int column;     /* 1-based Unicode codepoint column */
    char *preview;  /* UTF-8 line preview without line terminator */
} RhSearchMatch;

typedef struct _RhSearchResult RhSearchResult;

/* Scan @root. Missing/invalid root or invalid pattern returns NULL and sets
 * @error; per-file read errors are skipped. */
RhSearchResult *rh_search_run(const char *root,
                              const RhSearchOptions *options, GError **error);
void rh_search_result_free(RhSearchResult *self);
guint rh_search_result_length(const RhSearchResult *self);
const RhSearchMatch *rh_search_result_get(const RhSearchResult *self,
                                          guint index);
guint rh_search_result_files_scanned(const RhSearchResult *self);
guint rh_search_result_files_matched(const RhSearchResult *self);
gboolean rh_search_result_truncated(const RhSearchResult *self);

typedef struct {
    guint files_changed;
    guint replacements;
    GPtrArray *changed_paths; /* char* absolute paths; may be NULL */
} RhReplaceStats;

/* Replace all matches in workspace files atomically. @out_stats may be NULL.
 * Caller must call rh_replace_stats_clear() even when the function fails. */
gboolean rh_search_replace(const char *root, const RhSearchOptions *options,
                           const char *replacement, RhReplaceStats *out_stats,
                           GError **error);
void rh_replace_stats_clear(RhReplaceStats *stats);

#endif /* REICHIDE_CORE_SEARCH_H */
