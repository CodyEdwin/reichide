/*
 * reichide/core/search.c — text pattern matching and workspace search.
 *
 * Implementation notes:
 *  - GRegex matches are always enumerated from offset 0 with
 *    g_match_info_next(); this avoids start-offset anchor semantics for `^`
 *    and gives consistent forward, backward, count and replace results.
 *  - Empty regex matches are ignored everywhere so next/prev loops always
 *    advance and Replace All never inserts text between every byte.
 *  - Workspace traversal reuses rh_workspace_scan(), so hidden/ignored
 *    directories and symlink handling match the explorer exactly.
 *  - Column numbers count Unicode codepoints from the physical line start and
 *    tolerate invalid UTF-8 bytes (each invalid byte counts as one column).
 *    Previews are sanitised with g_utf8_make_valid() for GTK labels.
 */
#include "reichide/core/search.h"

#include <gio/gio.h>
#include <string.h>

#include "reichide/core/util.h"
#include "reichide/core/workspace.h"
#include "reichide/core/zip.h"

#define DEFAULT_MAX_RESULTS 2000u
#define DEFAULT_MAX_FILE_SIZE (2u * 1024u * 1024u)
#define PREVIEW_MAX_CHARS 200

struct _RhTextPattern {
    GRegex *regex;
    gboolean is_regex;
};

struct _RhSearchResult {
    GPtrArray *matches; /* RhSearchMatch* */
    guint files_scanned;
    guint files_matched;
    gboolean truncated;
};

static void search_match_free(gpointer data) {
    RhSearchMatch *match = data;
    if (match == NULL) {
        return;
    }
    g_free(match->path);
    g_free(match->entry);
    g_free(match->preview);
    g_free(match);
}

RhSearchOptions rh_search_options_default(void) {
    RhSearchOptions opts = {0};
    opts.regex = FALSE;
    opts.case_sensitive = FALSE;
    opts.include_hidden = FALSE;
    opts.max_results = 0; /* effective default applied by callers */
    opts.max_file_size = 0;
    opts.file_patterns = NULL;
    opts.include_archives = FALSE;
    opts.whole_word = FALSE;
    return opts;
}

/* ---- RhTextPattern --------------------------------------------------- */

