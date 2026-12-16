/*
 * reichide/ui/editor.c — editor widget implementation.
 *
 * Rendering pipeline:
 *   root GtkBox ── gutter GtkDrawingArea (line numbers, synced to vadjustment)
 *              └─ GtkScrolledWindow ─ GtkTextView (buffer + syntax tags)
 *
 * Syntax highlighting is a debounced idle/timeout pass over the Java lexer
 * (core/syntax.c). It converts lexer byte offsets to GtkTextBuffer character
 * offsets in one linear pass so UTF-8 source works without O(n^2) behaviour.
 * Line numbers are drawn only for visible lines using iter locations from the
 * text view, minus the vertical adjustment value.
 */
#include "reichide/ui/editor.h"

#include <glib/gstdio.h>
#include <pango/pango.h>
#include <string.h>

#include "reichide/core/syntax.h"
#include "reichide/core/textedit.h"
#include "reichide/core/textpos.h"
#include "reichide/core/util.h"
#include "reichide/ui/theme.h"

#define GUTTER_PADDING 10
#define GUTTER_MIN_WIDTH 42
#define HIGHLIGHT_DELAY_MS 70

struct _RhEditor {
    GtkWidget *root;
    GtkWidget *gutter;
    GtkWidget *scrolled;
    GtkWidget *text_view;
    GtkTextBuffer *buffer;
    GtkTextTag *current_line_tag;
    GtkTextTag *bracket_tag;
    char *path;
    gboolean dirty;
    gboolean loading;
    gboolean java_source;
    guint highlight_source;
    guint gutter_source;
    GtkWidget *popup;

    /* copied preferences */
    int tab_width;
    gboolean insert_spaces;
    gboolean show_line_numbers;
    gboolean highlight_current_line;
    gboolean word_wrap;
    gboolean auto_indent;
    gboolean bracket_matching;

    RhEditorChangedFunc changed_cb;
    gpointer changed_user_data;
    RhEditorCursorFunc cursor_cb;
    gpointer cursor_user_data;
};

static const char *const SEMANTIC_TYPES[] = {
    "namespace", "type", "class", "enum", "interface", "struct",
    "typeParameter", "parameter", "variable", "property", "enumMember",
    "event", "function", "method", "macro", "keyword", "modifier",
    "comment", "string", "number", "regexp", "operator", "decorator",
};

static const char *semantic_color_for(const char *type) {
    const RhThemeColors *c = rh_theme_colors();
    if (type == NULL) {
        return NULL;
    }
    if (g_strcmp0(type, "namespace") == 0) {
        return c->syntax_type;
    }
    if (g_strcmp0(type, "type") == 0 || g_strcmp0(type, "class") == 0 ||
        g_strcmp0(type, "enum") == 0 || g_strcmp0(type, "interface") == 0 ||
        g_strcmp0(type, "struct") == 0 ||
        g_strcmp0(type, "typeParameter") == 0) {
        return c->syntax_type;
    }
    if (g_strcmp0(type, "method") == 0 || g_strcmp0(type, "function") == 0) {
        return c->syntax_method;
    }
    if (g_strcmp0(type, "parameter") == 0) {
        return c->syntax_parameter;
    }
    if (g_strcmp0(type, "variable") == 0 || g_strcmp0(type, "property") == 0 ||
        g_strcmp0(type, "enumMember") == 0 || g_strcmp0(type, "event") == 0) {
        return c->syntax_variable;
    }
    if (g_strcmp0(type, "keyword") == 0 || g_strcmp0(type, "modifier") == 0 ||
        g_strcmp0(type, "operator") == 0 || g_strcmp0(type, "macro") == 0) {
        return c->syntax_keyword;
    }
    if (g_strcmp0(type, "comment") == 0) {
        return c->syntax_comment;
    }
    if (g_strcmp0(type, "string") == 0 || g_strcmp0(type, "regexp") == 0) {
        return c->syntax_string;
    }
    if (g_strcmp0(type, "number") == 0) {
        return c->syntax_number;
    }
    if (g_strcmp0(type, "decorator") == 0) {
        return c->syntax_annotation;
    }
    return NULL;
}

static void add_diag_tag(GtkTextTagTable *table, const char *name,
                         PangoUnderline style, const char *color) {
    GdkRGBA rgba;
    gdk_rgba_parse(&rgba, color);
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", name, "underline", style,
        "underline-rgba", &rgba, NULL));
}


/* ---- helpers ---------------------------------------------------------- */

static gboolean is_java_path(const char *path) {
    return path != NULL && g_str_has_suffix(path, ".java");
}

static void notify_changed(RhEditor *self) {
    if (self->changed_cb != NULL) {
        self->changed_cb(self, self->changed_user_data);
    }
}

static void notify_cursor(RhEditor *self) {
    if (self->cursor_cb == NULL) {
        return;
    }
    int line = 1;
    int col = 1;
    rh_editor_get_cursor(self, &line, &col);
    self->cursor_cb(self, line, col, self->cursor_user_data);
}

/* ---- line number gutter ---------------------------------------------- */

