/*
 * reichide/core/textedit.c — line-based editing primitives.
 *
 * Lines are represented as the array produced by g_strsplit(text, "\n", -1):
 * joining the array with "\n" reproduces the original text exactly, and a
 * trailing newline yields a final empty line. Column and selection offsets are
 * Unicode codepoints; newlines/spaces/tabs are single bytes so byte scanning
 * for indentation and boundaries is safe on UTF-8 text.
 */
#include "reichide/core/textedit.h"

#include <string.h>

typedef struct {
    char **lines;
    int count;
    int *starts; /* char offset of each line; count + 1 entries */
    int total;   /* total char count */
} LineTable;

static void line_table_clear(LineTable *table) {
    if (table == NULL) {
        return;
    }
    g_strfreev(table->lines);
    g_free(table->starts);
    memset(table, 0, sizeof(*table));
}

static void line_table_build(LineTable *table, const char *text) {
    memset(table, 0, sizeof(*table));
    table->lines = g_strsplit(text != NULL ? text : "", "\n", -1);
    table->count = (int)g_strv_length(table->lines);
    table->starts = g_new0(int, (gsize)table->count + 1);
    int offset = 0;
    for (int i = 0; i < table->count; i++) {
        table->starts[i] = offset;
        offset += (int)g_utf8_strlen(table->lines[i], -1) + 1;
    }
    table->starts[table->count] = offset;
    table->total = offset - 1;
}

static int line_offset(const LineTable *table, int line, int column) {
    if (line < 0) {
        line = 0;
        column = 0;
    }
    if (line >= table->count) {
        return table->total;
    }
    int length = (int)g_utf8_strlen(table->lines[line], -1);
    if (column < 0) {
        column = 0;
    }
    if (column > length) {
        column = length;
    }
    return table->starts[line] + column;
}

static void clamp_offsets(const char *text, int *sel_start, int *sel_end) {
    int total = (int)g_utf8_strlen(text != NULL ? text : "", -1);
    int start = sel_start != NULL ? *sel_start : 0;
    int end = sel_end != NULL ? *sel_end : start;
    if (start < 0) {
        start = 0;
    }
    if (start > total) {
        start = total;
    }
    if (end < 0) {
        end = 0;
    }
    if (end > total) {
        end = total;
    }
    if (end < start) {
        int swap = start;
        start = end;
        end = swap;
    }
    if (sel_start != NULL) {
        *sel_start = start;
    }
    if (sel_end != NULL) {
        *sel_end = end;
    }
}

/* Line index containing char offset (number of '\n' before it). */
static int line_index_at(const char *text, int offset) {
    const char *pointer = g_utf8_offset_to_pointer(text, offset);
    int index = 0;
    for (const char *p = text; p < pointer; p++) {
        if (*p == '\n') {
            index++;
        }
    }
    return index;
}

static gboolean previous_char_is_newline(const char *text, int offset) {
    if (offset <= 0) {
        return FALSE;
    }
    const char *pointer = g_utf8_offset_to_pointer(text, offset);
    return pointer > text && pointer[-1] == '\n';
}

/* Inclusive selected line range. */
static void selected_lines(const char *text, const LineTable *table,
                           int sel_start, int sel_end, int *first, int *last) {
    int start_line = line_index_at(text, sel_start);
    int end_line = line_index_at(text, sel_end);
    if (sel_end > sel_start && previous_char_is_newline(text, sel_end)) {
        end_line--;
    }
    if (start_line < 0) {
        start_line = 0;
    }
    if (start_line >= table->count) {
        start_line = table->count - 1;
    }
    if (end_line < start_line) {
        end_line = start_line;
    }
    if (end_line >= table->count) {
        end_line = table->count - 1;
    }
    *first = start_line;
    *last = end_line;
}

static char *join_lines(char **lines) {
    return g_strjoinv("\n", lines);
}

static RhTextEditResult result_from_table(char **lines, int sel_start,
                                          int sel_end) {
    char *joined = join_lines(lines);
    int total = (int)g_utf8_strlen(joined, -1);
    if (sel_start < 0) {
        sel_start = 0;
    }
    if (sel_end < sel_start) {
        sel_end = sel_start;
    }
    if (sel_start > total) {
        sel_start = total;
    }
    if (sel_end > total) {
        sel_end = total;
    }
    RhTextEditResult result = {joined, sel_start, sel_end};
    return result;
}