RhTextPattern *rh_text_pattern_new_ex(const char *query, gboolean regex,
                                      gboolean case_sensitive,
                                      gboolean whole_word, GError **error) {
    if (query == NULL || query[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Search query is empty");
        return NULL;
    }
    char *escaped = NULL;
    const char *pattern = query;
    if (!regex) {
        escaped = g_regex_escape_string(query, -1);
        pattern = escaped;
    }
    char *wrapped = NULL;
    if (whole_word) {
        wrapped = g_strdup_printf("(?<!\\w)(?:%s)(?!\\w)", pattern);
        pattern = wrapped;
    }
    GRegexCompileFlags flags = G_REGEX_MULTILINE;
    if (!case_sensitive) {
        flags |= G_REGEX_CASELESS;
    }
    GError *compile_error = NULL;
    GRegex *compiled = g_regex_new(pattern, flags, 0, &compile_error);
    g_free(wrapped);
    g_free(escaped);
    if (compiled == NULL) {
        if (error != NULL) {
            g_propagate_error(error, compile_error);
        } else {
            g_clear_error(&compile_error);
        }
        return NULL;
    }
    RhTextPattern *self = g_new0(RhTextPattern, 1);
    self->regex = compiled;
    self->is_regex = regex;
    return self;
}

RhTextPattern *rh_text_pattern_new(const char *query, gboolean regex,
                                   gboolean case_sensitive, GError **error) {
    return rh_text_pattern_new_ex(query, regex, case_sensitive, FALSE, error);
}

void rh_text_pattern_free(RhTextPattern *self) {
    if (self == NULL) {
        return;
    }
    if (self->regex != NULL) {
        g_regex_unref(self->regex);
    }
    g_free(self);
}

/* Start an iterator over @text from the beginning. Returns NULL when there
 * is no match; errors during a non-full match are suppressed. */
static GMatchInfo *pattern_iter_start(RhTextPattern *self, const char *text,
                                      gsize len) {
    if (self == NULL || self->regex == NULL || text == NULL) {
        return NULL;
    }
    GMatchInfo *match = NULL;
    if (!g_regex_match_full(self->regex, text, (gssize)len, 0, 0, &match,
                            NULL)) {
        if (match != NULL) {
            g_match_info_free(match);
        }
        return NULL;
    }
    return match;
}

gboolean rh_text_pattern_next(RhTextPattern *self, const char *text, gsize len,
                              gsize from, gsize *match_start,
                              gsize *match_end) {
    GMatchInfo *match = pattern_iter_start(self, text, len);
    if (match == NULL) {
        return FALSE;
    }
    gboolean found = FALSE;
    while (g_match_info_matches(match)) {
        int start = 0;
        int end = 0;
        g_match_info_fetch_pos(match, 0, &start, &end);
        if (end > start && (gsize)start >= from) {
            if (match_start != NULL) {
                *match_start = (gsize)start;
            }
            if (match_end != NULL) {
                *match_end = (gsize)end;
            }
            found = TRUE;
            break;
        }
        if (!g_match_info_next(match, NULL)) {
            break;
        }
    }
    g_match_info_free(match);
    return found;
}

gboolean rh_text_pattern_prev(RhTextPattern *self, const char *text, gsize len,
                              gsize before, gsize *match_start,
                              gsize *match_end) {
    GMatchInfo *match = pattern_iter_start(self, text, len);
    if (match == NULL) {
        return FALSE;
    }
    gboolean found = FALSE;
    gsize best_start = 0;
    gsize best_end = 0;
    while (g_match_info_matches(match)) {
        int start = 0;
        int end = 0;
        g_match_info_fetch_pos(match, 0, &start, &end);
        if (end > start) {
            if ((gsize)start >= before) {
                break;
            }
            best_start = (gsize)start;
            best_end = (gsize)end;
            found = TRUE;
        }
        if (!g_match_info_next(match, NULL)) {
            break;
        }
    }
    g_match_info_free(match);
    if (found) {
        if (match_start != NULL) {
            *match_start = best_start;
        }
        if (match_end != NULL) {
            *match_end = best_end;
        }
    }
    return found;
}

guint rh_text_pattern_count(RhTextPattern *self, const char *text, gsize len,
                            guint limit) {
    GMatchInfo *match = pattern_iter_start(self, text, len);
    if (match == NULL) {
        return 0;
    }
    guint count = 0;
    while (g_match_info_matches(match)) {
        int start = 0;
        int end = 0;
        g_match_info_fetch_pos(match, 0, &start, &end);
        if (end > start) {
            count++;
            if (limit > 0 && count >= limit) {
                break;
            }
        }
        if (!g_match_info_next(match, NULL)) {
            break;
        }
    }
    g_match_info_free(match);
    return count;
}

/* Translate user-friendly $1 / ${1} / $$ replacement references to GLib's
 * backslash syntax (\1). Explicit backslash references pass through as-is. */
static char *translate_replacement(const char *replacement) {
    GString *out = g_string_new(NULL);
    for (const char *p = replacement; *p != '\0'; p++) {
        if (*p == '$' && p[1] == '$') {
            g_string_append_c(out, '$');
            p++;
        } else if (*p == '$' && g_ascii_isdigit(p[1])) {
            g_string_append_c(out, '\\');
            g_string_append_c(out, p[1]);
            p++;
        } else if (*p == '$' && p[1] == '{' && g_ascii_isdigit(p[2])) {
            const char *q = p + 2;
            while (g_ascii_isdigit(*q)) {
                q++;
            }
            if (*q == '}') {
                g_string_append_c(out, '\\');
                g_string_append_len(out, p + 2, (gssize)(q - (p + 2)));
                p = q;
            } else {
                g_string_append_c(out, *p);
            }
        } else {
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

char *rh_text_pattern_replace_all(RhTextPattern *self, const char *text,
                                  gsize len, const char *replacement,
                                  guint *out_count, GError **error) {
    if (self == NULL || self->regex == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Pattern is not compiled");
        return NULL;
    }
    const char *repl = replacement != NULL ? replacement : "";
    char *translated = self->is_regex ? translate_replacement(repl) : NULL;
    const char *effective_repl = translated != NULL ? translated : repl;
    GString *out = g_string_sized_new(len + 32);
    guint count = 0;
    gsize last = 0;
    gboolean ok = TRUE;
    GError *local_error = NULL;
    GMatchInfo *match = NULL;
    if (!g_regex_match_full(self->regex, text, (gssize)len, 0, 0, &match,
                            &local_error)) {
        if (local_error != NULL) {
            ok = FALSE;
        }
        if (match != NULL) {
            g_match_info_free(match);
            match = NULL;
        }
    }
    while (ok && match != NULL && g_match_info_matches(match)) {
        int si = 0;
        int ei = 0;
        g_match_info_fetch_pos(match, 0, &si, &ei);
        if (ei > si) {
            gsize start = (gsize)si;
            gsize end = (gsize)ei;
            g_string_append_len(out, text + last, (gssize)(start - last));
            char *piece = NULL;
            if (self->is_regex) {
                piece = g_match_info_expand_references(match, effective_repl,
                                                       &local_error);
                if (piece == NULL) {
                    ok = FALSE;
                    break;
                }
            } else {
                piece = g_strdup(repl);
            }
            g_string_append(out, piece);
            g_free(piece);
            last = end;
            count++;
        }
        if (!g_match_info_next(match, &local_error)) {
            if (local_error != NULL) {
                ok = FALSE;
            }
            break;
        }
    }
    if (match != NULL) {
        g_match_info_free(match);
    }
    g_free(translated);
    if (!ok) {
        if (error != NULL) {
            g_propagate_error(error, local_error);
        } else {
            g_clear_error(&local_error);
        }
        g_string_free(out, TRUE);
        return NULL;
    }
    if (last < len) {
        g_string_append_len(out, text + last, (gssize)(len - last));
    }
    if (out_count != NULL) {
        *out_count = count;
    }
    return g_string_free(out, FALSE);
}

/* ---- workspace search ------------------------------------------------ */

/* Map every byte offset to a 1-based line / codepoint column pair. */
static GArray *build_line_starts(const char *text, gsize len) {
    GArray *starts = g_array_new(FALSE, FALSE, sizeof(gsize));
    gsize first = 0;
    g_array_append_val(starts, first);
    for (gsize i = 0; i < len; i++) {
        if (text[i] == '\n') {
            gsize next = i + 1;
            g_array_append_val(starts, next);
        }
    }
    return starts;
}

static guint line_index_for_offset(GArray *starts, gsize offset) {
    guint lo = 0;
    guint hi = starts->len;
    while (lo + 1 < hi) {
        guint mid = lo + (hi - lo) / 2;
        gsize value = g_array_index(starts, gsize, mid);
        if (value <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static int utf8_columns_between(const char *text, gsize from, gsize to) {
    int columns = 0;
    gsize pos = from;
    while (pos < to) {
        gunichar ch = g_utf8_get_char_validated(text + pos,
                                                (gssize)(to - pos));
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            pos++;
        } else {
            const char *next = g_utf8_next_char(text + pos);
            if (next <= text + pos || (gsize)(next - text) > to) {
                break;
            }
            pos = (gsize)(next - text);
        }
        columns++;
    }
    return columns;
}

static char *make_line_preview(const char *content, gsize line_start,
                               gsize line_end) {
    while (line_end > line_start &&
           (content[line_end - 1] == '\n' || content[line_end - 1] == '\r')) {
        line_end--;
    }
    char *valid = g_utf8_make_valid(content + line_start,
                                    (gssize)(line_end - line_start));
    glong chars = g_utf8_strlen(valid, -1);
    if (chars > PREVIEW_MAX_CHARS) {
        const char *cut = g_utf8_offset_to_pointer(valid, PREVIEW_MAX_CHARS);
        char *shortened = g_strdup_printf("%.*s…", (int)(cut - valid), valid);
        g_free(valid);
        valid = shortened;
    }
    return valid;
}

static gboolean path_matches_file_patterns(const char *path,
                                            const char *patterns) {
    if (patterns == NULL || patterns[0] == '\0') {
        return TRUE;
    }
    if (path == NULL) {
        return FALSE;
    }
    const char *basename = strrchr(path, '/');
    basename = basename != NULL ? basename + 1 : path;
    char **parts = g_strsplit_set(patterns, ",;", -1);
    gboolean matched = FALSE;
    for (guint i = 0; parts[i] != NULL && !matched; i++) {
        char *glob = g_strstrip(parts[i]);
        if (glob[0] == '\0') {
            continue;
        }
        if (strchr(glob, '/') != NULL) {
            GPatternSpec *spec = g_pattern_spec_new(glob);
            if (g_pattern_spec_match_string(spec, path)) {
                matched = TRUE;
            }
            g_pattern_spec_free(spec);
        } else if (g_pattern_match_simple(glob, basename)) {
            matched = TRUE;
        }
    }
    g_strfreev(parts);
    return matched;
}

static gboolean path_is_archive(const char *path) {
    if (path == NULL) {
        return FALSE;
    }
    return g_ascii_strcasecmp(path + MAX(0, (int)strlen(path) - 4), ".jar") == 0 ||
           g_ascii_strcasecmp(path + MAX(0, (int)strlen(path) - 4), ".zip") == 0;
}

static gboolean search_content_into(RhSearchResult *result,
                                    RhTextPattern *pattern, const char *path,
                                    const char *entry, const char *content,
                                    gsize len, guint max_results) {
    if (result->truncated) {
        return FALSE;
    }
    GArray *line_starts = build_line_starts(content, len);
    gboolean matched = FALSE;
    gsize from = 0;
    while (from <= len) {
        gsize start = 0;
        gsize end = 0;
        if (!rh_text_pattern_next(pattern, content, len, from, &start, &end)) {
            break;
        }
        if (result->matches->len >= max_results) {
            result->truncated = TRUE;
            break;
        }
        guint line_index = line_index_for_offset(line_starts, start);
        gsize line_start = g_array_index(line_starts, gsize, line_index);
        gsize line_end = line_start;
        while (line_end < len && content[line_end] != '\n') {
            line_end++;
        }
        RhSearchMatch *match = g_new0(RhSearchMatch, 1);
        match->path = g_strdup(path);
        match->entry = entry != NULL ? g_strdup(entry) : NULL;
        match->line = (int)line_index + 1;
        match->column = utf8_columns_between(content, line_start, start) + 1;
        match->preview = make_line_preview(content, line_start, line_end);
        g_ptr_array_add(result->matches, match);
        matched = TRUE;
        if (end <= from) {
            break; /* defensive: patterns never return zero-length here */
        }
        from = end;
    }
    g_array_free(line_starts, TRUE);
    return matched;
}

static void search_archive_into(RhSearchResult *result, RhTextPattern *pattern,
                                const char *path, guint max_results,
                                gsize max_file_size,
                                const char *file_patterns) {
    if (result->truncated) {
        return;
    }
    GError *error = NULL;
    RhZip *zip = rh_zip_open(path, &error);
    g_clear_error(&error);
    if (zip == NULL) {
        return;
    }
    result->files_scanned++;
    gboolean matched = FALSE;
    guint count = rh_zip_entry_count(zip);
    for (guint i = 0; i < count && !result->truncated; i++) {
        const RhZipEntry *entry = rh_zip_entry_get(zip, i);
        if (entry == NULL || entry->is_dir || entry->name == NULL) {
            continue;
        }
        if (max_file_size > 0 && entry->uncompressed_size > max_file_size) {
            continue;
        }
        if (!path_matches_file_patterns(entry->name, file_patterns)) {
            continue;
        }
        char *data = NULL;
        gsize len = 0;
        if (!rh_zip_read_entry(zip, i, &data, &len, NULL)) {
            continue;
        }
        if ((max_file_size > 0 && len > max_file_size) ||
            (len > 0 && rh_file_looks_binary(data, len))) {
            g_free(data);
            continue;
        }
        if (search_content_into(result, pattern, path, entry->name, data, len,
                                max_results)) {
            matched = TRUE;
        }
        g_free(data);
    }
    if (matched) {
        result->files_matched++;
    }
    rh_zip_free(zip);
}

static void search_file_into(RhSearchResult *result, RhTextPattern *pattern,
                             const RhNode *node, guint max_results,
                             gsize max_file_size, const char *file_patterns) {
    if (result->truncated) {
        return;
    }
    gsize file_size = (gsize)rh_node_size(node);
    if (max_file_size > 0 && file_size > max_file_size) {
        return;
    }
    const char *path = rh_node_path(node);
    char *content = NULL;
    gsize len = 0;
    if (!rh_read_file(path, &content, &len, NULL)) {
        return;
    }
    if (rh_file_looks_binary(content, len)) {
        g_free(content);
        return;
    }
    result->files_scanned++;
    if (search_content_into(result, pattern, path, NULL, content, len,
                            max_results)) {
        result->files_matched++;
    }
    g_free(content);
}

static void search_node(RhSearchResult *result, RhTextPattern *pattern,
                        const RhNode *node, guint max_results,
                        gsize max_file_size, const char *file_patterns,
                        gboolean include_archives) {
    if (node == NULL || result->truncated) {
        return;
    }
    if (rh_node_is_dir(node)) {
        GPtrArray *children = rh_node_children(node);
        if (children == NULL) {
            return;
        }
        for (guint i = 0; i < children->len && !result->truncated; i++) {
            search_node(result, pattern, g_ptr_array_index(children, i),
                        max_results, max_file_size, file_patterns,
                        include_archives);
        }
        return;
    }
    if (rh_node_kind(node) == RH_NODE_FILE) {
        const char *path = rh_node_path(node);
        if (include_archives && path_is_archive(path)) {
            search_archive_into(result, pattern, path, max_results,
                                max_file_size, file_patterns);
            return;
        }
        if (!path_matches_file_patterns(path, file_patterns)) {
            return;
        }
        search_file_into(result, pattern, node, max_results, max_file_size,
                         file_patterns);
    }
}

RhSearchResult *rh_search_run(const char *root,
                              const RhSearchOptions *options, GError **error) {
    if (root == NULL || root[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Search root is empty");
        return NULL;
    }
    RhSearchOptions opts = options != NULL ? *options
                                           : rh_search_options_default();
    RhTextPattern *pattern = rh_text_pattern_new_ex(opts.query, opts.regex,
                                                    opts.case_sensitive,
                                                    opts.whole_word, error);
    if (pattern == NULL) {
        return NULL;
    }
    RhScanOptions scan = rh_scan_options_default();
    scan.show_hidden = opts.include_hidden;
    RhNode *tree = rh_workspace_scan(root, &scan, error);
    if (tree == NULL) {
        rh_text_pattern_free(pattern);
        return NULL;
    }
    RhSearchResult *result = g_new0(RhSearchResult, 1);
    result->matches = g_ptr_array_new_with_free_func(search_match_free);
    guint max_results = opts.max_results > 0 ? opts.max_results
                                             : DEFAULT_MAX_RESULTS;
    gsize max_file_size = opts.max_file_size > 0 ? opts.max_file_size
                                                 : DEFAULT_MAX_FILE_SIZE;
    search_node(result, pattern, tree, max_results, max_file_size,
                opts.file_patterns, opts.include_archives);
    rh_text_pattern_free(pattern);
    rh_workspace_free(tree);
    return result;
}

void rh_search_result_free(RhSearchResult *self) {
    if (self == NULL) {
        return;
    }
    if (self->matches != NULL) {
        g_ptr_array_unref(self->matches);
    }
    g_free(self);
}

guint rh_search_result_length(const RhSearchResult *self) {
    return self != NULL && self->matches != NULL ? self->matches->len : 0;
}

const RhSearchMatch *rh_search_result_get(const RhSearchResult *self,
                                          guint index) {
    if (self == NULL || self->matches == NULL || index >= self->matches->len) {
        return NULL;
    }
    return g_ptr_array_index(self->matches, index);
}

guint rh_search_result_files_scanned(const RhSearchResult *self) {
    return self != NULL ? self->files_scanned : 0;
}

guint rh_search_result_files_matched(const RhSearchResult *self) {
    return self != NULL ? self->files_matched : 0;
}

gboolean rh_search_result_truncated(const RhSearchResult *self) {
    return self != NULL && self->truncated;
}

/* ---- workspace replace ----------------------------------------------- */

static gboolean replace_file(RhNode *node, RhTextPattern *pattern,
                             const char *replacement, guint max_file_size,
                             RhReplaceStats *stats, GError **error) {
    gsize file_size = (gsize)rh_node_size(node);
    if (max_file_size > 0 && file_size > max_file_size) {
        return TRUE;
    }
    const char *path = rh_node_path(node);
    char *content = NULL;
    gsize len = 0;
    if (!rh_read_file(path, &content, &len, NULL)) {
        return TRUE; /* unreadable entries are skipped, like search */
    }
    if (rh_file_looks_binary(content, len)) {
        g_free(content);
        return TRUE;
    }
    guint count = 0;
    GError *replace_error = NULL;
    char *replaced = rh_text_pattern_replace_all(pattern, content, len,
                                                 replacement, &count,
                                                 &replace_error);
    if (replaced == NULL) {
        g_free(content);
        g_propagate_error(error, replace_error);
        return FALSE;
    }
    gboolean changed = count > 0 && strcmp(replaced, content) != 0;
    g_free(content);
    if (changed) {
        GError *write_error = NULL;
        if (!rh_write_file_atomic(path, replaced, strlen(replaced),
                                  &write_error)) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "Cannot write %s: %s", path,
                        write_error != NULL ? write_error->message
                                            : "unknown error");
            g_clear_error(&write_error);
            g_free(replaced);
            return FALSE;
        }
        if (stats->changed_paths == NULL) {
            stats->changed_paths = g_ptr_array_new_with_free_func(g_free);
        }
        g_ptr_array_add(stats->changed_paths, g_strdup(path));
        stats->files_changed++;
    }
    stats->replacements += count;
    g_free(replaced);
    return TRUE;
}

static gboolean replace_node(RhNode *node, RhTextPattern *pattern,
                             const char *replacement, guint max_file_size,
                             RhReplaceStats *stats, const char *file_patterns,
                             GError **error) {
    if (node == NULL) {
        return TRUE;
    }
    if (rh_node_is_dir(node)) {
        GPtrArray *children = rh_node_children(node);
        if (children == NULL) {
            return TRUE;
        }
        for (guint i = 0; i < children->len; i++) {
            if (!replace_node(g_ptr_array_index(children, i), pattern,
                              replacement, max_file_size, stats, file_patterns,
                              error)) {
                return FALSE;
            }
        }
        return TRUE;
    }
    if (rh_node_kind(node) == RH_NODE_FILE) {
        const char *path = rh_node_path(node);
        if (path_is_archive(path)) {
            return TRUE; /* archives are read-only for workspace replace */
        }
        if (!path_matches_file_patterns(path, file_patterns)) {
            return TRUE;
        }
        return replace_file(node, pattern, replacement, max_file_size, stats,
                            error);
    }
    return TRUE;
}

gboolean rh_search_replace(const char *root, const RhSearchOptions *options,
                           const char *replacement, RhReplaceStats *out_stats,
                           GError **error) {
    RhReplaceStats local_stats = {0};
    RhReplaceStats *stats = out_stats != NULL ? out_stats : &local_stats;
    if (root == NULL || root[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Search root is empty");
        return FALSE;
    }
    RhSearchOptions opts = options != NULL ? *options
                                           : rh_search_options_default();
    RhTextPattern *pattern = rh_text_pattern_new_ex(opts.query, opts.regex,
                                                    opts.case_sensitive,
                                                    opts.whole_word, error);
    if (pattern == NULL) {
        return FALSE;
    }
    RhScanOptions scan = rh_scan_options_default();
    scan.show_hidden = opts.include_hidden;
    RhNode *tree = rh_workspace_scan(root, &scan, error);
    if (tree == NULL) {
        rh_text_pattern_free(pattern);
        return FALSE;
    }
    gsize max_file_size = opts.max_file_size > 0 ? opts.max_file_size
                                                 : DEFAULT_MAX_FILE_SIZE;
    gboolean ok = replace_node(tree, pattern,
                               replacement != NULL ? replacement : "",
                               max_file_size, stats, opts.file_patterns,
                               error);
    rh_text_pattern_free(pattern);
    rh_workspace_free(tree);
    if (out_stats == NULL) {
        rh_replace_stats_clear(&local_stats);
    }
    return ok;
}

void rh_replace_stats_clear(RhReplaceStats *stats) {
    if (stats == NULL) {
        return;
    }
    if (stats->changed_paths != NULL) {
        g_ptr_array_unref(stats->changed_paths);
    }
    stats->changed_paths = NULL;
    stats->files_changed = 0;
    stats->replacements = 0;
}