static void draw_line_numbers(GtkDrawingArea *area, cairo_t *cr, int width,
                              int height, gpointer user_data) {
    (void)area;
    RhEditor *self = user_data;
    if (!self->show_line_numbers) {
        return;
    }
    GtkTextIter iter;
    gtk_text_buffer_get_start_iter(self->buffer, &iter);
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    int cursor_line = gtk_text_iter_get_line(&cursor);

    GdkRectangle visible;
    gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(self->text_view), &visible);
    GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scrolled));
    double scroll_y = gtk_adjustment_get_value(vadj);

    /* Colors come from the theme module so the editor follows the desktop. */
    const RhThemeColors *colors = rh_theme_colors();
    GdkRGBA normal;
    gdk_rgba_parse(&normal, colors->editor_gutter_fg);
    GdkRGBA active;
    gdk_rgba_parse(&active, colors->editor_gutter_active_fg);

    PangoLayout *layout = gtk_widget_create_pango_layout(self->text_view, NULL);

    int line_top = 0;
    gtk_text_view_get_line_at_y(GTK_TEXT_VIEW(self->text_view), &iter,
                                (int)scroll_y + 1, &line_top);
    for (;;) {
        int line = gtk_text_iter_get_line(&iter);
        GdkRectangle loc;
        gtk_text_view_get_iter_location(GTK_TEXT_VIEW(self->text_view), &iter,
                                        &loc);
        int y = loc.y - (int)scroll_y;
        if (y > height) {
            break;
        }
        if (line != cursor_line) {
            gdk_cairo_set_source_rgba(cr, &normal);
        } else {
            gdk_cairo_set_source_rgba(cr, &active);
        }
        char number[16];
        g_snprintf(number, sizeof(number), "%d", line + 1);
        pango_layout_set_text(layout, number, -1);
        int text_w = 0;
        int text_h = 0;
        pango_layout_get_pixel_size(layout, &text_w, &text_h);
        cairo_move_to(cr, width - GUTTER_PADDING - text_w,
                      y + (loc.height - text_h) / 2.0);
        pango_cairo_show_layout(cr, layout);
        if (!gtk_text_iter_forward_line(&iter)) {
            break;
        }
        if (gtk_text_iter_get_line(&iter) <= line) {
            break; /* defensive: never loop on malformed iterators */
        }
        if (line > 10000000) {
            break;
        }
    }
    g_object_unref(layout);
}

static void on_vadjustment_changed(GtkAdjustment *adj, gpointer user_data) {
    (void)adj;
    RhEditor *self = user_data;
    gtk_widget_queue_draw(self->gutter);
}

static gboolean gutter_redraw_cb(gpointer data) {
    RhEditor *self = data;
    self->gutter_source = 0;
    if (self->gutter != NULL) {
        gtk_widget_queue_draw(self->gutter);
    }
    return G_SOURCE_REMOVE;
}

static void schedule_gutter_redraw(RhEditor *self) {
    if (self->gutter_source == 0) {
        self->gutter_source = g_idle_add(gutter_redraw_cb, self);
    }
}

/* ---- syntax highlighting --------------------------------------------- */

static void clear_syntax_tags(RhEditor *self) {
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    for (int kind = RH_TOKEN_KEYWORD; kind <= RH_TOKEN_IDENTIFIER; kind++) {
        char *name = g_strdup_printf("rh_tok_%s",
                                     rh_syntax_token_kind_name(kind));
        GtkTextTagTable *table = gtk_text_buffer_get_tag_table(self->buffer);
        GtkTextTag *tag = gtk_text_tag_table_lookup(table, name);
        if (tag != NULL) {
            gtk_text_buffer_remove_tag(self->buffer, tag, &start, &end);
        }
        g_free(name);
    }
}

static GtkTextTag *lookup_tag(RhEditor *self, const char *name) {
    return gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(self->buffer),
                                     name);
}

static void apply_syntax_highlighting(RhEditor *self) {
    clear_syntax_tags(self);
    if (!self->java_source) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    char *text = gtk_text_buffer_get_text(self->buffer, &start, &end, FALSE);
    gsize len = strlen(text);
    GArray *tokens = rh_syntax_java_scan(text, len);
    /* Convert byte offsets to GtkTextBuffer character offsets in one pass. */
    gsize char_pos = 0;
    const char *ptr = text;
    const char *limit = text + len;
    for (guint i = 0; i < tokens->len; i++) {
        RhToken *token = &g_array_index(tokens, RhToken, i);
        while (ptr < limit && (gsize)(ptr - text) < token->start) {
            ptr = g_utf8_next_char(ptr);
            char_pos++;
        }
        gsize start_char = char_pos;
        while (ptr < limit && (gsize)(ptr - text) < token->end) {
            ptr = g_utf8_next_char(ptr);
            char_pos++;
        }
        gsize end_char = char_pos;
        if (end_char <= start_char) {
            continue;
        }
        char tag_name[32];
        g_snprintf(tag_name, sizeof(tag_name), "rh_tok_%s",
                   rh_syntax_token_kind_name(token->kind));
        GtkTextTag *tag = lookup_tag(self, tag_name);
        if (tag == NULL) {
            continue;
        }
        GtkTextIter it_start;
        GtkTextIter it_end;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start,
                                           (int)start_char);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end,
                                           (int)end_char);
        gtk_text_buffer_apply_tag(self->buffer, tag, &it_start, &it_end);
    }
    g_array_unref(tokens);
    g_free(text);
}