static RhTextEditResult identity_result(const char *text, int sel_start,
                                        int sel_end) {
    const char *source = text != NULL ? text : "";
    clamp_offsets(source, &sel_start, &sel_end);
    RhTextEditResult result = {g_strdup(source), sel_start, sel_end};
    return result;
}

/* Number of leading spaces/tabs in bytes (ASCII == chars). */
static int leading_indent_bytes(const char *line) {
    int count = 0;
    while (line[count] == ' ' || line[count] == '\t') {
        count++;
    }
    return count;
}

static int apply_line_column_edit(int column, int edit_pos, int removed,
                                  int inserted) {
    if (removed == 0 && inserted == 0) {
        return column;
    }
    if (column < edit_pos) {
        return column;
    }
    if (column <= edit_pos + removed) {
        return edit_pos + inserted;
    }
    return column - removed + inserted;
}

RhTextEditResult rh_text_toggle_comment(const char *text, int sel_start,
                                        int sel_end, const char *prefix) {
    const char *source = text != NULL ? text : "";
    if (prefix == NULL || prefix[0] == '\0') {
        return identity_result(source, sel_start, sel_end);
    }
    clamp_offsets(source, &sel_start, &sel_end);
    LineTable old;
    line_table_build(&old, source);
    int first = 0;
    int last = 0;
    selected_lines(source, &old, sel_start, sel_end, &first, &last);
    int prefix_chars = (int)g_utf8_strlen(prefix, -1);
    int prefix_bytes = (int)strlen(prefix);

    gboolean any_actionable = FALSE;
    gboolean all_commented = TRUE;
    for (int i = first; i <= last; i++) {
        const char *rest = old.lines[i] + leading_indent_bytes(old.lines[i]);
        if (*rest == '\0') {
            continue;
        }
        any_actionable = TRUE;
        if (!g_str_has_prefix(rest, prefix)) {
            all_commented = FALSE;
        }
    }
    if (!any_actionable) {
        line_table_clear(&old);
        return identity_result(source, sel_start, sel_end);
    }
    char **new_lines = g_new0(char *, (gsize)old.count + 1);
    int *edit_pos = g_new0(int, old.count);
    int *removed = g_new0(int, old.count);
    int *inserted = g_new0(int, old.count);
    for (int i = 0; i < old.count; i++) {
        if (i < first || i > last) {
            new_lines[i] = g_strdup(old.lines[i]);
            continue;
        }
        int indent_bytes = leading_indent_bytes(old.lines[i]);
        const char *rest = old.lines[i] + indent_bytes;
        if (*rest == '\0') {
            new_lines[i] = g_strdup(old.lines[i]);
            continue;
        }
        int indent_chars = (int)g_utf8_pointer_to_offset(old.lines[i], rest);
        edit_pos[i] = indent_chars;
        if (all_commented) {
            int remove_bytes = prefix_bytes;
            int remove_chars = prefix_chars;
            if (rest[prefix_bytes] == ' ') {
                remove_bytes++;
                remove_chars++;
            }
            removed[i] = remove_chars;
            char *before = g_strndup(old.lines[i], (gsize)indent_bytes);
            new_lines[i] = g_strconcat(before, rest + remove_bytes, NULL);
            g_free(before);
        } else if (g_str_has_prefix(rest, prefix)) {
            /* Mixed selection: already commented lines stay untouched. */
            new_lines[i] = g_strdup(old.lines[i]);
        } else {
            inserted[i] = prefix_chars + 1;
            char *before = g_strndup(old.lines[i], (gsize)indent_bytes);
            new_lines[i] = g_strdup_printf("%s%s %s", before, prefix, rest);
            g_free(before);
        }
    }
    LineTable updated;
    memset(&updated, 0, sizeof(updated));
    updated.lines = new_lines;
    updated.count = old.count;
    updated.starts = g_new0(int, (gsize)updated.count + 1);
    int offset = 0;
    for (int i = 0; i < updated.count; i++) {
        updated.starts[i] = offset;
        offset += (int)g_utf8_strlen(new_lines[i], -1) + 1;
    }
    updated.starts[updated.count] = offset;
    updated.total = offset - 1;

    int start_line = line_index_at(source, sel_start);
    int end_line = line_index_at(source, sel_end);
    int start_col = sel_start - old.starts[start_line];
    int end_col = sel_end - old.starts[end_line];
    if (start_line < old.count) {
        start_col = apply_line_column_edit(start_col, edit_pos[start_line],
                                            removed[start_line],
                                            inserted[start_line]);
    }
    if (end_line < old.count) {
        end_col = apply_line_column_edit(end_col, edit_pos[end_line],
                                          removed[end_line],
                                          inserted[end_line]);
    }
    int new_start = line_offset(&updated, start_line, start_col);
    int new_end = line_offset(&updated, end_line, end_col);
    RhTextEditResult result = result_from_table(new_lines, new_start, new_end);
    g_free(edit_pos);
    g_free(removed);
    g_free(inserted);
    g_free(updated.starts);
    line_table_clear(&old);
    return result;
}

