/*
 * reichide/tests/test_search.c — unit tests for core/search.c.
 */
#include "reichide/core/search.h"
#include "reichide/core/zip.h"

#include "rh_test.h"

#include <glib/gstdio.h>
#include <unistd.h>

static void test_pattern_literal(void) {
    GError *error = NULL;
    RhTextPattern *pat = rh_text_pattern_new("needle", FALSE, TRUE, &error);
    RH_CHECK(pat != NULL);
    RH_CHECK(error == NULL);
    const char *text = "one needle two NEEDLE needle";
    gsize len = strlen(text);
    gsize start = 0, end = 0;
    RH_CHECK(rh_text_pattern_next(pat, text, len, 0, &start, &end));
    RH_CHECK_INT_EQ(start, 4);
    RH_CHECK_INT_EQ(end, 10);
    RH_CHECK(rh_text_pattern_next(pat, text, len, 6, &start, &end));
    RH_CHECK_INT_EQ(start, 22);
    RH_CHECK(!rh_text_pattern_next(pat, text, len, 29, &start, &end));
    RH_CHECK(rh_text_pattern_prev(pat, text, len, 22, &start, &end));
    RH_CHECK_INT_EQ(start, 4);
    RH_CHECK(!rh_text_pattern_prev(pat, text, len, 1, &start, &end));
    RH_CHECK(rh_text_pattern_prev(pat, text, len, (gsize)-1, &start, &end));
    RH_CHECK_INT_EQ(start, 22);
    RH_CHECK_INT_EQ(rh_text_pattern_count(pat, text, len, 0), 2);
    RH_CHECK_INT_EQ(rh_text_pattern_count(pat, text, len, 1), 1);
    rh_text_pattern_free(pat);

    /* Case-insensitive literal. */
    pat = rh_text_pattern_new("needle", FALSE, FALSE, &error);
    RH_CHECK(pat != NULL);
    RH_CHECK_INT_EQ(rh_text_pattern_count(pat, text, len, 0), 3);
    RH_CHECK(rh_text_pattern_next(pat, text, len, 11, &start, &end));
    RH_CHECK_INT_EQ(start, 15);
    rh_text_pattern_free(pat);
}

static void test_pattern_regex_and_literal_meta(void) {
    GError *error = NULL;
    gsize start = 0, end = 0;
    RhTextPattern *pat = rh_text_pattern_new("a.b", FALSE, TRUE, &error);
    RH_CHECK(pat != NULL);
    RH_CHECK(!rh_text_pattern_next(pat, "axb", 3, 0, NULL, NULL));
    RH_CHECK(rh_text_pattern_next(pat, "axb a.b", 7, 0, &start, &end));
    RH_CHECK_INT_EQ(start, 4);
    RH_CHECK_INT_EQ(end, 7);
    rh_text_pattern_free(pat);

    pat = rh_text_pattern_new("a.b", TRUE, TRUE, &error);
    RH_CHECK(pat != NULL);
    RH_CHECK(rh_text_pattern_next(pat, "axb a.b", 7, 0, &start, &end));
    RH_CHECK_INT_EQ(start, 0);
    RH_CHECK_INT_EQ(end, 3);
    rh_text_pattern_free(pat);

    /* Empty matches are ignored so loops advance. */
    pat = rh_text_pattern_new("x*", TRUE, TRUE, &error);
    RH_CHECK(pat != NULL);
    RH_CHECK_INT_EQ(rh_text_pattern_count(pat, "abc", 3, 0), 0);
    guint count = 99;
    char *replaced = rh_text_pattern_replace_all(pat, "abc", 3, "y", &count,
                                                 &error);
    RH_CHECK(replaced != NULL);
    RH_CHECK_STR_EQ(replaced, "abc");
    RH_CHECK_INT_EQ(count, 0);
    g_free(replaced);
    rh_text_pattern_free(pat);
}