static gboolean on_highlight_timeout(gpointer data) {
    RhEditor *self = data;
    self->highlight_source = 0;
    if (self->buffer != NULL) {
        apply_syntax_highlighting(self);
    }
    return G_SOURCE_REMOVE;
}

static void schedule_highlight(RhEditor *self) {
    if (self->highlight_source != 0) {
        g_source_remove(self->highlight_source);
    }
    self->highlight_source = g_timeout_add(HIGHLIGHT_DELAY_MS,
                                           on_highlight_timeout, self);
}

/* ---- current line / bracket highlight --------------------------------- */

static void update_current_line_tag(RhEditor *self) {
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    if (self->current_line_tag != NULL) {
        gtk_text_buffer_remove_tag(self->buffer, self->current_line_tag, &start,
                                   &end);
    }
    if (!self->highlight_current_line || self->current_line_tag == NULL) {
        return;
    }
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    GtkTextIter line_start = cursor;
    gtk_text_iter_set_line_offset(&line_start, 0);
    GtkTextIter line_end = line_start;
    if (!gtk_text_iter_ends_line(&line_end)) {
        gtk_text_iter_forward_to_line_end(&line_end);
    }
    gtk_text_buffer_apply_tag(self->buffer, self->current_line_tag, &line_start,
                              &line_end);
}

/* Find index of matching bracket in @text around @cursor_char, or -1. */
static int find_matching_bracket(const char *text, gsize len, gsize cursor_char) {
    if (len == 0) {
        return -1;
    }
    gsize pos = cursor_char;
    /* Prefer the character immediately before the cursor (common after typing
     * a closing bracket) and then the character at the cursor. */
    for (int offset = 0; offset < 2; offset++) {
        gsize idx = offset == 0 ? (pos > 0 ? pos - 1 : (gsize)-1)
                                : (pos < len ? pos : (gsize)-1);
        if (idx == (gsize)-1) {
            continue;
        }
        char c = text[idx];
        if (c != '(' && c != ')' && c != '[' && c != ']' && c != '{' &&
            c != '}') {
            continue;
        }
        char open = c;
        char close = c;
        int direction = 1;
        switch (c) {
        case '(': close = ')'; direction = 1; break;
        case ')': open = '('; direction = -1; break;
        case '[': close = ']'; direction = 1; break;
        case ']': open = '['; direction = -1; break;
        case '{': close = '}'; direction = 1; break;
        case '}': open = '{'; direction = -1; break;
        default: break;
        }
        int depth = 0;
        if (direction > 0) {
            for (gsize i = idx; i < len; i++) {
                if (text[i] == open) {
                    depth++;
                } else if (text[i] == close) {
                    depth--;
                    if (depth == 0) {
                        return (int)i;
                    }
                }
            }
        } else {
            for (gsize i = idx + 1; i > 0; i--) {
                gsize j = i - 1;
                if (text[j] == close) {
                    depth++;
                } else if (text[j] == open) {
                    depth--;
                    if (depth == 0) {
                        return (int)j;
                    }
                }
            }
        }
        return -1;
    }
    return -1;
}

static void update_bracket_highlight(RhEditor *self) {
    if (self->bracket_tag == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    gtk_text_buffer_remove_tag(self->buffer, self->bracket_tag, &start, &end);
    if (!self->bracket_matching) {
        return;
    }
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    int cursor_char = gtk_text_iter_get_offset(&cursor);
    char *full = gtk_text_buffer_get_text(self->buffer, &start, &end, FALSE);
    gsize text_len = strlen(full);
    gsize cursor_byte = 0;
    if (cursor_char > 0) {
        cursor_byte = (gsize)(g_utf8_offset_to_pointer(full, cursor_char) -
                              full);
    }
    int match_byte = find_matching_bracket(full, text_len, cursor_byte);
    if (match_byte < 0) {
        g_free(full);
        return;
    }
    int match_char = (int)g_utf8_pointer_to_offset(
        full, full + (gsize)match_byte);
    int first_char = -1;
    for (int delta = 0; delta < 2 && first_char < 0; delta++) {
        int candidate = cursor_char - (delta == 0 ? 1 : 0);
        if (candidate < 0 || candidate >= (int)g_utf8_strlen(full, -1)) {
            continue;
        }
        const char *p = g_utf8_offset_to_pointer(full, candidate);
        char c = *p;
        if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' ||
            c == '}') {
            first_char = candidate;
        }
    }
    if (first_char >= 0 && first_char != match_char) {
        GtkTextIter a;
        GtkTextIter b;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &a, first_char);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &b, first_char + 1);
        gtk_text_buffer_apply_tag(self->buffer, self->bracket_tag, &a, &b);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &a, match_char);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &b, match_char + 1);
        gtk_text_buffer_apply_tag(self->buffer, self->bracket_tag, &a, &b);
    }
    g_free(full);
}

void rh_editor_clear_semantic_spans(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    GtkTextTagTable *table = gtk_text_buffer_get_tag_table(self->buffer);
    for (size_t i = 0; i < G_N_ELEMENTS(SEMANTIC_TYPES); i++) {
        char *tag_name = g_strdup_printf("rh_sem_%s", SEMANTIC_TYPES[i]);
        GtkTextTag *tag = gtk_text_tag_table_lookup(table, tag_name);
        if (tag != NULL) {
            gtk_text_buffer_remove_tag(self->buffer, tag, &start, &end);
        }
        g_free(tag_name);
    }
}