RhTextEditResult rh_text_duplicate_lines(const char *text, int sel_start,
                                         int sel_end) {
    const char *source = text != NULL ? text : "";
    clamp_offsets(source, &sel_start, &sel_end);
    LineTable old;
    line_table_build(&old, source);
    int first = 0;
    int last = 0;
    selected_lines(source, &old, sel_start, sel_end, &first, &last);
    int count = last - first + 1;
    int new_count = old.count + count;
    char **new_lines = g_new0(char *, (gsize)new_count + 1);
    int out = 0;
    for (int i = 0; i <= last; i++) {
        new_lines[out++] = g_strdup(old.lines[i]);
    }
    for (int i = first; i <= last; i++) {
        new_lines[out++] = g_strdup(old.lines[i]);
    }
    for (int i = last + 1; i < old.count; i++) {
        new_lines[out++] = g_strdup(old.lines[i]);
    }
    LineTable updated;
    memset(&updated, 0, sizeof(updated));
    updated.lines = new_lines;
    updated.count = new_count;
    updated.starts = g_new0(int, (gsize)new_count + 1);
    int offset = 0;
    for (int i = 0; i < new_count; i++) {
        updated.starts[i] = offset;
        offset += (int)g_utf8_strlen(new_lines[i], -1) + 1;
    }
    updated.starts[new_count] = offset;
    updated.total = offset - 1;

    int start_line = line_index_at(source, sel_start);
    int end_line = line_index_at(source, sel_end);
    int start_col = sel_start - old.starts[start_line];
    int end_col = sel_end - old.starts[end_line];
    gboolean end_at_next = sel_end > sel_start &&
                           previous_char_is_newline(source, sel_end);
    int new_start = line_offset(&updated, last + 1, start_col);
    int new_end;
    if (end_at_next) {
        new_end = line_offset(&updated, last + 1 + count, 0);
    } else {
        new_end = line_offset(&updated, last + count, end_col);
    }
    RhTextEditResult result = result_from_table(new_lines, new_start, new_end);
    g_free(updated.starts);
    line_table_clear(&old);
    return result;
}

RhTextEditResult rh_text_move_lines(const char *text, int sel_start,
                                    int sel_end, int direction) {
    const char *source = text != NULL ? text : "";
    if (direction != -1 && direction != 1) {
        return identity_result(source, sel_start, sel_end);
    }
    clamp_offsets(source, &sel_start, &sel_end);
    LineTable old;
    line_table_build(&old, source);
    int first = 0;
    int last = 0;
    selected_lines(source, &old, sel_start, sel_end, &first, &last);
    if ((direction == -1 && first == 0) ||
        (direction == 1 && last >= old.count - 1)) {
        line_table_clear(&old);
        return identity_result(source, sel_start, sel_end);
    }
    char **new_lines = g_new0(char *, (gsize)old.count + 1);
    if (direction == -1) {
        for (int i = 0; i < first - 1; i++) {
            new_lines[i] = g_strdup(old.lines[i]);
        }
        for (int i = first; i <= last; i++) {
            new_lines[i - 1] = g_strdup(old.lines[i]);
        }
        new_lines[last] = g_strdup(old.lines[first - 1]);
        for (int i = last + 1; i < old.count; i++) {
            new_lines[i] = g_strdup(old.lines[i]);
        }
    } else {
        for (int i = 0; i < first; i++) {
            new_lines[i] = g_strdup(old.lines[i]);
        }
        new_lines[first] = g_strdup(old.lines[last + 1]);
        for (int i = first; i <= last; i++) {
            new_lines[i + 1] = g_strdup(old.lines[i]);
        }
        for (int i = last + 2; i < old.count; i++) {
            new_lines[i] = g_strdup(old.lines[i]);
        }
    }
    LineTable updated;
    memset(&updated, 0, sizeof(updated));
    updated.lines = new_lines;
    updated.count = old.count;
    updated.starts = g_new0(int, (gsize)old.count + 1);
    int offset = 0;
    for (int i = 0; i < old.count; i++) {
        updated.starts[i] = offset;
        offset += (int)g_utf8_strlen(new_lines[i], -1) + 1;
    }
    updated.starts[old.count] = offset;
    updated.total = offset - 1;

    int start_line = line_index_at(source, sel_start);
    int end_line = line_index_at(source, sel_end);
    int start_col = sel_start - old.starts[start_line];
    int end_col = sel_end - old.starts[end_line];
    gboolean end_at_next = sel_end > sel_start &&
                           previous_char_is_newline(source, sel_end);
    int new_start = line_offset(&updated, first + direction, start_col);
    int new_end;
    if (end_at_next) {
        int boundary = last + direction + 1;
        if (boundary >= updated.count) {
            new_end = updated.total;
        } else {
            new_end = line_offset(&updated, boundary, 0);
        }
    } else {
        new_end = line_offset(&updated, last + direction, end_col);
    }
    RhTextEditResult result = result_from_table(new_lines, new_start, new_end);
    g_free(updated.starts);
    line_table_clear(&old);
    return result;
}