static void test_pattern_replace(void) {
    GError *error = NULL;
    RhTextPattern *pat = rh_text_pattern_new("aa", FALSE, TRUE, &error);
    RH_CHECK(pat != NULL);
    guint count = 0;
    char *out = rh_text_pattern_replace_all(pat, "aaaa", 4, "$1", &count, NULL);
    RH_CHECK(out != NULL);
    RH_CHECK_STR_EQ(out, "$1$1"); /* literal replacement, not backref */
    RH_CHECK_INT_EQ(count, 2);
    g_free(out);
    rh_text_pattern_free(pat);

    pat = rh_text_pattern_new("(need)le", TRUE, TRUE, &error);
    RH_CHECK(pat != NULL);
    out = rh_text_pattern_replace_all(pat, "needle needle", 13, "$1X", &count,
                                      NULL);
    RH_CHECK(out != NULL);
    RH_CHECK_STR_EQ(out, "needX needX");
    RH_CHECK_INT_EQ(count, 2);
    g_free(out);
    rh_text_pattern_free(pat);

    /* Invalid regex and empty query produce errors. */
    RH_CHECK(rh_text_pattern_new("(", TRUE, TRUE, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    RH_CHECK(rh_text_pattern_new("", FALSE, TRUE, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
}

static void build_ws(const char *root) {
    rh_test_write(root, "src/Main.java",
                  "class Main {\n  needle();\n}\n");
    rh_test_write(root, "README.md", "Needle needle NEEDLE\n");
    rh_test_write(root, ".hidden.txt", "needle hidden\n");
    rh_test_write(root, "build/out.txt", "needle ignored\n");
    rh_test_write(root, "unicode.txt", "\xC3\xA9 needle\n");
    char *bin = g_build_filename(root, "bin.dat", NULL);
    const char data[] = {'n', 'e', 'e', 'd', 'l', 'e', '\0', 'x'};
    g_file_set_contents(bin, data, sizeof(data), NULL);
    g_free(bin);
}

static void test_whole_word(void) {
    const char *text = "cat catalog cat. scatter\ncat\n";
    GError *error = NULL;
    RhTextPattern *pattern = rh_text_pattern_new_ex("cat", FALSE, TRUE, TRUE,
                                                    &error);
    RH_CHECK(pattern != NULL && error == NULL);
    RH_CHECK_INT_EQ(rh_text_pattern_count(pattern, text, strlen(text), 0), 3);
    RhTextPattern *regex = rh_text_pattern_new_ex("cat|dog", TRUE, TRUE, TRUE,
                                                  &error);
    RH_CHECK(regex != NULL && error == NULL);
    const char *animals = "cat catalog dog hotdog dog.";
    RH_CHECK_INT_EQ(rh_text_pattern_count(regex, animals, strlen(animals), 0),
                    3);
    rh_text_pattern_free(pattern);
    rh_text_pattern_free(regex);
}

static void test_search_run(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-search-XXXXXX", &error);
    RH_CHECK(root != NULL);
    build_ws(root);
    char *outside = g_build_filename(g_get_tmp_dir(), "rh-search-outside.txt",
                                     NULL);
    g_file_set_contents(outside, "needle outside\n", -1, NULL);
    char *link_path = g_build_filename(root, "escape.txt", NULL);
    RH_CHECK(symlink(outside, link_path) == 0);

    RhSearchOptions opts = rh_search_options_default();
    opts.query = "needle";
    RhSearchResult *res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK(error == NULL);
    /* README (3) + Main (1) + unicode (1); hidden/ignored/binary/symlink
     * skipped. */
    RH_CHECK_INT_EQ(rh_search_result_length(res), 5);
    RH_CHECK_INT_EQ(rh_search_result_files_matched(res), 3);
    RH_CHECK_INT_EQ(rh_search_result_files_scanned(res), 3);
    RH_CHECK(!rh_search_result_truncated(res));

    /* Directory-first DFS order: src/Main.java, README.md (3 matches),
     * unicode.txt. */
    const RhSearchMatch *main_match = rh_search_result_get(res, 0);
    RH_CHECK(main_match != NULL);
    RH_CHECK_INT_EQ(main_match->line, 2);
    RH_CHECK_INT_EQ(main_match->column, 3);
    RH_CHECK_STR_EQ(main_match->preview, "  needle();");
    char *main_path = g_build_filename(root, "src/Main.java", NULL);
    RH_CHECK_STR_EQ(main_match->path, main_path);
    g_free(main_path);

    const RhSearchMatch *first = rh_search_result_get(res, 1);
    RH_CHECK(first != NULL);
    char *readme_path = g_build_filename(root, "README.md", NULL);
    RH_CHECK_STR_EQ(first->path, readme_path);
    g_free(readme_path);
    RH_CHECK_INT_EQ(first->line, 1);
    RH_CHECK_INT_EQ(first->column, 1);
    RH_CHECK_STR_EQ(first->preview, "Needle needle NEEDLE");
    const RhSearchMatch *third = rh_search_result_get(res, 3);
    RH_CHECK(third != NULL);
    RH_CHECK_INT_EQ(third->column, 15);

    const RhSearchMatch *uni = rh_search_result_get(res, 4);
    RH_CHECK(uni != NULL);
    RH_CHECK_INT_EQ(uni->column, 3); /* é is one codepoint */
    RH_CHECK(rh_search_result_get(res, 5) == NULL);
    rh_search_result_free(res);

    /* File type filters (comma-separated globs on basenames/paths). */
    opts.file_patterns = "*.java";
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 1);
    RH_CHECK_INT_EQ(rh_search_result_files_matched(res), 1);
    rh_search_result_free(res);
    opts.file_patterns = "*.md,*.txt";
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 4);
    RH_CHECK_INT_EQ(rh_search_result_files_matched(res), 2);
    rh_search_result_free(res);
    opts.file_patterns = NULL;

    /* Case-sensitive. */
    opts.case_sensitive = TRUE;
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 3);
    rh_search_result_free(res);
    opts.case_sensitive = FALSE;

    /* include_hidden adds .hidden.txt. */
    opts.include_hidden = TRUE;
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 6);
    rh_search_result_free(res);
    opts.include_hidden = FALSE;

    /* Truncation. */
    opts.max_results = 2;
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 2);
    RH_CHECK(rh_search_result_truncated(res));
    rh_search_result_free(res);
    opts.max_results = 0;

    /* Regex + invalid regex. */
    opts.regex = TRUE;
    opts.query = "needle\\(\\)";
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 1);
    RH_CHECK_INT_EQ(rh_search_result_get(res, 0)->line, 2);
    rh_search_result_free(res);
    opts.query = "(";
    RH_CHECK(rh_search_run(root, &opts, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    opts.regex = FALSE;
    opts.query = "";
    RH_CHECK(rh_search_run(root, &opts, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    opts.query = "needle";
    RH_CHECK(rh_search_run(NULL, &opts, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);

    /* Max file size skips large files (all fixture files are > 4 bytes). */
    opts.max_file_size = 4;
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 0);
    rh_search_result_free(res);

    g_remove(link_path);
    g_remove(outside);
    g_free(link_path);
    g_free(outside);
    rh_test_remove_tree(root);
    g_free(root);
}

static void test_search_replace(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-replace-XXXXXX", &error);
    RH_CHECK(root != NULL);
    rh_test_write(root, "a.txt", "foo foo\n");
    rh_test_write(root, "sub/b.txt", "foo bar foo\n");
    rh_test_write(root, ".hidden.txt", "foo\n");
    rh_test_write(root, "build/c.txt", "foo\n");

    RhSearchOptions opts = rh_search_options_default();
    opts.query = "foo";
    RhReplaceStats filtered = {0};
    opts.file_patterns = "a.txt";
    RH_CHECK(rh_search_replace(root, &opts, "baz", &filtered, &error));
    RH_CHECK_INT_EQ(filtered.files_changed, 1);
    RH_CHECK_INT_EQ(filtered.replacements, 2);
    rh_replace_stats_clear(&filtered);
    opts.file_patterns = NULL;
    char *reset_a = g_build_filename(root, "a.txt", NULL);
    g_file_set_contents(reset_a, "foo foo\n", -1, NULL);
    g_free(reset_a);

    RhReplaceStats stats = {0};
    RH_CHECK(rh_search_replace(root, &opts, "baz", &stats, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(stats.files_changed, 2);
    RH_CHECK_INT_EQ(stats.replacements, 4);
    RH_CHECK(stats.changed_paths != NULL);
    RH_CHECK_INT_EQ(stats.changed_paths->len, 2);

    char *p = g_build_filename(root, "a.txt", NULL);
    char *content = NULL;
    g_file_get_contents(p, &content, NULL, NULL);
    RH_CHECK_STR_EQ(content, "baz baz\n");
    g_free(content);
    g_free(p);
    p = g_build_filename(root, "sub/b.txt", NULL);
    g_file_get_contents(p, &content, NULL, NULL);
    RH_CHECK_STR_EQ(content, "baz bar baz\n");
    g_free(content);
    g_free(p);
    p = g_build_filename(root, ".hidden.txt", NULL);
    g_file_get_contents(p, &content, NULL, NULL);
    RH_CHECK_STR_EQ(content, "foo\n");
    g_free(content);
    p = g_build_filename(root, "build/c.txt", NULL);
    g_file_get_contents(p, &content, NULL, NULL);
    RH_CHECK_STR_EQ(content, "foo\n");
    g_free(content);
    g_free(p);
    rh_replace_stats_clear(&stats);

    /* Regex with backreference. */
    rh_test_write(root, "sub/b.txt", "name=alpha name=beta\n");
    opts.query = "name=([a-z]+)";
    opts.regex = TRUE;
    opts.case_sensitive = TRUE;
    RH_CHECK(rh_search_replace(root, &opts, "user:$1", NULL, &error));
    RH_CHECK(error == NULL);
    p = g_build_filename(root, "sub/b.txt", NULL);
    g_file_get_contents(p, &content, NULL, NULL);
    RH_CHECK_STR_EQ(content, "user:alpha user:beta\n");
    g_free(content);
    g_free(p);

    /* Invalid regex leaves files untouched and reports an error. */
    opts.query = "(";
    stats = (RhReplaceStats){0};
    RH_CHECK(!rh_search_replace(root, &opts, "x", &stats, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    rh_replace_stats_clear(&stats);

    rh_test_remove_tree(root);
    g_free(root);
}

static void put16(GByteArray *out, guint16 v) {
    guint8 b[2] = {(guint8)(v & 0xff), (guint8)(v >> 8)};
    g_byte_array_append(out, b, 2);
}

static void put32(GByteArray *out, guint32 v) {
    guint8 b[4] = {(guint8)(v & 0xff), (guint8)(v >> 8),
                   (guint8)(v >> 16), (guint8)(v >> 24)};
    g_byte_array_append(out, b, 4);
}

/* Build a minimal stored-method ZIP with one text entry for archive search. */
static void write_test_jar(const char *path, const char *entry,
                           const char *data) {
    GByteArray *out = g_byte_array_new();
    guint32 data_len = (guint32)strlen(data);
    guint16 name_len = (guint16)strlen(entry);
    put32(out, 0x04034b50u);
    put16(out, 20);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put32(out, 0);
    put32(out, data_len);
    put32(out, data_len);
    put16(out, name_len);
    put16(out, 0);
    g_byte_array_append(out, (const guint8 *)entry, name_len);
    g_byte_array_append(out, (const guint8 *)data, data_len);
    guint32 cd_offset = out->len;
    put32(out, 0x02014b50u);
    put16(out, 20);
    put16(out, 20);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put32(out, 0);
    put32(out, data_len);
    put32(out, data_len);
    put16(out, name_len);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put32(out, 0);
    put32(out, 0);
    g_byte_array_append(out, (const guint8 *)entry, name_len);
    guint32 cd_size = out->len - cd_offset;
    put32(out, 0x06054b50u);
    put16(out, 0);
    put16(out, 0);
    put16(out, 1);
    put16(out, 1);
    put32(out, cd_size);
    put32(out, cd_offset);
    put16(out, 0);
    g_file_set_contents(path, (const gchar *)out->data, out->len, NULL);
    g_byte_array_free(out, TRUE);
}

static void test_search_archives(void) {
    GError *error = NULL;
    char *root = g_dir_make_tmp("rh-search-jar-XXXXXX", &error);
    RH_CHECK(root != NULL);
    rh_test_write(root, "a.txt", "needle in file\n");
    char *lib = g_build_filename(root, "lib", NULL);
    g_mkdir_with_parents(lib, 0700);
    char *jar = g_build_filename(lib, "sample.jar", NULL);
    write_test_jar(jar,
                   "pkg/A.java",
                   "class A {\n  int value = needle;\n}\n");

    RhSearchOptions opts = rh_search_options_default();
    opts.query = "needle";
    RhSearchResult *res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL && error == NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 1);
    const RhSearchMatch *m = rh_search_result_get(res, 0);
    RH_CHECK(m->entry == NULL);
    rh_search_result_free(res);

    opts.include_archives = TRUE;
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL && error == NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 2);
    const RhSearchMatch *arch = NULL;
    for (guint i = 0; i < rh_search_result_length(res); i++) {
        const RhSearchMatch *candidate = rh_search_result_get(res, i);
        if (candidate->entry != NULL) {
            arch = candidate;
        }
    }
    RH_CHECK(arch != NULL);
    RH_CHECK_STR_EQ(arch->path, jar);
    RH_CHECK_STR_EQ(arch->entry, "pkg/A.java");
    RH_CHECK_INT_EQ(arch->line, 2);
    RH_CHECK(arch->preview != NULL && strstr(arch->preview, "needle") != NULL);
    rh_search_result_free(res);

    /* Entry glob filtering applies to archive members. */
    opts.file_patterns = "*.java";
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 1);
    RH_CHECK(rh_search_result_get(res, 0)->entry != NULL);
    rh_search_result_free(res);
    opts.file_patterns = "*.md";
    res = rh_search_run(root, &opts, &error);
    RH_CHECK(res != NULL);
    RH_CHECK_INT_EQ(rh_search_result_length(res), 0);
    rh_search_result_free(res);
    opts.file_patterns = NULL;

    /* Replace updates regular files but leaves archives untouched. */
    RhReplaceStats stats = {0};
    RH_CHECK(rh_search_replace(root, &opts, "clamp", &stats, &error));
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(stats.files_changed, 1);
    RH_CHECK_INT_EQ(stats.replacements, 1);
    rh_replace_stats_clear(&stats);
    RhZip *zip = rh_zip_open(jar, &error);
    RH_CHECK(zip != NULL);
    char *data = NULL;
    gsize len = 0;
    RH_CHECK(rh_zip_read_entry(zip, 0, &data, &len, &error));
    RH_CHECK(data != NULL && strstr(data, "needle") != NULL);
    g_free(data);
    rh_zip_free(zip);

    g_free(jar);
    g_free(lib);
    rh_test_remove_tree(root);
    g_free(root);
}

RH_TEST_MAIN("search", {
    RH_RUN(test_pattern_literal);
    RH_RUN(test_pattern_regex_and_literal_meta);
    RH_RUN(test_pattern_replace);
    RH_RUN(test_search_run);
    RH_RUN(test_search_replace);
    RH_RUN(test_search_archives);
    RH_RUN(test_whole_word);
})