void rh_editor_set_semantic_spans(RhEditor *self, const RhSemanticSpan *spans,
                                  guint n_spans) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    rh_editor_clear_semantic_spans(self);
    if (spans == NULL || n_spans == 0) {
        return;
    }
    int char_count = gtk_text_buffer_get_char_count(self->buffer);
    GtkTextTagTable *table = gtk_text_buffer_get_tag_table(self->buffer);
    for (guint i = 0; i < n_spans; i++) {
        int start = MAX(0, MIN(spans[i].start_char, char_count));
        int end = MAX(0, MIN(spans[i].end_char, char_count));
        if (end <= start || spans[i].type == NULL) {
            continue;
        }
        char *tag_name = g_strdup_printf("rh_sem_%s", spans[i].type);
        GtkTextTag *tag = gtk_text_tag_table_lookup(table, tag_name);
        g_free(tag_name);
        if (tag == NULL) {
            continue;
        }
        GtkTextIter it_start;
        GtkTextIter it_end;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start, start);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end, end);
        gtk_text_buffer_apply_tag(self->buffer, tag, &it_start, &it_end);
    }
}

static void clear_diag_tags(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    GtkTextTagTable *table = gtk_text_buffer_get_tag_table(self->buffer);
    static const char *const names[] = {"rh_diag_error", "rh_diag_warning",
                                        "rh_diag_info", "rh_diag_hint"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        GtkTextTag *tag = gtk_text_tag_table_lookup(table, names[i]);
        if (tag != NULL) {
            gtk_text_buffer_remove_tag(self->buffer, tag, &start, &end);
        }
    }
}

void rh_editor_clear_lsp_diagnostics(RhEditor *self) {
    clear_diag_tags(self);
}

void rh_editor_add_lsp_diagnostic(RhEditor *self, int start_char,
                                  int end_char, int severity,
                                  const char *message) {
    (void)message; /* reserved for future hover/popover detail */
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    int char_count = gtk_text_buffer_get_char_count(self->buffer);
    int start = MAX(0, MIN(start_char, char_count));
    int end = MAX(0, MIN(end_char, char_count));
    if (end < start) {
        int tmp = start;
        start = end;
        end = tmp;
    }
    if (end == start) {
        if (start >= char_count) {
            return;
        }
        end = start + 1;
    }
    const char *tag_name = "rh_diag_info";
    switch (severity) {
    case 1: tag_name = "rh_diag_error"; break;
    case 2: tag_name = "rh_diag_warning"; break;
    case 3: tag_name = "rh_diag_info"; break;
    case 4: tag_name = "rh_diag_hint"; break;
    default: break;
    }
    GtkTextTag *tag = gtk_text_tag_table_lookup(
        gtk_text_buffer_get_tag_table(self->buffer), tag_name);
    if (tag == NULL) {
        return;
    }
    GtkTextIter it_start;
    GtkTextIter it_end;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start, start);
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end, end);
    gtk_text_buffer_apply_tag(self->buffer, tag, &it_start, &it_end);
}

/* ---- buffer signal handlers ------------------------------------------ */

static void on_buffer_changed(GtkTextBuffer *buffer, gpointer user_data) {
    (void)buffer;
    RhEditor *self = user_data;
    if (self->loading) {
        return;
    }
    self->dirty = TRUE;
    rh_editor_clear_semantic_spans(self);
    schedule_highlight(self);
    schedule_gutter_redraw(self);
    update_current_line_tag(self);
    update_bracket_highlight(self);
    notify_changed(self);
}

static void on_mark_set(GtkTextBuffer *buffer, GtkTextIter *iter,
                        GtkTextMark *mark, gpointer user_data) {
    (void)iter;
    RhEditor *self = user_data;
    if (mark != gtk_text_buffer_get_insert(buffer)) {
        return;
    }
    update_current_line_tag(self);
    update_bracket_highlight(self);
    schedule_gutter_redraw(self);
    notify_cursor(self);
}

/* ---- key handling ---------------------------------------------------- */

static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    RhEditor *self = user_data;
    if (keyval == GDK_KEY_ISO_Left_Tab ||
        ((state & GDK_SHIFT_MASK) != 0 && keyval == GDK_KEY_Tab)) {
        rh_editor_indent_lines(self, TRUE);
        return TRUE;
    }
    if (keyval == GDK_KEY_Tab) {
        int start = 0;
        int end = 0;
        gboolean multiline = rh_editor_get_selection(self, &start, &end) &&
                             end > start;
        if (multiline) {
            rh_editor_indent_lines(self, FALSE);
            return TRUE;
        }
    }
    if (keyval == GDK_KEY_Tab && self->insert_spaces) {
        char spaces[32];
        int count = self->tab_width;
        if (count < 1) {
            count = 1;
        }
        if (count > (int)sizeof(spaces) - 1) {
            count = (int)sizeof(spaces) - 1;
        }
        for (int i = 0; i < count; i++) {
            spaces[i] = ' ';
        }
        spaces[count] = '\0';
        gtk_text_buffer_insert_at_cursor(self->buffer, spaces, count);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        if (!self->auto_indent) {
            return FALSE;
        }
        GtkTextIter cursor;
        gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                         gtk_text_buffer_get_insert(self->buffer));
        GtkTextIter line_start = cursor;
        gtk_text_iter_set_line_offset(&line_start, 0);
        char *line = gtk_text_buffer_get_text(self->buffer, &line_start,
                                              &cursor, FALSE);
        GString *indent = g_string_new(NULL);
        for (const char *p = line; *p == ' ' || *p == '\t'; p++) {
            g_string_append_c(indent, *p);
        }
        g_free(line);
        g_string_prepend_c(indent, '\n');
        gtk_text_buffer_begin_user_action(self->buffer);
        gtk_text_buffer_insert_at_cursor(self->buffer, indent->str,
                                         (int)indent->len);
        gtk_text_buffer_end_user_action(self->buffer);
        g_string_free(indent, TRUE);
        return TRUE;
    }
    return FALSE;
}