RhTextEditResult rh_text_indent_lines(const char *text, int sel_start,
                                      int sel_end, const char *indent,
                                      gboolean outdent) {
    const char *source = text != NULL ? text : "";
    const char *indent_text = indent != NULL ? indent : "";
    if (!outdent && indent_text[0] == '\0') {
        return identity_result(source, sel_start, sel_end);
    }
    clamp_offsets(source, &sel_start, &sel_end);
    LineTable old;
    line_table_build(&old, source);
    int first = 0;
    int last = 0;
    selected_lines(source, &old, sel_start, sel_end, &first, &last);
    int indent_chars = (int)g_utf8_strlen(indent_text, -1);
    int indent_bytes = (int)strlen(indent_text);
    char **new_lines = g_new0(char *, (gsize)old.count + 1);
    int *removed = g_new0(int, old.count);
    int *inserted = g_new0(int, old.count);
    for (int i = 0; i < old.count; i++) {
        if (i < first || i > last) {
            new_lines[i] = g_strdup(old.lines[i]);
            continue;
        }
        if (!outdent) {
            inserted[i] = indent_chars;
            new_lines[i] = g_strconcat(indent_text, old.lines[i], NULL);
        } else {
            int remove_bytes = 0;
            if (old.lines[i][0] == '\t') {
                remove_bytes = 1;
            } else {
                int spaces = 0;
                while (old.lines[i][spaces] == ' ' && spaces < indent_bytes) {
                    spaces++;
                }
                remove_bytes = spaces;
            }
            removed[i] = remove_bytes;
            new_lines[i] = g_strdup(old.lines[i] + remove_bytes);
        }
    }
    LineTable updated;
    memset(&updated, 0, sizeof(updated));
    updated.lines = new_lines;
    updated.count = old.count;
    updated.starts = g_new0(int, (gsize)old.count + 1);
    int offset = 0;
    for (int i = 0; i < old.count; i++) {
        updated.starts[i] = offset;
        offset += (int)g_utf8_strlen(new_lines[i], -1) + 1;
    }
    updated.starts[old.count] = offset;
    updated.total = offset - 1;

    int start_line = line_index_at(source, sel_start);
    int end_line = line_index_at(source, sel_end);
    int start_col = sel_start - old.starts[start_line];
    int end_col = sel_end - old.starts[end_line];
    if (start_line < old.count) {
        start_col = apply_line_column_edit(start_col, 0, removed[start_line],
                                           inserted[start_line]);
    }
    if (end_line < old.count) {
        end_col = apply_line_column_edit(end_col, 0, removed[end_line],
                                         inserted[end_line]);
    }
    int new_start = line_offset(&updated, start_line, start_col);
    int new_end = line_offset(&updated, end_line, end_col);
    RhTextEditResult result = result_from_table(new_lines, new_start, new_end);
    g_free(removed);
    g_free(inserted);
    g_free(updated.starts);
    line_table_clear(&old);
    return result;
}