/* ---- construction / destruction -------------------------------------- */

static void create_syntax_tags(RhEditor *self) {
    const RhThemeColors *colors = rh_theme_colors();
    GtkTextTagTable *table = gtk_text_buffer_get_tag_table(self->buffer);
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_keyword", "foreground",
        colors->syntax_keyword, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_string", "foreground",
        colors->syntax_string, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_char", "foreground",
        colors->syntax_char, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_comment", "foreground",
        colors->syntax_comment, "style", PANGO_STYLE_ITALIC, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_number", "foreground",
        colors->syntax_number, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_annotation", "foreground",
        colors->syntax_annotation, NULL));
    gtk_text_tag_table_add(table, g_object_new(
        GTK_TYPE_TEXT_TAG, "name", "rh_tok_identifier", NULL));
    /* Created after regex tags so their foreground wins when jdtls supplies
     * semantic tokens. */
    for (size_t i = 0; i < G_N_ELEMENTS(SEMANTIC_TYPES); i++) {
        const char *color = semantic_color_for(SEMANTIC_TYPES[i]);
        if (color == NULL) {
            continue;
        }
        char *tag_name = g_strdup_printf("rh_sem_%s", SEMANTIC_TYPES[i]);
        gtk_text_tag_table_add(table, g_object_new(
            GTK_TYPE_TEXT_TAG, "name", tag_name, "foreground", color, NULL));
        g_free(tag_name);
    }
    add_diag_tag(table, "rh_diag_error", PANGO_UNDERLINE_ERROR, "#e05a5a");
    add_diag_tag(table, "rh_diag_warning", PANGO_UNDERLINE_ERROR, "#e0a53a");
    add_diag_tag(table, "rh_diag_info", PANGO_UNDERLINE_SINGLE, "#7b8794");
    add_diag_tag(table, "rh_diag_hint", PANGO_UNDERLINE_SINGLE, "#7f9b8c");
    self->current_line_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_current_line", "paragraph-background",
        colors->editor_current_line, NULL);
    self->bracket_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_bracket", "background", colors->editor_bracket_bg,
        "foreground", colors->editor_bracket_fg, NULL);
}

static void on_root_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhEditor *self = user_data;
    if (self->highlight_source != 0) {
        g_source_remove(self->highlight_source);
        self->highlight_source = 0;
    }
    if (self->gutter_source != 0) {
        g_source_remove(self->gutter_source);
        self->gutter_source = 0;
    }
}

RhEditor *rh_editor_new(const RhSettings *settings) {
    RhEditor *self = g_new0(RhEditor, 1);
    self->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(self->root, "rh-editor");

    self->gutter = gtk_drawing_area_new();
    gtk_widget_set_size_request(self->gutter, GUTTER_MIN_WIDTH, -1);
    gtk_widget_add_css_class(self->gutter, "rh-gutter");
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(self->gutter),
                                   draw_line_numbers, self, NULL);

    self->scrolled = gtk_scrolled_window_new();
    gtk_widget_set_hexpand(self->scrolled, TRUE);
    gtk_widget_set_vexpand(self->scrolled, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(self->scrolled),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

    self->text_view = gtk_text_view_new();
    gtk_widget_add_css_class(self->text_view, "rh-editor-view");
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(self->text_view), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(self->text_view), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(self->text_view), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(self->text_view), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(self->text_view), 6);
    gtk_text_view_set_pixels_inside_wrap(GTK_TEXT_VIEW(self->text_view), 2);
    self->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(self->text_view));
    gtk_text_buffer_set_enable_undo(self->buffer, TRUE);
    create_syntax_tags(self);

    g_signal_connect(self->buffer, "changed", G_CALLBACK(on_buffer_changed), self);
    g_signal_connect(self->buffer, "mark-set", G_CALLBACK(on_mark_set), self);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
    gtk_widget_add_controller(self->text_view, keys);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->scrolled),
                                  self->text_view);
    gtk_box_append(GTK_BOX(self->root), self->gutter);
    gtk_box_append(GTK_BOX(self->root), self->scrolled);

    GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scrolled));
    g_signal_connect(vadj, "value-changed", G_CALLBACK(on_vadjustment_changed),
                     self);

    g_signal_connect(self->root, "destroy", G_CALLBACK(on_root_destroy), self);
    if (settings != NULL) {
        rh_editor_apply_settings(self, settings);
    } else {
        self->tab_width = 4;
        self->insert_spaces = TRUE;
        self->show_line_numbers = TRUE;
        self->highlight_current_line = TRUE;
        self->word_wrap = FALSE;
        self->auto_indent = TRUE;
        self->bracket_matching = TRUE;
    }
    return self;
}

void rh_editor_free(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    if (self->highlight_source != 0) {
        g_source_remove(self->highlight_source);
    }
    if (self->gutter_source != 0) {
        g_source_remove(self->gutter_source);
    }
    g_free(self->path);
    g_free(self);
}

GtkWidget *rh_editor_get_widget(RhEditor *self) {
    return self->root;
}

void rh_editor_set_changed_callback(RhEditor *self, RhEditorChangedFunc cb,
                                    gpointer user_data) {
    self->changed_cb = cb;
    self->changed_user_data = user_data;
}

void rh_editor_set_cursor_callback(RhEditor *self, RhEditorCursorFunc cb,
                                   gpointer user_data) {
    self->cursor_cb = cb;
    self->cursor_user_data = user_data;
}

void rh_editor_apply_settings(RhEditor *self, const RhSettings *settings) {
    if (self == NULL || settings == NULL) {
        return;
    }
    self->tab_width = rh_settings_get_tab_width(settings);
    self->insert_spaces = rh_settings_get_insert_spaces(settings);
    self->show_line_numbers = rh_settings_get_show_line_numbers(settings);
    self->highlight_current_line =
        rh_settings_get_highlight_current_line(settings);
    self->word_wrap = rh_settings_get_word_wrap(settings);
    self->auto_indent = rh_settings_get_auto_indent(settings);
    self->bracket_matching = rh_settings_get_bracket_matching(settings);

    gtk_text_view_set_wrap_mode(
        GTK_TEXT_VIEW(self->text_view),
        self->word_wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
    gtk_widget_set_visible(self->gutter, self->show_line_numbers);
    PangoTabArray *tabs = pango_tab_array_new_with_positions(
        1, TRUE, PANGO_TAB_LEFT, self->tab_width * 9);
    gtk_text_view_set_tabs(GTK_TEXT_VIEW(self->text_view), tabs);
    pango_tab_array_free(tabs);
    update_current_line_tag(self);
    update_bracket_highlight(self);
    gtk_widget_queue_draw(self->gutter);
}

gboolean rh_editor_load_file(RhEditor *self, const char *path, GError **error) {
    g_return_val_if_fail(self != NULL, FALSE);
    g_return_val_if_fail(path != NULL, FALSE);
    char *content = NULL;
    gsize len = 0;
    if (!rh_read_file(path, &content, &len, error)) {
        return FALSE;
    }
    if (rh_file_looks_binary(content, len)) {
        g_free(content);
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "File appears to be binary: %s", path);
        return FALSE;
    }
    if (!g_utf8_validate(content, (gssize)len, NULL)) {
        g_free(content);
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "File is not valid UTF-8: %s", path);
        return FALSE;
    }
    self->loading = TRUE;
    gtk_text_buffer_set_text(self->buffer, content, (int)len);
    self->loading = FALSE;
    g_free(content);
    rh_editor_set_path(self, path);
    self->java_source = is_java_path(path);
    self->dirty = FALSE;
    rh_editor_clear_semantic_spans(self);
    clear_diag_tags(self);
    update_current_line_tag(self);
    update_bracket_highlight(self);
    schedule_highlight(self);
    schedule_gutter_redraw(self);
    notify_changed(self);
    return TRUE;
}

gboolean rh_editor_save(RhEditor *self, GError **error) {
    g_return_val_if_fail(self != NULL, FALSE);
    if (self->path == NULL || self->path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Document has no file path");
        return FALSE;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    char *text = gtk_text_buffer_get_text(self->buffer, &start, &end, FALSE);
    gsize len = strlen(text);
    gboolean ok = rh_write_file_atomic(self->path, text, len, error);
    g_free(text);
    if (ok) {
        self->dirty = FALSE;
        notify_changed(self);
    }
    return ok;
}

const char *rh_editor_get_path(const RhEditor *self) {
    return self->path;
}

void rh_editor_set_path(RhEditor *self, const char *path) {
    g_free(self->path);
    self->path = g_strdup(path);
    self->java_source = is_java_path(path);
    if (self->buffer != NULL) {
        schedule_highlight(self);
    }
}

const char *rh_editor_get_title(const RhEditor *self) {
    if (self->path == NULL || self->path[0] == '\0') {
        return "Untitled";
    }
    const char *base = rh_path_basename(self->path);
    return base[0] != '\0' ? base : self->path;
}

gboolean rh_editor_is_dirty(const RhEditor *self) {
    return self->dirty;
}

void rh_editor_mark_clean(RhEditor *self) {
    self->dirty = FALSE;
    notify_changed(self);
}

void rh_editor_undo(RhEditor *self) {
    if (self != NULL && self->buffer != NULL) {
        gtk_text_buffer_undo(self->buffer);
    }
}

void rh_editor_redo(RhEditor *self) {
    if (self != NULL && self->buffer != NULL) {
        gtk_text_buffer_redo(self->buffer);
    }
}

void rh_editor_focus(RhEditor *self) {
    if (self != NULL && self->text_view != NULL) {
        gtk_widget_grab_focus(self->text_view);
    }
}

void rh_editor_get_cursor(const RhEditor *self, int *line, int *column) {
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    if (line != NULL) {
        *line = gtk_text_iter_get_line(&cursor) + 1;
    }
    if (column != NULL) {
        *column = gtk_text_iter_get_line_offset(&cursor) + 1;
    }
}

int rh_editor_offset_from_lsp(const RhEditor *self, int line, int character) {
    if (self == NULL || self->buffer == NULL || line < 0) {
        return -1;
    }
    int line_count = gtk_text_buffer_get_line_count(self->buffer);
    if (line >= line_count) {
        return -1;
    }
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_line(self->buffer, &iter, line);
    int base = gtk_text_iter_get_offset(&iter);
    GtkTextIter line_end = iter;
    if (!gtk_text_iter_ends_line(&line_end)) {
        gtk_text_iter_forward_to_line_end(&line_end);
    }
    char *text = gtk_text_buffer_get_text(self->buffer, &iter, &line_end, FALSE);
    gsize bytes = strlen(text);
    gsize units = character < 0 ? 0 : (gsize)character;
    gsize byte_off = rh_utf8_bytes_for_utf16_prefix(text, bytes, units);
    glong chars = g_utf8_pointer_to_offset(text, text + byte_off);
    g_free(text);
    return base + (int)chars;
}

void rh_editor_lsp_from_offset(const RhEditor *self, int offset, int *line,
                               int *character) {
    if (line != NULL) {
        *line = 0;
    }
    if (character != NULL) {
        *character = 0;
    }
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    int char_count = gtk_text_buffer_get_char_count(self->buffer);
    offset = MAX(0, MIN(offset, char_count));
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &iter, offset);
    int line_no = gtk_text_iter_get_line(&iter);
    GtkTextIter line_start = iter;
    gtk_text_iter_set_line_offset(&line_start, 0);
    int col_chars = offset - gtk_text_iter_get_offset(&line_start);
    GtkTextIter line_end = line_start;
    if (!gtk_text_iter_ends_line(&line_end)) {
        gtk_text_iter_forward_to_line_end(&line_end);
    }
    char *text = gtk_text_buffer_get_text(self->buffer, &line_start, &line_end,
                                          FALSE);
    glong len_chars = g_utf8_strlen(text, -1);
    if (col_chars > len_chars) {
        col_chars = (int)len_chars;
    }
    const char *ptr = g_utf8_offset_to_pointer(text, col_chars);
    gsize byte_len = (gsize)(ptr - text);
    int units = (int)rh_utf16_units_for_utf8_prefix(text, byte_len);
    g_free(text);
    if (line != NULL) {
        *line = line_no;
    }
    if (character != NULL) {
        *character = units;
    }
}

char *rh_editor_get_text(const RhEditor *self, gsize *out_len) {
    if (self == NULL || self->buffer == NULL) {
        if (out_len != NULL) {
            *out_len = 0;
        }
        return g_strdup("");
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    char *text = gtk_text_buffer_get_text(self->buffer, &start, &end, FALSE);
    if (out_len != NULL) {
        *out_len = strlen(text);
    }
    return text;
}

int rh_editor_get_cursor_offset(const RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return 0;
    }
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    return gtk_text_iter_get_offset(&cursor);
}

void rh_editor_set_cursor_offset(RhEditor *self, int offset) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    int char_count = gtk_text_buffer_get_char_count(self->buffer);
    offset = MAX(0, MIN(offset, char_count));
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &iter, offset);
    gtk_text_buffer_place_cursor(self->buffer, &iter);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(self->text_view), &iter, 0.15,
                                 FALSE, 0.0, 0.0);
}

gboolean rh_editor_get_selection(const RhEditor *self, int *start_char,
                                 int *end_char) {
    if (self == NULL || self->buffer == NULL) {
        return FALSE;
    }
    GtkTextIter start;
    GtkTextIter end;
    if (!gtk_text_buffer_get_selection_bounds(self->buffer, &start, &end)) {
        return FALSE;
    }
    gtk_text_iter_order(&start, &end);
    if (start_char != NULL) {
        *start_char = gtk_text_iter_get_offset(&start);
    }
    if (end_char != NULL) {
        *end_char = gtk_text_iter_get_offset(&end);
    }
    return TRUE;
}

gboolean rh_editor_replace_range(RhEditor *self, int start_char, int end_char,
                                 const char *text) {
    if (self == NULL || self->buffer == NULL || text == NULL) {
        return FALSE;
    }
    int char_count = gtk_text_buffer_get_char_count(self->buffer);
    int start = MAX(0, MIN(start_char, char_count));
    int end = MAX(0, MIN(end_char, char_count));
    if (end < start) {
        int tmp = start;
        start = end;
        end = tmp;
    }
    if (start == end && text[0] == '\0') {
        return TRUE;
    }
    gtk_text_buffer_begin_user_action(self->buffer);
    if (end > start) {
        GtkTextIter it_start;
        GtkTextIter it_end;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start, start);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end, end);
        gtk_text_buffer_delete(self->buffer, &it_start, &it_end);
    }
    if (text[0] != '\0') {
        GtkTextIter where;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &where, start);
        gtk_text_buffer_insert(self->buffer, &where, text, -1);
    }
    gtk_text_buffer_end_user_action(self->buffer);
    return TRUE;
}

void rh_editor_show_popup(RhEditor *self, const char *text) {
    if (self == NULL || self->text_view == NULL || text == NULL) {
        return;
    }
    if (self->popup == NULL) {
        self->popup = gtk_popover_new();
        gtk_widget_add_css_class(self->popup, "rh-hover");
        GtkWidget *label = gtk_label_new("");
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 80);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_margin_top(label, 8);
        gtk_widget_set_margin_bottom(label, 8);
        gtk_widget_set_margin_start(label, 10);
        gtk_widget_set_margin_end(label, 10);
        gtk_popover_set_child(GTK_POPOVER(self->popup), label);
        gtk_widget_set_parent(self->popup, self->text_view);
    }
    GtkWidget *label = gtk_popover_get_child(GTK_POPOVER(self->popup));
    gtk_label_set_text(GTK_LABEL(label), text);
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    GdkRectangle rect;
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(self->text_view), &cursor,
                                    &rect);
    int wx = 0;
    int wy = 0;
    gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(self->text_view),
                                          GTK_TEXT_WINDOW_WIDGET, rect.x,
                                          rect.y, &wx, &wy);
    rect.x = wx;
    rect.y = wy;
    if (rect.height < 18) {
        rect.height = 18;
    }
    gtk_popover_set_pointing_to(GTK_POPOVER(self->popup), &rect);
    gtk_popover_popup(GTK_POPOVER(self->popup));
}

gboolean rh_editor_select_range(RhEditor *self, int start_char, int end_char) {
    if (self == NULL || self->buffer == NULL) {
        return FALSE;
    }
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int start = MAX(0, MIN(start_char, count));
    int end = MAX(0, MIN(end_char, count));
    if (end < start) {
        int tmp = start;
        start = end;
        end = tmp;
    }
    GtkTextIter it_start;
    GtkTextIter it_end;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start, start);
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end, end);
    gtk_text_buffer_select_range(self->buffer, &it_start, &it_end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(self->text_view), &it_start,
                                 0.15, FALSE, 0.0, 0.0);
    return TRUE;
}

int rh_editor_get_line_count(const RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return 0;
    }
    return gtk_text_buffer_get_line_count(self->buffer);
}

char *rh_editor_get_selection_text(const RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return g_strdup("");
    }
    GtkTextIter start;
    GtkTextIter end;
    if (!gtk_text_buffer_get_selection_bounds(self->buffer, &start, &end)) {
        return g_strdup("");
    }
    gtk_text_iter_order(&start, &end);
    return gtk_text_buffer_get_text(self->buffer, &start, &end, FALSE);
}

/* ---- line editing actions -------------------------------------------- */

static void apply_text_edit(RhEditor *self, RhTextEditResult result) {
    char *old = rh_editor_get_text(self, NULL);
    if (strcmp(old, result.text) != 0) {
        int old_chars = (int)g_utf8_strlen(old, -1);
        rh_editor_replace_range(self, 0, old_chars, result.text);
        rh_editor_select_range(self, result.sel_start, result.sel_end);
    } else {
        rh_editor_select_range(self, result.sel_start, result.sel_end);
    }
    g_free(old);
    g_free(result.text);
}

static void current_text_and_selection(RhEditor *self, char **text,
                                       int *sel_start, int *sel_end) {
    *text = rh_editor_get_text(self, NULL);
    if (!rh_editor_get_selection(self, sel_start, sel_end)) {
        int cursor = rh_editor_get_cursor_offset(self);
        *sel_start = cursor;
        *sel_end = cursor;
    }
}

void rh_editor_toggle_comment(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    char *text = NULL;
    int start = 0;
    int end = 0;
    current_text_and_selection(self, &text, &start, &end);
    const char *prefix = self->java_source ? "//" : "#";
    RhTextEditResult result = rh_text_toggle_comment(text, start, end, prefix);
    g_free(text);
    apply_text_edit(self, result);
}

void rh_editor_duplicate(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    char *text = NULL;
    int start = 0;
    int end = 0;
    current_text_and_selection(self, &text, &start, &end);
    RhTextEditResult result = rh_text_duplicate_lines(text, start, end);
    g_free(text);
    apply_text_edit(self, result);
}

void rh_editor_move_lines(RhEditor *self, int direction) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    char *text = NULL;
    int start = 0;
    int end = 0;
    current_text_and_selection(self, &text, &start, &end);
    RhTextEditResult result = rh_text_move_lines(text, start, end, direction);
    g_free(text);
    apply_text_edit(self, result);
}

void rh_editor_indent_lines(RhEditor *self, gboolean outdent) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    char *text = NULL;
    int start = 0;
    int end = 0;
    current_text_and_selection(self, &text, &start, &end);
    char *indent = NULL;
    if (self->insert_spaces) {
        int width = self->tab_width > 0 ? self->tab_width : 1;
        indent = g_strnfill((gsize)width, ' ');
    } else {
        indent = g_strdup("\t");
    }
    RhTextEditResult result = rh_text_indent_lines(text, start, end, indent,
                                                   outdent);
    g_free(indent);
    g_free(text);
    apply_text_edit(self, result);
}
