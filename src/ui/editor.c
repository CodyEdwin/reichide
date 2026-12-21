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

#include "reichide/core/fuzzy.h"
#include "reichide/core/javasource.h"
#include "reichide/core/markdown.h"
#include "reichide/core/multicursor.h"
#include "reichide/core/syntax.h"
#include "reichide/core/textedit.h"
#include "reichide/core/textpos.h"
#include "reichide/core/util.h"
#include "reichide/ui/theme.h"

#define GUTTER_PADDING 10
#define GUTTER_MIN_WIDTH 48
#define HIGHLIGHT_DELAY_MS 70
#define HOVER_DELAY_MS 450

typedef struct {
    char *label;
    char *detail;
    char *filter_text;
    char *folded_filter;
    char *commit_chars;
    gboolean deprecated;
    int source_index;
} CompletionEntry;

typedef struct {
    int start_char;
    int end_char;
    int severity;
    int tags;
} DiagMark;

typedef struct {
    int char_offset;
    int index;
    char *label;
    GtkWidget *widget;
} OverlayEntry;

typedef struct {
    GtkTextMark *start;
    GtkTextMark *end;
} SnippetStopMark;

struct _RhEditor {
    GtkWidget *root;
    GtkWidget *popup_host; /* borrowed window-level overlay, may be NULL */
    GtkWidget *breadcrumb;
    GtkWidget *gutter;
    GtkWidget *scrolled;
    GtkWidget *text_view;
    GtkTextBuffer *buffer;
    GtkTextTag *current_line_tag;
    GtkTextTag *bracket_tag;
    GtkTextTag *occurrence_tag;
    GtkTextTag *hover_range_tag;
    GtkTextTag *fold_tag;
    GtkTextTag *unnecessary_tag;
    GtkTextTag *deprecated_tag;
    char *path;
    gboolean dirty;
    gboolean loading;
    gboolean java_source;
    guint highlight_source;
    guint gutter_source;
    GtkWidget *popup;
    GtkWidget *hover_links;
    guint hover_hide_source;
    GtkWidget *signature_popup;
    GtkWidget *signature_label;
    char *signature_text;
    gboolean programmatic;

    /* active snippet template tabstops */
    GPtrArray *snippet_stops; /* SnippetStopMark* */
    GtkTextMark *snippet_exit_mark;
    int snippet_current_stop;
    gboolean snippet_active;

    /* inline completion popup */
    GtkWidget *completion_popup;
    GtkWidget *completion_scroll;
    GtkWidget *completion_detail;
    GtkWidget *completion_list;
    int completion_popup_height;
    int completion_popup_width;
    GPtrArray *completion_entries; /* CompletionEntry* */
    GPtrArray *completion_rows;    /* GtkListBoxRow*, aligned with entries */
    int completion_selected;
    gboolean completion_showing;
    RhEditorCompletionAcceptFunc completion_accept_cb;
    gpointer completion_user_data;
    RhEditorCompletionSelectFunc completion_select_cb;
    gpointer completion_select_data;

    /* mouse hover dwell */
    guint hover_timer;
    int hover_target_offset;
    RhEditorHoverFunc hover_cb;
    gpointer hover_user_data;
    RhEditorHoverActionFunc hover_action_cb;
    gpointer hover_action_data;
    RhEditorCtrlClickFunc ctrl_click_cb;
    gpointer ctrl_click_data;
    int hover_anchor_offset;

    /* visual LSP overlays and gutter state */
    GPtrArray *inlay_hints; /* OverlayEntry* */
    GPtrArray *code_lenses; /* OverlayEntry* */
    RhEditorLensActivateFunc lens_activate_cb;
    gpointer lens_activate_data;
    GArray *fold_ranges; /* RhEditorFoldRange */
    GPtrArray *diag_marks; /* DiagMark* */
    GArray *breakpoint_lines; /* int 0-based lines */
    GArray *extra_cursors; /* int char offsets */
    GPtrArray *extra_cursor_widgets; /* GtkWidget* aligned with extra_cursors */
    gboolean multi_cursor_applying;
    gboolean breadcrumbs_enabled;

    /* copied preferences */
    int tab_width;
    gboolean insert_spaces;
    gboolean show_line_numbers;
    gboolean highlight_current_line;
    gboolean word_wrap;
    gboolean auto_indent;
    gboolean bracket_matching;
    int hover_delay_ms;

    RhEditorChangedFunc changed_cb;
    gpointer changed_user_data;
    RhEditorEditFunc edit_cb;
    gpointer edit_user_data;
    RhEditorCursorFunc cursor_cb;
    gpointer cursor_user_data;
};

static void update_breadcrumb(RhEditor *self);
static void reposition_overlays(RhEditor *self);
static void reset_folds_on_edit(RhEditor *self);
static void apply_fold_tags(RhEditor *self);
static void clear_fold_tags(RhEditor *self);
static int fold_range_index_at_line(RhEditor *self, int line0);
static gboolean signature_cycle(RhEditor *self, int delta);
static void clear_extra_cursors(RhEditor *self);
static void refresh_extra_cursor_overlays(RhEditor *self);
static void reposition_extra_cursor_overlays(RhEditor *self);
static gboolean multi_cursor_key(RhEditor *self, guint keyval,
                                 GdkModifierType state);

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

static gboolean diag_mark_on_line(RhEditor *self, int line, int severity) {
    if (self->diag_marks == NULL) {
        return FALSE;
    }
    for (guint i = 0; i < self->diag_marks->len; i++) {
        DiagMark *mark = g_ptr_array_index(self->diag_marks, i);
        if (mark->severity != severity) {
            continue;
        }
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &iter,
                                           mark->start_char);
        if (gtk_text_iter_get_line(&iter) == line) {
            return TRUE;
        }
    }
    return FALSE;
}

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
        /* Diagnostic marker rail on the far left of the gutter. */
        static const struct {
            int severity;
            const char *color;
        } rail_colors[] = {
            {1, "#e05a5a"}, {2, "#e0a53a"}, {3, "#6fa8ff"}, {4, "#7b8794"},
        };
        for (size_t r = 0; r < G_N_ELEMENTS(rail_colors); r++) {
            if (diag_mark_on_line(self, line, rail_colors[r].severity)) {
                GdkRGBA rail;
                gdk_rgba_parse(&rail, rail_colors[r].color);
                gdk_cairo_set_source_rgba(cr, &rail);
                double bar_h = MAX(6.0, MIN((double)loc.height, 14.0));
                double bar_y = y + (MAX(0, loc.height - bar_h) / 2.0);
                cairo_rectangle(cr, 2.0, bar_y, 4.0, bar_h);
                cairo_fill(cr);
                break;
            }
        }
        /* Debug breakpoint dot. */
        if (self->breakpoint_lines != NULL) {
            for (guint bi = 0; bi < self->breakpoint_lines->len; bi++) {
                int bp_line = g_array_index(self->breakpoint_lines, int, bi);
                if (bp_line == line) {
                    GdkRGBA dot;
                    gdk_rgba_parse(&dot, "#e05a5a");
                    gdk_cairo_set_source_rgba(cr, &dot);
                    cairo_arc(cr, 7.0, y + loc.height / 2.0, 3.5, 0,
                              2 * G_PI);
                    cairo_fill(cr);
                    break;
                }
            }
        }
        /* Fold marker for a folding range starting on this line. */
        if (self->fold_ranges != NULL) {
            for (guint fi = 0; fi < self->fold_ranges->len; fi++) {
                RhEditorFoldRange *fr = &g_array_index(
                    self->fold_ranges, RhEditorFoldRange, fi);
                if (fr->start_line != line || fr->end_line <= fr->start_line) {
                    continue;
                }
                if (line != cursor_line) {
                    gdk_cairo_set_source_rgba(cr, &normal);
                } else {
                    gdk_cairo_set_source_rgba(cr, &active);
                }
                double cy = y + loc.height / 2.0;
                cairo_move_to(cr, 8.0, cy - 3.0);
                if (fr->folded) {
                    cairo_line_to(cr, 13.0, cy);
                    cairo_line_to(cr, 8.0, cy + 3.0);
                } else {
                    cairo_line_to(cr, 13.0, cy - 3.0);
                    cairo_line_to(cr, 8.0, cy + 3.0);
                }
                cairo_close_path(cr);
                cairo_fill(cr);
                break;
            }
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

static void on_gutter_clicked(GtkGestureClick *gesture, int n_press,
                              double x, double y, gpointer user_data) {
    (void)gesture;
    (void)n_press;
    (void)x;
    RhEditor *self = user_data;
    if (self == NULL || self->buffer == NULL || self->fold_ranges == NULL) {
        return;
    }
    GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->scrolled));
    double scroll_y = gtk_adjustment_get_value(vadj);
    GtkTextIter iter;
    int line_top = 0;
    gtk_text_view_get_line_at_y(GTK_TEXT_VIEW(self->text_view), &iter,
                                (int)(y + scroll_y), &line_top);
    rh_editor_fold_at_line(self, gtk_text_iter_get_line(&iter));
}

static void on_vadjustment_changed(GtkAdjustment *adj, gpointer user_data) {
    (void)adj;
    RhEditor *self = user_data;
    gtk_widget_queue_draw(self->gutter);
    reposition_overlays(self);
    reposition_extra_cursor_overlays(self);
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

gboolean rh_editor_go_to_matching_bracket(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return FALSE;
    }
    int cursor_char = rh_editor_get_cursor_offset(self);
    char *full = rh_editor_get_text(self, NULL);
    if (full == NULL) {
        return FALSE;
    }
    gsize text_len = strlen(full);
    gsize cursor_byte = 0;
    if (cursor_char > 0) {
        cursor_byte = (gsize)(g_utf8_offset_to_pointer(full, cursor_char) -
                              full);
    }
    int match_byte = find_matching_bracket(full, text_len, cursor_byte);
    if (match_byte < 0) {
        g_free(full);
        return FALSE;
    }
    int match_char = (int)g_utf8_pointer_to_offset(full, full + (gsize)match_byte);
    g_free(full);
    rh_editor_select_range(self, match_char, match_char);
    return TRUE;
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
                                        "rh_diag_info", "rh_diag_hint",
                                        "rh_unnecessary", "rh_deprecated"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        GtkTextTag *tag = gtk_text_tag_table_lookup(table, names[i]);
        if (tag != NULL) {
            gtk_text_buffer_remove_tag(self->buffer, tag, &start, &end);
        }
    }
    if (self->diag_marks != NULL) {
        g_ptr_array_set_size(self->diag_marks, 0);
    }
}

void rh_editor_clear_lsp_diagnostics(RhEditor *self) {
    clear_diag_tags(self);
}

void rh_editor_clear_highlight_spans(RhEditor *self) {
    if (self == NULL || self->buffer == NULL || self->occurrence_tag == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    gtk_text_buffer_remove_tag(self->buffer, self->occurrence_tag,
                               &start, &end);
}

void rh_editor_set_highlight_spans(RhEditor *self,
                                   const RhEditorHighlightSpan *spans,
                                   guint n_spans) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    rh_editor_clear_highlight_spans(self);
    if (spans == NULL || self->occurrence_tag == NULL) {
        return;
    }
    int count = gtk_text_buffer_get_char_count(self->buffer);
    for (guint i = 0; i < n_spans; i++) {
        int start = MAX(0, MIN(spans[i].start_char, count));
        int end = MAX(0, MIN(spans[i].end_char, count));
        if (end <= start) {
            continue;
        }
        GtkTextIter a;
        GtkTextIter b;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &a, start);
        gtk_text_buffer_get_iter_at_offset(self->buffer, &b, end);
        gtk_text_buffer_apply_tag(self->buffer, self->occurrence_tag, &a, &b);
    }
}

void rh_editor_add_lsp_diagnostic_tagged(RhEditor *self, int start_char,
                                         int end_char, int severity,
                                         int tags, const char *message) {
    (void)message;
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
    GtkTextIter it_start;
    GtkTextIter it_end;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_start, start);
    gtk_text_buffer_get_iter_at_offset(self->buffer, &it_end, end);
    if (tag != NULL) {
        gtk_text_buffer_apply_tag(self->buffer, tag, &it_start, &it_end);
    }
    if ((tags & 1) != 0 && self->unnecessary_tag != NULL) {
        gtk_text_buffer_apply_tag(self->buffer, self->unnecessary_tag,
                                  &it_start, &it_end);
    }
    if ((tags & 2) != 0 && self->deprecated_tag != NULL) {
        gtk_text_buffer_apply_tag(self->buffer, self->deprecated_tag,
                                  &it_start, &it_end);
    }
    if (self->diag_marks == NULL) {
        self->diag_marks = g_ptr_array_new_with_free_func(g_free);
    }
    DiagMark *mark = g_new0(DiagMark, 1);
    mark->start_char = start;
    mark->end_char = end;
    mark->severity = severity;
    mark->tags = tags;
    g_ptr_array_add(self->diag_marks, mark);
    schedule_gutter_redraw(self);
}

void rh_editor_add_lsp_diagnostic(RhEditor *self, int start_char,
                                  int end_char, int severity,
                                  const char *message) {
    rh_editor_add_lsp_diagnostic_tagged(self, start_char, end_char, severity,
                                        0, message);
}

/* ---- hover popup and inline completion popup ------------------------- */
static void completion_update_position(RhEditor *self);

static gboolean is_ident_gunichar(gunichar ch) {
    return g_unichar_isalnum(ch) || ch == '_' || ch == '$';
}

static gboolean char_before_cursor(RhEditor *self, int cursor,
                                   gunichar *out) {
    char *text = rh_editor_get_text(self, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int count = (int)g_utf8_strlen(text, -1);
    if (cursor < 0) {
        cursor = 0;
    }
    if (cursor > count) {
        cursor = count;
    }
    if (cursor == 0) {
        g_free(text);
        return FALSE;
    }
    const char *p = g_utf8_offset_to_pointer(text, cursor - 1);
    gunichar ch = g_utf8_get_char(p);
    g_free(text);
    if (out != NULL) {
        *out = ch;
    }
    return TRUE;
}

static gboolean char_at_cursor(RhEditor *self, int cursor, gunichar *out) {
    char *text = rh_editor_get_text(self, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int count = (int)g_utf8_strlen(text, -1);
    if (cursor < 0) {
        cursor = 0;
    }
    if (cursor >= count) {
        g_free(text);
        return FALSE;
    }
    const char *p = g_utf8_offset_to_pointer(text, cursor);
    gunichar ch = g_utf8_get_char(p);
    g_free(text);
    if (out != NULL) {
        *out = ch;
    }
    return TRUE;
}

static char *completion_prefix(RhEditor *self, int cursor) {
    char *text = rh_editor_get_text(self, NULL);
    if (text == NULL) {
        return g_strdup("");
    }
    int count = (int)g_utf8_strlen(text, -1);
    if (cursor < 0) {
        cursor = 0;
    }
    if (cursor > count) {
        cursor = count;
    }
    const char *end = g_utf8_offset_to_pointer(text, cursor);
    const char *start = end;
    while (start > text) {
        const char *prev = g_utf8_find_prev_char(text, start);
        if (prev == NULL) {
            break;
        }
        gunichar ch = g_utf8_get_char(prev);
        if (!is_ident_gunichar(ch)) {
            break;
        }
        start = prev;
    }
    char *prefix = g_strndup(start, (gsize)(end - start));
    g_free(text);
    return prefix;
}

static gboolean editor_after_new_keyword(RhEditor *self) {
    char *text = rh_editor_get_text(self, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int cursor = rh_editor_get_cursor_offset(self);
    int count = (int)g_utf8_strlen(text, -1);
    cursor = MAX(0, MIN(cursor, count));
    const char *end = g_utf8_offset_to_pointer(text, cursor);
    gboolean after = FALSE;
    if (end - text >= 4 && strncmp(end - 4, "new ", 4) == 0) {
        after = TRUE;
    }
    g_free(text);
    return after;
}

static gboolean completion_context_valid(RhEditor *self) {
    int cursor = rh_editor_get_cursor_offset(self);
    gunichar prev = 0;
    if (!char_before_cursor(self, cursor, &prev)) {
        return FALSE;
    }
    if (prev == ' ') {
        return editor_after_new_keyword(self);
    }
    return prev == '.' || is_ident_gunichar(prev);
}

static void completion_entry_free(gpointer data) {
    CompletionEntry *e = data;
    if (e == NULL) {
        return;
    }
    g_free(e->label);
    g_free(e->detail);
    g_free(e->filter_text);
    g_free(e->folded_filter);
    g_free(e->commit_chars);
    g_free(e);
}

static void overlay_entry_free(gpointer data) {
    OverlayEntry *e = data;
    if (e == NULL) {
        return;
    }
    g_free(e->label);
    g_free(e);
}

static void completion_clear_data(RhEditor *self) {
    if (self->completion_list != NULL) {
        gtk_list_box_remove_all(GTK_LIST_BOX(self->completion_list));
    }
    if (self->completion_detail != NULL) {
        gtk_label_set_markup(GTK_LABEL(self->completion_detail), "");
        gtk_widget_set_visible(self->completion_detail, FALSE);
    }
    if (self->completion_entries != NULL) {
        g_ptr_array_unref(self->completion_entries);
        self->completion_entries = NULL;
    }
    if (self->completion_rows != NULL) {
        g_ptr_array_unref(self->completion_rows);
        self->completion_rows = NULL;
    }
    self->completion_selected = -1;
}

static void completion_scroll_selected(RhEditor *self) {
    if (self == NULL || self->completion_scroll == NULL ||
        self->completion_list == NULL || self->completion_rows == NULL ||
        self->completion_selected < 0 ||
        (guint)self->completion_selected >= self->completion_rows->len) {
        return;
    }
    GtkWidget *row = g_ptr_array_index(self->completion_rows,
                                       (guint)self->completion_selected);
    if (row == NULL || !gtk_widget_get_visible(row)) {
        return;
    }
    graphene_rect_t bounds;
    if (!gtk_widget_compute_bounds(row, self->completion_list, &bounds)) {
        return;
    }
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(self->completion_scroll));
    if (adj == NULL) {
        return;
    }
    double value = gtk_adjustment_get_value(adj);
    double page = gtk_adjustment_get_page_size(adj);
    double upper = gtk_adjustment_get_upper(adj);
    double top = bounds.origin.y;
    double bottom = top + bounds.size.height;
    if (top < value) {
        gtk_adjustment_set_value(adj, top);
    } else if (bottom > value + page) {
        double target = MIN(bottom - page, MAX(0.0, upper - page));
        gtk_adjustment_set_value(adj, target);
    }
}

static void completion_set_selected(RhEditor *self, int index,
                                    gboolean do_scroll) {
    if (self->completion_rows == NULL || self->completion_entries == NULL) {
        return;
    }
    if (self->completion_selected >= 0 &&
        (guint)self->completion_selected < self->completion_rows->len) {
        GtkWidget *old = g_ptr_array_index(
            self->completion_rows, (guint)self->completion_selected);
        if (old != NULL) {
            gtk_widget_remove_css_class(old, "rh-completion-selected");
        }
    }
    if (index < 0 || (guint)index >= self->completion_rows->len) {
        self->completion_selected = -1;
        return;
    }
    self->completion_selected = index;
    GtkWidget *row = g_ptr_array_index(self->completion_rows, (guint)index);
    if (row != NULL) {
        gtk_widget_add_css_class(row, "rh-completion-selected");
        if (do_scroll) {
            completion_scroll_selected(self);
        }
        if (self->completion_select_cb != NULL &&
            self->completion_entries != NULL &&
            (guint)index < self->completion_entries->len) {
            CompletionEntry *entry = g_ptr_array_index(
                self->completion_entries, (guint)index);
            self->completion_select_cb(self, entry->source_index,
                                       self->completion_select_data);
        }
    }
}

void rh_editor_hide_completions(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    self->completion_showing = FALSE;
    self->completion_selected = -1;
    if (self->completion_popup != NULL) {
        gtk_widget_set_visible(self->completion_popup, FALSE);
    }
    if (self->completion_detail != NULL) {
        gtk_label_set_markup(GTK_LABEL(self->completion_detail), "");
        gtk_widget_set_visible(self->completion_detail, FALSE);
    }
    completion_clear_data(self);
}

static GtkWidget *popup_layer(RhEditor *self);

static void completion_filter_update(RhEditor *self) {
    if (self == NULL || !self->completion_showing ||
        self->completion_entries == NULL || self->completion_rows == NULL) {
        return;
    }
    if (!completion_context_valid(self)) {
        rh_editor_hide_completions(self);
        return;
    }
    int cursor = rh_editor_get_cursor_offset(self);
    char *prefix = completion_prefix(self, cursor);
    char *folded = g_utf8_casefold(prefix, -1);
    g_free(prefix);
    guint visible = 0;
    int first = -1;
    int selected = -1;
    guint n = self->completion_entries->len;
    for (guint i = 0; i < n; i++) {
        CompletionEntry *entry = g_ptr_array_index(self->completion_entries, i);
        GtkWidget *row = i < self->completion_rows->len
                             ? g_ptr_array_index(self->completion_rows, i)
                             : NULL;
        if (row == NULL) {
            continue;
        }
        gboolean show = folded[0] == '\0' ||
            rh_fuzzy_score(folded, entry->folded_filter) >= 0;
        if (gtk_widget_get_visible(row) != show) {
            gtk_widget_set_visible(row, show);
        }
        if (show) {
            if (first < 0) {
                first = (int)i;
            }
            if ((int)i == self->completion_selected) {
                selected = (int)i;
            }
            visible++;
        }
    }
    g_free(folded);
    if (visible == 0) {
        rh_editor_hide_completions(self);
        return;
    }
    if (selected < 0) {
        completion_set_selected(self, first, FALSE);
    } else {
        completion_set_selected(self, selected, FALSE);
    }
    guint shown_rows = MIN(visible, 10u);
    int root_w = gtk_widget_get_width(popup_layer(self));
    int width = root_w > 0 ? MIN(460, MAX(240, root_w - 8)) : 460;
    int height = (int)shown_rows * 24 + 4;
    if (width != self->completion_popup_width ||
        height != self->completion_popup_height) {
        self->completion_popup_width = width;
        self->completion_popup_height = height;
        gtk_widget_set_size_request(self->completion_scroll, width, height);
    }
    completion_update_position(self);
}

/* Convert a buffer character offset to coordinates in @target widget. */
static void editor_offset_to_widget(RhEditor *self, int char_offset,
                                    GtkWidget *target, int *out_x,
                                    int *out_y, int *out_h) {
    *out_x = 0;
    *out_y = 0;
    *out_h = 18;
    if (self == NULL || target == NULL || self->buffer == NULL ||
        self->text_view == NULL) {
        return;
    }
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int offset = MAX(0, MIN(char_offset, count));
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &iter, offset);
    GdkRectangle rect;
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(self->text_view), &iter,
                                    &rect);
    int wx = 0;
    int wy = 0;
    gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(self->text_view),
                                          GTK_TEXT_WINDOW_WIDGET, rect.x,
                                          rect.y, &wx, &wy);
    graphene_point_t point = GRAPHENE_POINT_INIT((float)wx, (float)wy);
    graphene_point_t local = point;
    if (!gtk_widget_compute_point(self->text_view, target, &point, &local)) {
        local = point;
    }
    *out_x = (int)local.x;
    *out_y = (int)local.y;
    *out_h = MAX(rect.height, 16);
}

/* Convert a buffer character offset to root-overlay widget coordinates. */
static void editor_offset_to_overlay(RhEditor *self, int char_offset,
                                     int *out_x, int *out_y, int *out_h) {
    if (self == NULL) {
        return;
    }
    editor_offset_to_widget(self, char_offset, self->root, out_x, out_y,
                            out_h);
}

static GtkWidget *popup_layer(RhEditor *self) {
    return self != NULL && self->popup_host != NULL ? self->popup_host
                                                    : self->root;
}

static void editor_offset_to_popup(RhEditor *self, int char_offset,
                                   int *out_x, int *out_y, int *out_h) {
    if (self == NULL) {
        return;
    }
    editor_offset_to_widget(self, char_offset, popup_layer(self), out_x,
                            out_y, out_h);
}

static void completion_update_position(RhEditor *self) {
    if (self == NULL || self->completion_popup == NULL ||
        self->buffer == NULL || self->text_view == NULL) {
        return;
    }
    int cursor = rh_editor_get_cursor_offset(self);
    int x = 0;
    int y = 0;
    int line_height = 18;
    editor_offset_to_popup(self, cursor, &x, &y, &line_height);
    GtkWidget *layer = popup_layer(self);
    int popup_w = 460;
    int root_w = gtk_widget_get_width(layer);
    if (root_w > 0) {
        popup_w = MIN(460, MAX(240, root_w - 8));
        if (x + popup_w > root_w - 4) {
            x = MAX(4, root_w - popup_w - 4);
        }
    }
    int popup_h = self->completion_popup_height > 0
                      ? self->completion_popup_height : 120;
    if (self->completion_detail != NULL &&
        gtk_widget_get_visible(self->completion_detail)) {
        int min_h = 0, nat_h = 0;
        gtk_widget_measure(self->completion_detail, GTK_ORIENTATION_VERTICAL,
                           popup_w, &min_h, &nat_h, NULL, NULL);
        popup_h = MAX(popup_h, self->completion_popup_height + nat_h);
    }
    int top = y + line_height + 2;
    int root_h = gtk_widget_get_height(layer);
    if (root_h > 0) {
        if (top + popup_h > root_h - 4) {
            if (y - popup_h - 2 >= 4) {
                top = y - popup_h - 2;
            } else {
                top = MAX(4, root_h - popup_h - 4);
            }
        }
        if (top < 4) {
            top = 4;
        }
    }
    gtk_widget_set_margin_start(self->completion_popup, MAX(0, x));
    gtk_widget_set_margin_top(self->completion_popup, MAX(0, top));
}

static void on_completion_row_clicked(GtkGestureClick *gesture, int n_press,
                                      double x, double y, gpointer user_data) {
    (void)n_press;
    (void)x;
    (void)y;
    RhEditor *self = user_data;
    GtkWidget *row = gtk_event_controller_get_widget(
        GTK_EVENT_CONTROLLER(gesture));
    if (self == NULL || row == NULL || !self->completion_showing) {
        return;
    }
    int index = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "rh-completion-index")) - 1;
    if (index < 0 || self->completion_entries == NULL ||
        (guint)index >= self->completion_entries->len) {
        return;
    }
    CompletionEntry *entry = g_ptr_array_index(self->completion_entries,
                                               (guint)index);
    int source_index = entry->source_index;
    RhEditorCompletionAcceptFunc cb = self->completion_accept_cb;
    gpointer cb_data = self->completion_user_data;
    rh_editor_hide_completions(self);
    if (cb != NULL) {
        cb(self, source_index, cb_data);
    }
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void ensure_completion_popup(RhEditor *self) {
    if (self->completion_popup != NULL) {
        return;
    }
    self->completion_popup = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(self->completion_popup,
                             "rh-completion-popover");
    gtk_widget_set_halign(self->completion_popup, GTK_ALIGN_START);
    gtk_widget_set_valign(self->completion_popup, GTK_ALIGN_START);
    gtk_widget_set_can_focus(self->completion_popup, FALSE);
    self->completion_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(self->completion_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(self->completion_scroll, 460, 120);
    self->completion_popup_width = 460;
    self->completion_popup_height = 120;
    self->completion_list = gtk_list_box_new();
    gtk_widget_add_css_class(self->completion_list, "rh-completion-list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->completion_list),
                                    GTK_SELECTION_NONE);
    gtk_widget_set_can_focus(self->completion_list, FALSE);
    gtk_widget_set_can_focus(self->completion_scroll, FALSE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->completion_scroll),
                                  self->completion_list);
    gtk_box_append(GTK_BOX(self->completion_popup), self->completion_scroll);
    self->completion_detail = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(self->completion_detail), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(self->completion_detail), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(self->completion_detail),
                            PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(self->completion_detail), 64);
    gtk_label_set_lines(GTK_LABEL(self->completion_detail), 5);
    gtk_label_set_ellipsize(GTK_LABEL(self->completion_detail),
                            PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_top(self->completion_detail, 4);
    gtk_widget_set_margin_bottom(self->completion_detail, 4);
    gtk_widget_set_margin_start(self->completion_detail, 8);
    gtk_widget_set_margin_end(self->completion_detail, 8);
    gtk_widget_set_can_target(self->completion_detail, FALSE);
    gtk_widget_add_css_class(self->completion_detail, "rh-completion-doc");
    gtk_widget_set_visible(self->completion_detail, FALSE);
    gtk_box_append(GTK_BOX(self->completion_popup), self->completion_detail);
    gtk_overlay_add_overlay(GTK_OVERLAY(popup_layer(self)),
                            self->completion_popup);
    gtk_widget_set_visible(self->completion_popup, FALSE);
}

void rh_editor_show_completion_doc(RhEditor *self, const char *markup) {
    if (self == NULL || self->completion_detail == NULL) {
        return;
    }
    if (markup == NULL || markup[0] == '\0') {
        gtk_label_set_markup(GTK_LABEL(self->completion_detail), "");
        gtk_widget_set_visible(self->completion_detail, FALSE);
    } else {
        gtk_label_set_markup(GTK_LABEL(self->completion_detail), markup);
        gtk_widget_set_visible(self->completion_detail, TRUE);
    }
    if (self->completion_showing) {
        completion_update_position(self);
    }
}

void rh_editor_set_completion_select_callback(RhEditor *self,
                                              RhEditorCompletionSelectFunc cb,
                                              gpointer user_data) {
    if (self == NULL) {
        return;
    }
    self->completion_select_cb = cb;
    self->completion_select_data = user_data;
}

static void completion_move_selection(RhEditor *self, int direction,
                                      int steps) {
    if (!self->completion_showing || self->completion_rows == NULL ||
        self->completion_entries == NULL || self->completion_rows->len == 0) {
        return;
    }
    int n = (int)self->completion_rows->len;
    int idx = self->completion_selected;
    if (idx < 0) {
        idx = direction > 0 ? -1 : n;
    }
    for (int step = 0; step < steps; step++) {
        int scan = idx;
        int found = -1;
        for (int i = 0; i < n; i++) {
            scan = (scan + direction + n) % n;
            GtkWidget *row = g_ptr_array_index(self->completion_rows,
                                               (guint)scan);
            if (row != NULL && gtk_widget_get_visible(row)) {
                found = scan;
                break;
            }
        }
        if (found < 0) {
            break;
        }
        idx = found;
    }
    if (idx >= 0 && idx < n) {
        completion_set_selected(self, idx, TRUE);
    }
}

static void completion_accept_selected(RhEditor *self) {
    if (self == NULL || self->completion_entries == NULL) {
        return;
    }
    int index = self->completion_selected;
    if (index < 0 || (guint)index >= self->completion_entries->len) {
        return;
    }
    CompletionEntry *entry = g_ptr_array_index(self->completion_entries,
                                               (guint)index);
    int source_index = entry->source_index;
    RhEditorCompletionAcceptFunc cb = self->completion_accept_cb;
    gpointer cb_data = self->completion_user_data;
    rh_editor_hide_completions(self);
    if (cb != NULL) {
        cb(self, source_index, cb_data);
    }
}

void rh_editor_show_completions(RhEditor *self,
                                const RhCompletionEntry *entries,
                                guint n_entries,
                                RhEditorCompletionAcceptFunc on_accept,
                                gpointer user_data) {
    if (self == NULL || self->text_view == NULL || entries == NULL ||
        n_entries == 0) {
        rh_editor_hide_completions(self);
        return;
    }
    rh_editor_hide_popup(self);
    rh_editor_hide_signature(self);
    ensure_completion_popup(self);
    rh_editor_hide_completions(self);
    self->completion_accept_cb = on_accept;
    self->completion_user_data = user_data;
    self->completion_entries = g_ptr_array_new_with_free_func(
        completion_entry_free);
    self->completion_rows = g_ptr_array_new();
    for (guint i = 0; i < n_entries; i++) {
        const char *label = entries[i].label != NULL ? entries[i].label : "";
        const char *detail = entries[i].detail != NULL ? entries[i].detail : "";
        const char *filter = entries[i].filter_text != NULL &&
                                     entries[i].filter_text[0] != '\0'
                                 ? entries[i].filter_text
                                 : label;
        CompletionEntry *entry = g_new0(CompletionEntry, 1);
        entry->label = g_strdup(label);
        entry->detail = g_strdup(detail);
        entry->filter_text = g_strdup(filter);
        entry->folded_filter = g_utf8_casefold(filter, -1);
        entry->commit_chars = g_strdup(entries[i].commit_chars != NULL
                                           ? entries[i].commit_chars : "");
        entry->deprecated = entries[i].deprecated;
        entry->source_index = entries[i].index;
        g_ptr_array_add(self->completion_entries, entry);

        GtkWidget *row = gtk_list_box_row_new();
        gtk_widget_set_can_focus(row, FALSE);
        gtk_widget_add_css_class(row, "rh-completion-row");
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_margin_start(box, 8);
        gtk_widget_set_margin_end(box, 8);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        GtkWidget *label_widget = gtk_label_new(label);
        gtk_label_set_xalign(GTK_LABEL(label_widget), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label_widget), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(label_widget, TRUE);
        gtk_widget_add_css_class(label_widget, "rh-completion-label");
        if (entries[i].deprecated) {
            gtk_widget_add_css_class(label_widget,
                                     "rh-completion-deprecated");
        }
        gtk_box_append(GTK_BOX(box), label_widget);
        if (detail[0] != '\0' && g_strcmp0(detail, label) != 0) {
            GtkWidget *detail_widget = gtk_label_new(detail);
            gtk_label_set_xalign(GTK_LABEL(detail_widget), 1.0f);
            gtk_label_set_ellipsize(GTK_LABEL(detail_widget),
                                    PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(detail_widget), 26);
            gtk_widget_add_css_class(detail_widget, "rh-completion-detail");
            gtk_box_append(GTK_BOX(box), detail_widget);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-completion-index",
                          GINT_TO_POINTER((int)i + 1));
        GtkGesture *click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click),
                                      GDK_BUTTON_PRIMARY);
        g_signal_connect(click, "released",
                         G_CALLBACK(on_completion_row_clicked), self);
        gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(click));
        gtk_list_box_append(GTK_LIST_BOX(self->completion_list), row);
        g_ptr_array_add(self->completion_rows, row);
    }
    self->completion_selected = -1;
    self->completion_showing = TRUE;
    completion_filter_update(self);
    if (!self->completion_showing) {
        return;
    }
    completion_update_position(self);
    gtk_widget_set_visible(self->completion_popup, TRUE);
    gtk_widget_grab_focus(self->text_view);
}

gboolean rh_editor_completion_visible(const RhEditor *self) {
    return self != NULL && self->completion_showing;
}

static void cancel_hover_timer(RhEditor *self) {
    if (self->hover_timer != 0) {
        g_source_remove(self->hover_timer);
        self->hover_timer = 0;
    }
}

static void cancel_hover_hide(RhEditor *self) {
    if (self != NULL && self->hover_hide_source != 0) {
        g_source_remove(self->hover_hide_source);
        self->hover_hide_source = 0;
    }
}

static gboolean on_hover_hide_timeout(gpointer user_data) {
    RhEditor *self = user_data;
    self->hover_hide_source = 0;
    rh_editor_hide_popup(self);
    return G_SOURCE_REMOVE;
}

/* Keep the hover popup briefly interactive so the pointer can travel from
 * the editor word onto action links inside the popup before it disappears. */
static void schedule_hover_hide(RhEditor *self, guint delay_ms) {
    if (self == NULL) {
        return;
    }
    cancel_hover_hide(self);
    self->hover_hide_source = g_timeout_add(delay_ms, on_hover_hide_timeout,
                                            self);
}

static gboolean on_hover_timeout(gpointer user_data) {
    RhEditor *self = user_data;
    self->hover_timer = 0;
    if (self->hover_target_offset >= 0 && self->hover_cb != NULL) {
        self->hover_cb(self, self->hover_target_offset,
                       self->hover_user_data);
    }
    return G_SOURCE_REMOVE;
}

static int word_offset_at_pointer(RhEditor *self, double x, double y) {
    GtkTextView *tv = GTK_TEXT_VIEW(self->text_view);
    int bx = 0;
    int by = 0;
    gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_WIDGET,
                                          (int)x, (int)y, &bx, &by);
    GtkTextIter iter;
    if (!gtk_text_view_get_iter_at_location(tv, &iter, bx, by)) {
        return -1;
    }
    int offset = gtk_text_iter_get_offset(&iter);
    int count = gtk_text_buffer_get_char_count(self->buffer);
    GtkTextIter probe = iter;
    gunichar ch = gtk_text_iter_get_char(&probe);
    if (is_ident_gunichar(ch)) {
        return offset;
    }
    if (offset > 0) {
        GtkTextIter prev;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &prev, offset - 1);
        ch = gtk_text_iter_get_char(&prev);
        if (is_ident_gunichar(ch)) {
            return offset - 1;
        }
    }
    if (offset < count) {
        GtkTextIter next;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &next, offset);
        ch = gtk_text_iter_get_char(&next);
        if (is_ident_gunichar(ch)) {
            return offset;
        }
    }
    return -1;
}

static void on_text_motion(GtkEventControllerMotion *controller,
                           double x, double y, gpointer user_data) {
    (void)controller;
    RhEditor *self = user_data;
    int offset = word_offset_at_pointer(self, x, y);
    if (offset < 0) {
        cancel_hover_timer(self);
        self->hover_target_offset = -1;
        if (self->popup != NULL && gtk_widget_get_visible(self->popup)) {
            schedule_hover_hide(self, 250);
        }
        return;
    }
    cancel_hover_hide(self);
    if (offset == self->hover_target_offset) {
        return;
    }
    cancel_hover_timer(self);
    self->hover_target_offset = offset;
    rh_editor_hide_popup(self);
    if (self->hover_cb != NULL) {
        self->hover_timer = g_timeout_add(
            (guint)self->hover_delay_ms, on_hover_timeout, self);
    }
}

static void on_text_leave(GtkEventControllerMotion *controller,
                          gpointer user_data) {
    (void)controller;
    RhEditor *self = user_data;
    cancel_hover_timer(self);
    self->hover_target_offset = -1;
    if (self->popup != NULL && gtk_widget_get_visible(self->popup)) {
        schedule_hover_hide(self, 350);
    }
}

static void on_text_clicked(GtkGestureClick *gesture, int n_press,
                            double x, double y, gpointer user_data) {
    (void)n_press;
    RhEditor *self = user_data;
    GdkEvent *event = gtk_event_controller_get_current_event(
        GTK_EVENT_CONTROLLER(gesture));
    GdkModifierType state = event != NULL ? gdk_event_get_modifier_state(event)
                                          : 0;
    int clicked_offset = -1;
    if ((state & GDK_CONTROL_MASK) != 0 && self->ctrl_click_cb != NULL) {
        clicked_offset = word_offset_at_pointer(self, x, y);
    }
    int exact_offset = -1;
    if ((state & GDK_ALT_MASK) != 0 && (state & GDK_CONTROL_MASK) == 0) {
        int bx = 0, by = 0;
        gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(self->text_view),
                                              GTK_TEXT_WINDOW_WIDGET,
                                              (int)x, (int)y, &bx, &by);
        GtkTextIter iter;
        if (gtk_text_view_get_iter_at_location(
                GTK_TEXT_VIEW(self->text_view), &iter, bx, by)) {
            exact_offset = gtk_text_iter_get_offset(&iter);
        }
    }
    cancel_hover_timer(self);
    self->hover_target_offset = -1;
    rh_editor_hide_popup(self);
    rh_editor_hide_signature(self);
    rh_editor_end_snippet(self);
    if (self->completion_showing) {
        rh_editor_hide_completions(self);
    }
    if (exact_offset >= 0) {
        int primary = rh_editor_get_cursor_offset(self);
        if (exact_offset != primary) {
            gboolean exists = FALSE;
            for (guint i = 0; i < self->extra_cursors->len; i++) {
                if (g_array_index(self->extra_cursors, int, i) == exact_offset) {
                    exists = TRUE;
                    break;
                }
            }
            if (!exists) {
                g_array_append_val(self->extra_cursors, exact_offset);
            }
            refresh_extra_cursor_overlays(self);
        }
        gtk_gesture_set_state(GTK_GESTURE(gesture),
                              GTK_EVENT_SEQUENCE_CLAIMED);
        return;
    }
    if ((state & GDK_CONTROL_MASK) != 0 && clicked_offset >= 0 &&
        self->ctrl_click_cb != NULL) {
        clear_extra_cursors(self);
        self->ctrl_click_cb(self, clicked_offset, self->ctrl_click_data);
        gtk_gesture_set_state(GTK_GESTURE(gesture),
                              GTK_EVENT_SEQUENCE_CLAIMED);
        return;
    }
    clear_extra_cursors(self);
}

static void hide_hover_on_edit(RhEditor *self) {
    cancel_hover_timer(self);
    cancel_hover_hide(self);
    self->hover_target_offset = -1;
    rh_editor_hide_popup(self);
}

/* ---- buffer signal handlers ------------------------------------------ */

static void on_buffer_changed(GtkTextBuffer *buffer, gpointer user_data) {
    (void)buffer;
    RhEditor *self = user_data;
    if (self->loading) {
        return;
    }
    self->dirty = TRUE;
    if (!self->multi_cursor_applying) {
        clear_extra_cursors(self);
    }
    rh_editor_clear_semantic_spans(self);
    rh_editor_clear_highlight_spans(self);
    schedule_highlight(self);
    schedule_gutter_redraw(self);
    update_current_line_tag(self);
    update_bracket_highlight(self);
    update_breadcrumb(self);
    reset_folds_on_edit(self);
    if (self->inlay_hints != NULL) {
        rh_editor_clear_inlay_hints(self);
    }
    if (self->code_lenses != NULL) {
        rh_editor_clear_code_lenses(self);
    }
    hide_hover_on_edit(self);
    completion_filter_update(self);
    if (!self->programmatic && self->edit_cb != NULL) {
        self->edit_cb(self, self->edit_user_data);
    }
    notify_changed(self);
}

static void on_mark_set(GtkTextBuffer *buffer, GtkTextIter *iter,
                        GtkTextMark *mark, gpointer user_data) {
    (void)iter;
    RhEditor *self = user_data;
    if (mark != gtk_text_buffer_get_insert(buffer)) {
        return;
    }
    if (!self->multi_cursor_applying) {
        clear_extra_cursors(self);
    }
    update_current_line_tag(self);
    update_bracket_highlight(self);
    update_breadcrumb(self);
    schedule_gutter_redraw(self);
    if (self->completion_showing) {
        completion_update_position(self);
    }
    notify_cursor(self);
}

/* ---- snippet template navigation ------------------------------------ */

static void snippet_stop_mark_free(gpointer data) {
    SnippetStopMark *mark = data;
    if (mark == NULL) {
        return;
    }
    g_free(mark);
}

void rh_editor_end_snippet(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    if (self->snippet_stops != NULL) {
        if (self->buffer != NULL) {
            for (guint i = 0; i < self->snippet_stops->len; i++) {
                SnippetStopMark *mark = g_ptr_array_index(self->snippet_stops, i);
                if (mark->start != NULL) {
                    gtk_text_buffer_delete_mark(self->buffer, mark->start);
                    mark->start = NULL;
                }
                if (mark->end != NULL) {
                    gtk_text_buffer_delete_mark(self->buffer, mark->end);
                    mark->end = NULL;
                }
            }
        }
        g_ptr_array_unref(self->snippet_stops);
        self->snippet_stops = NULL;
    }
    if (self->snippet_exit_mark != NULL) {
        if (self->buffer != NULL) {
            gtk_text_buffer_delete_mark(self->buffer,
                                        self->snippet_exit_mark);
        }
        self->snippet_exit_mark = NULL;
    }
    self->snippet_active = FALSE;
    self->snippet_current_stop = -1;
}

static GtkTextMark *snippet_mark_at(RhEditor *self, int char_offset) {
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int offset = MAX(0, MIN(char_offset, count));
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &iter, offset);
    return gtk_text_buffer_create_mark(self->buffer, NULL, &iter, FALSE);
}

void rh_editor_begin_snippet(RhEditor *self,
                             const RhEditorSnippetStop *stops, guint n_stops,
                             int exit_char) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    rh_editor_end_snippet(self);
    self->snippet_stops = g_ptr_array_new_with_free_func(
        snippet_stop_mark_free);
    for (guint i = 0; i < n_stops; i++) {
        SnippetStopMark *mark = g_new0(SnippetStopMark, 1);
        mark->start = snippet_mark_at(self, stops[i].start_char);
        mark->end = snippet_mark_at(self, stops[i].end_char);
        g_ptr_array_add(self->snippet_stops, mark);
    }
    self->snippet_exit_mark = snippet_mark_at(self, exit_char);
    self->snippet_current_stop = n_stops > 0 ? 0 : -1;
    self->snippet_active = TRUE;
}

gboolean rh_editor_snippet_active(const RhEditor *self) {
    return self != NULL && self->snippet_active;
}

static void snippet_select_stop(RhEditor *self, guint index) {
    if (self->snippet_stops == NULL || index >= self->snippet_stops->len ||
        self->buffer == NULL) {
        return;
    }
    SnippetStopMark *mark = g_ptr_array_index(self->snippet_stops, index);
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &start, mark->start);
    gtk_text_buffer_get_iter_at_mark(self->buffer, &end, mark->end);
    int start_off = gtk_text_iter_get_offset(&start);
    int end_off = gtk_text_iter_get_offset(&end);
    rh_editor_select_range(self, start_off, end_off);
}

static gboolean snippet_advance(RhEditor *self, gboolean backward) {
    if (!self->snippet_active) {
        return FALSE;
    }
    guint count = self->snippet_stops != NULL ? self->snippet_stops->len : 0;
    if (backward) {
        if (self->snippet_current_stop > 0) {
            self->snippet_current_stop--;
            snippet_select_stop(self, (guint)self->snippet_current_stop);
            return TRUE;
        }
        return FALSE;
    }
    int next = self->snippet_current_stop + 1;
    if (next < (int)count) {
        self->snippet_current_stop = next;
        snippet_select_stop(self, (guint)next);
        return TRUE;
    }
    if (self->snippet_exit_mark != NULL && self->buffer != NULL) {
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_mark(self->buffer, &iter,
                                         self->snippet_exit_mark);
        int offset = gtk_text_iter_get_offset(&iter);
        rh_editor_select_range(self, offset, offset);
    }
    rh_editor_end_snippet(self);
    return TRUE;
}

/* ---- key handling ---------------------------------------------------- */

static gboolean key_is_open_pair(guint keyval, gunichar *open,
                                 gunichar *close) {
    switch (keyval) {
    case GDK_KEY_parenleft:
        *open = '('; *close = ')'; return TRUE;
    case GDK_KEY_bracketleft:
        *open = '['; *close = ']'; return TRUE;
    case GDK_KEY_braceleft:
        *open = '{'; *close = '}'; return TRUE;
    case GDK_KEY_quotedbl:
        *open = '"'; *close = '"'; return TRUE;
    case GDK_KEY_apostrophe:
        *open = '\''; *close = '\''; return TRUE;
    default:
        return FALSE;
    }
}

static gboolean key_is_closing_char(guint keyval, gunichar *close) {
    switch (keyval) {
    case GDK_KEY_parenright:
        *close = ')'; return TRUE;
    case GDK_KEY_bracketright:
        *close = ']'; return TRUE;
    case GDK_KEY_braceright:
        *close = '}'; return TRUE;
    case GDK_KEY_quotedbl:
        *close = '"'; return TRUE;
    case GDK_KEY_apostrophe:
        *close = '\''; return TRUE;
    default:
        return FALSE;
    }
}

static gboolean selection_is_active(RhEditor *self) {
    int start = 0;
    int end = 0;
    return rh_editor_get_selection(self, &start, &end) && end > start;
}

/* Eclipse-style smart typing: pair insertion/wrapping, skip over closing
 * characters, pair-aware backspace, and brace expansion on Enter. */
static gboolean editor_smart_typing(RhEditor *self, guint keyval) {
    if (self == NULL || self->buffer == NULL) {
        return FALSE;
    }
    int cursor = rh_editor_get_cursor_offset(self);
    gboolean has_selection = selection_is_active(self);
    if (keyval == GDK_KEY_BackSpace && !has_selection) {
        gunichar prev = 0;
        gunichar next = 0;
        if (char_before_cursor(self, cursor, &prev) &&
            char_at_cursor(self, cursor, &next)) {
            gboolean pair = (prev == '(' && next == ')') ||
                            (prev == '[' && next == ']') ||
                            (prev == '{' && next == '}') ||
                            (prev == '"' && next == '"') ||
                            (prev == '\'' && next == '\'');
            if (pair) {
                rh_editor_replace_range(self, cursor - 1, cursor + 1, "");
                rh_editor_select_range(self, cursor - 1, cursor - 1);
                return TRUE;
            }
        }
        return FALSE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        if (has_selection || !self->auto_indent) {
            return FALSE;
        }
        gunichar prev = 0;
        gunichar next = 0;
        if (!char_before_cursor(self, cursor, &prev) ||
            !char_at_cursor(self, cursor, &next) || prev != '{' ||
            next != '}') {
            return FALSE;
        }
        GtkTextIter cursor_iter;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &cursor_iter, cursor);
        GtkTextIter line_start = cursor_iter;
        gtk_text_iter_set_line_offset(&line_start, 0);
        char *line = gtk_text_buffer_get_text(self->buffer, &line_start,
                                              &cursor_iter, FALSE);
        GString *indent = g_string_new(NULL);
        for (const char *p = line; *p == ' ' || *p == '\t'; p++) {
            g_string_append_c(indent, *p);
        }
        g_free(line);
        char *unit = NULL;
        if (self->insert_spaces) {
            unit = g_strnfill((gsize)MAX(1, self->tab_width), ' ');
        } else {
            unit = g_strdup("\t");
        }
        GString *insert = g_string_new("\n");
        g_string_append(insert, indent->str);
        g_string_append(insert, unit);
        g_string_append_c(insert, '\n');
        g_string_append(insert, indent->str);
        int indent_chars = (int)g_utf8_strlen(indent->str, -1);
        int unit_chars = (int)g_utf8_strlen(unit, -1);
        rh_editor_replace_range(self, cursor, cursor, insert->str);
        int target = cursor + 1 + indent_chars + unit_chars;
        rh_editor_select_range(self, target, target);
        g_string_free(insert, TRUE);
        g_string_free(indent, TRUE);
        g_free(unit);
        return TRUE;
    }
    gunichar close = 0;
    if (key_is_closing_char(keyval, &close) && !has_selection) {
        gunichar next = 0;
        if (char_at_cursor(self, cursor, &next) && next == close) {
            rh_editor_select_range(self, cursor + 1, cursor + 1);
            return TRUE;
        }
        if (keyval == GDK_KEY_parenright || keyval == GDK_KEY_bracketright ||
            keyval == GDK_KEY_braceright) {
            return FALSE;
        }
    }
    gunichar open = 0;
    gunichar pair_close = 0;
    if (!key_is_open_pair(keyval, &open, &pair_close)) {
        return FALSE;
    }
    if (has_selection) {
        int start = 0;
        int end = 0;
        if (!rh_editor_get_selection(self, &start, &end) || end <= start) {
            return FALSE;
        }
        char *selected = rh_editor_get_selection_text(self);
        char *open_str = g_strdup_printf("%c", (char)open);
        char *close_str = g_strdup_printf("%c", (char)pair_close);
        char *wrapped = g_strconcat(open_str, selected, close_str, NULL);
        int selected_chars = (int)g_utf8_strlen(selected, -1);
        rh_editor_replace_range(self, start, end, wrapped);
        rh_editor_select_range(self, start + 1, start + 1 + selected_chars);
        g_free(wrapped);
        g_free(open_str);
        g_free(close_str);
        g_free(selected);
        return TRUE;
    }
    char pair[3] = {(char)open, (char)pair_close, '\0'};
    rh_editor_replace_range(self, cursor, cursor, pair);
    rh_editor_select_range(self, cursor + 1, cursor + 1);
    if (self->edit_cb != NULL) {
        self->edit_cb(self, self->edit_user_data);
    }
    return TRUE;
}

static gboolean on_key_pressed(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    RhEditor *self = user_data;
    if (self->extra_cursors != NULL && self->extra_cursors->len > 0 &&
        multi_cursor_key(self, keyval, state)) {
        return TRUE;
    }
    if (self->completion_showing) {
        if (keyval == GDK_KEY_Escape) {
            rh_editor_hide_completions(self);
            return TRUE;
        }
        if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) == 0 &&
            self->completion_entries != NULL && self->completion_selected >= 0 &&
            (guint)self->completion_selected < self->completion_entries->len) {
            gunichar typed = gdk_keyval_to_unicode(keyval);
            if (typed > 0 && typed < 128) {
                CompletionEntry *sel = g_ptr_array_index(
                    self->completion_entries, (guint)self->completion_selected);
                if (sel->commit_chars != NULL &&
                    strchr(sel->commit_chars, (int)typed) != NULL) {
                    completion_accept_selected(self);
                    return FALSE;
                }
            }
        }
        if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up) {
            completion_move_selection(self, keyval == GDK_KEY_Down ? 1 : -1, 1);
            return TRUE;
        }
        if (keyval == GDK_KEY_Page_Down || keyval == GDK_KEY_Page_Up) {
            completion_move_selection(self, keyval == GDK_KEY_Page_Down ? 1 : -1,
                                      8);
            return TRUE;
        }
        if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
            (state & GDK_ALT_MASK) == 0) {
            completion_accept_selected(self);
            return TRUE;
        }
        if (keyval == GDK_KEY_Tab && (state & GDK_SHIFT_MASK) == 0) {
            completion_accept_selected(self);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ||
            keyval == GDK_KEY_Home || keyval == GDK_KEY_End) {
            rh_editor_hide_completions(self);
        }
    }
    if (keyval == GDK_KEY_Escape && self->popup != NULL &&
        gtk_widget_get_visible(self->popup)) {
        rh_editor_hide_popup(self);
        return TRUE;
    }
    if (self->snippet_active &&
        (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) == 0) {
        if (keyval == GDK_KEY_Tab) {
            if ((state & GDK_SHIFT_MASK) != 0) {
                if (snippet_advance(self, TRUE)) {
                    return TRUE;
                }
            } else if (snippet_advance(self, FALSE)) {
                return TRUE;
            }
        } else if (keyval == GDK_KEY_Escape) {
            rh_editor_end_snippet(self);
            return TRUE;
        } else if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ||
                   keyval == GDK_KEY_Up || keyval == GDK_KEY_Down ||
                   keyval == GDK_KEY_Home || keyval == GDK_KEY_End ||
                   keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down) {
            rh_editor_end_snippet(self);
        }
    }
    hide_hover_on_edit(self);
    if (self->signature_popup != NULL &&
        gtk_widget_get_visible(self->signature_popup)) {
        if (keyval == GDK_KEY_Escape) {
            rh_editor_hide_signature(self);
            return TRUE;
        }
        if (keyval == GDK_KEY_Page_Down || keyval == GDK_KEY_Page_Up) {
            if (signature_cycle(self, keyval == GDK_KEY_Page_Down ? 1 : -1)) {
                return TRUE;
            }
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
            keyval == GDK_KEY_parenright || keyval == GDK_KEY_semicolon) {
            rh_editor_hide_signature(self);
        }
    }
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) == 0 &&
        editor_smart_typing(self, keyval)) {
        return TRUE;
    }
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
        const char *trimmed = line;
        while (*trimmed == ' ' || *trimmed == '\t') {
            trimmed++;
        }
        gboolean javadoc_open = g_str_has_prefix(trimmed, "/**") &&
                                strstr(trimmed, "*/") == NULL;
        gboolean block_line = (*trimmed == '*') &&
                              !g_str_has_prefix(trimmed, "*/");
        g_free(line);
        gtk_text_buffer_begin_user_action(self->buffer);
        if (javadoc_open) {
            char *insert = g_strdup_printf("\n%s * \n%s */", indent->str,
                                           indent->str);
            int cursor_before = gtk_text_iter_get_offset(&cursor);
            gtk_text_buffer_insert_at_cursor(self->buffer, insert, -1);
            int cursor_after = cursor_before + (int)g_utf8_strlen(indent->str, -1) + 4;
            rh_editor_set_cursor_offset(self, cursor_after);
            g_free(insert);
        } else {
            g_string_prepend_c(indent, '\n');
            if (block_line) {
                g_string_append(indent, "* ");
            }
            gtk_text_buffer_insert_at_cursor(self->buffer, indent->str,
                                             (int)indent->len);
        }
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
    self->occurrence_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_occurrence", "background",
        colors->editor_bracket_bg, NULL);
    self->hover_range_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_hover_range", "underline",
        PANGO_UNDERLINE_SINGLE, "background", colors->editor_current_line,
        NULL);
    self->fold_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_fold", "invisible", TRUE, NULL);
    self->unnecessary_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_unnecessary", "foreground", colors->dim, NULL);
    self->deprecated_tag = gtk_text_buffer_create_tag(
        self->buffer, "rh_deprecated", "strikethrough", TRUE, NULL);
}

void rh_editor_set_overlay_host(RhEditor *self, GtkWidget *host) {
    if (self == NULL) {
        return;
    }
    self->popup_host = host;
}

static void detach_external_popup(RhEditor *self, GtkWidget **slot) {
    if (self == NULL || slot == NULL || *slot == NULL) {
        return;
    }
    if (self->popup_host != NULL &&
        gtk_widget_get_parent(*slot) == self->popup_host) {
        gtk_widget_unparent(*slot);
        *slot = NULL;
    }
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
    cancel_hover_timer(self);
    self->hover_target_offset = -1;
    self->completion_showing = FALSE;
    // Widgets are being destroyed with the root; only release our metadata.
    if (self->completion_entries != NULL) {
        g_ptr_array_unref(self->completion_entries);
        self->completion_entries = NULL;
    }
    if (self->completion_rows != NULL) {
        g_ptr_array_unref(self->completion_rows);
        self->completion_rows = NULL;
    }
    detach_external_popup(self, &self->completion_popup);
    detach_external_popup(self, &self->popup);
    detach_external_popup(self, &self->signature_popup);
    self->completion_detail = NULL;
    self->completion_popup = NULL;
    self->completion_scroll = NULL;
    self->completion_list = NULL;
    self->popup = NULL;
    self->hover_links = NULL;
    cancel_hover_hide(self);
    self->signature_popup = NULL;
    self->signature_label = NULL;
    g_clear_pointer(&self->signature_text, g_free);
    self->breadcrumb = NULL;
    self->completion_detail = NULL;
    if (self->inlay_hints != NULL) {
        g_ptr_array_unref(self->inlay_hints);
        self->inlay_hints = NULL;
    }
    if (self->code_lenses != NULL) {
        g_ptr_array_unref(self->code_lenses);
        self->code_lenses = NULL;
    }
    if (self->fold_ranges != NULL) {
        g_array_unref(self->fold_ranges);
        self->fold_ranges = NULL;
    }
    if (self->diag_marks != NULL) {
        g_ptr_array_unref(self->diag_marks);
        self->diag_marks = NULL;
    }
    if (self->extra_cursors != NULL) {
        g_array_unref(self->extra_cursors);
        self->extra_cursors = NULL;
    }
    if (self->extra_cursor_widgets != NULL) {
        g_ptr_array_unref(self->extra_cursor_widgets);
        self->extra_cursor_widgets = NULL;
    }
    if (self->snippet_stops != NULL) {
        g_ptr_array_unref(self->snippet_stops);
        self->snippet_stops = NULL;
    }
    self->snippet_exit_mark = NULL;
    self->snippet_active = FALSE;
    self->snippet_current_stop = -1;
}

RhEditor *rh_editor_new(const RhSettings *settings) {
    RhEditor *self = g_new0(RhEditor, 1);
    self->root = gtk_overlay_new();
    gtk_widget_add_css_class(self->root, "rh-editor");
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_widget_set_vexpand(content, TRUE);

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

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_text_motion), self);
    g_signal_connect(motion, "leave", G_CALLBACK(on_text_leave), self);
    gtk_widget_add_controller(self->text_view, motion);

    GtkGesture *text_click = gtk_gesture_click_new();
    g_signal_connect(text_click, "pressed", G_CALLBACK(on_text_clicked), self);
    gtk_widget_add_controller(self->text_view,
                              GTK_EVENT_CONTROLLER(text_click));

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(self->scrolled),
                                  self->text_view);
    gtk_box_append(GTK_BOX(content), self->gutter);
    gtk_box_append(GTK_BOX(content), self->scrolled);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(outer, TRUE);
    gtk_widget_set_vexpand(outer, TRUE);
    self->breadcrumb = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(self->breadcrumb), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->breadcrumb), PANGO_ELLIPSIZE_START);
    gtk_widget_set_margin_start(self->breadcrumb, 8);
    gtk_widget_set_margin_end(self->breadcrumb, 8);
    gtk_widget_set_margin_top(self->breadcrumb, 2);
    gtk_widget_set_margin_bottom(self->breadcrumb, 2);
    gtk_widget_add_css_class(self->breadcrumb, "rh-breadcrumb");
    gtk_widget_set_visible(self->breadcrumb, FALSE);
    gtk_box_append(GTK_BOX(outer), self->breadcrumb);
    gtk_box_append(GTK_BOX(outer), content);
    gtk_overlay_set_child(GTK_OVERLAY(self->root), outer);
    GtkGesture *gutter_click = gtk_gesture_click_new();
    g_signal_connect(gutter_click, "pressed", G_CALLBACK(on_gutter_clicked),
                     self);
    gtk_widget_add_controller(self->gutter,
                              GTK_EVENT_CONTROLLER(gutter_click));
    self->diag_marks = g_ptr_array_new_with_free_func(g_free);
    self->fold_ranges = g_array_new(FALSE, FALSE, sizeof(RhEditorFoldRange));
    self->breakpoint_lines = g_array_new(FALSE, FALSE, sizeof(int));
    self->extra_cursors = g_array_new(FALSE, FALSE, sizeof(int));
    self->extra_cursor_widgets = g_ptr_array_new();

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
        self->breadcrumbs_enabled = TRUE;
        self->hover_delay_ms = 450;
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
    cancel_hover_timer(self);
    cancel_hover_hide(self);
    if (self->snippet_stops != NULL) {
        g_ptr_array_unref(self->snippet_stops);
        self->snippet_stops = NULL;
    }
    if (self->completion_entries != NULL) {
        g_ptr_array_unref(self->completion_entries);
        self->completion_entries = NULL;
    }
    if (self->completion_rows != NULL) {
        g_ptr_array_unref(self->completion_rows);
        self->completion_rows = NULL;
    }
    if (self->inlay_hints != NULL) {
        g_ptr_array_unref(self->inlay_hints);
        self->inlay_hints = NULL;
    }
    if (self->code_lenses != NULL) {
        g_ptr_array_unref(self->code_lenses);
        self->code_lenses = NULL;
    }
    if (self->fold_ranges != NULL) {
        g_array_unref(self->fold_ranges);
        self->fold_ranges = NULL;
    }
    if (self->diag_marks != NULL) {
        g_ptr_array_unref(self->diag_marks);
        self->diag_marks = NULL;
    }
    if (self->breakpoint_lines != NULL) {
        g_array_unref(self->breakpoint_lines);
        self->breakpoint_lines = NULL;
    }
    if (self->extra_cursors != NULL) {
        g_array_unref(self->extra_cursors);
        self->extra_cursors = NULL;
    }
    if (self->extra_cursor_widgets != NULL) {
        g_ptr_array_unref(self->extra_cursor_widgets);
        self->extra_cursor_widgets = NULL;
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

void rh_editor_set_edit_callback(RhEditor *self, RhEditorEditFunc cb,
                                 gpointer user_data) {
    self->edit_cb = cb;
    self->edit_user_data = user_data;
}

void rh_editor_set_cursor_callback(RhEditor *self, RhEditorCursorFunc cb,
                                   gpointer user_data) {
    self->cursor_cb = cb;
    self->cursor_user_data = user_data;
}

void rh_editor_set_hover_callback(RhEditor *self, RhEditorHoverFunc cb,
                                  gpointer user_data) {
    self->hover_cb = cb;
    self->hover_user_data = user_data;
    if (cb == NULL) {
        cancel_hover_timer(self);
        self->hover_target_offset = -1;
    }
}

gboolean rh_editor_hover_active_at(const RhEditor *self, int char_offset) {
    return self != NULL && self->hover_target_offset == char_offset;
}

gboolean rh_editor_is_programmatic_edit(const RhEditor *self) {
    return self != NULL && self->programmatic;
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
    self->breadcrumbs_enabled = rh_settings_get_breadcrumbs(settings);
    self->hover_delay_ms = rh_settings_get_hover_delay_ms(settings);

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
    update_breadcrumb(self);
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
    if (self->fold_ranges != NULL) {
        g_array_set_size(self->fold_ranges, 0);
        clear_fold_tags(self);
    }
    rh_editor_clear_inlay_hints(self);
    rh_editor_clear_code_lenses(self);
    update_current_line_tag(self);
    update_bracket_highlight(self);
    update_breadcrumb(self);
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
        update_breadcrumb(self);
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
    gboolean old_programmatic = self->programmatic;
    self->programmatic = TRUE;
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
    self->programmatic = old_programmatic;
    return TRUE;
}

/* Bound hover content to a UTF-8 boundary so popovers stay readable inside
 * small editor panes. */
static char *truncate_utf8_bytes(const char *text, gsize max_bytes) {
    if (text == NULL) {
        return g_strdup("");
    }
    gsize len = strlen(text);
    if (len <= max_bytes) {
        return g_strdup(text);
    }
    gsize cut = max_bytes;
    while (cut > 0 && ((unsigned char)text[cut] & 0xC0) == 0x80) {
        cut--;
    }
    char *prefix = g_strndup(text, cut);
    char *result = g_strconcat(prefix, "\xE2\x80\xA6", NULL);
    g_free(prefix);
    return result;
}

static gboolean on_hover_link_activate(GtkLabel *label, const char *uri,
                                       gpointer user_data) {
    (void)label;
    RhEditor *self = user_data;
    if (self == NULL || uri == NULL) {
        return TRUE;
    }
    const char *value = g_str_has_prefix(uri, "rh-action:")
        ? uri + strlen("rh-action:") : uri;
    int action = atoi(value);
    int anchor = self->hover_anchor_offset;
    rh_editor_hide_popup(self);
    if (action > 0 && self->hover_action_cb != NULL) {
        self->hover_action_cb(self, action, anchor,
                              self->hover_action_data);
    }
    return TRUE;
}

static void on_popup_enter(GtkEventControllerMotion *controller, double x,
                           double y, gpointer user_data) {
    (void)controller;
    (void)x;
    (void)y;
    cancel_hover_hide(user_data);
}

static void on_popup_leave(GtkEventControllerMotion *controller,
                           gpointer user_data) {
    (void)controller;
    RhEditor *self = user_data;
    if (self != NULL && self->popup != NULL &&
        gtk_widget_get_visible(self->popup)) {
        schedule_hover_hide(self, 250);
    }
}

static void show_hover_popup_internal(RhEditor *self, int char_offset,
                                      const char *text, gboolean raw_markup,
                                      gboolean quickfix_mode) {
    if (self == NULL || self->text_view == NULL || self->buffer == NULL ||
        self->root == NULL || text == NULL) {
        return;
    }
    cancel_hover_hide(self);
    rh_editor_hide_signature(self);
    if (self->popup == NULL) {
        self->popup = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(self->popup, "rh-hover");
        gtk_widget_set_halign(self->popup, GTK_ALIGN_START);
        gtk_widget_set_valign(self->popup, GTK_ALIGN_START);
        GtkWidget *label = gtk_label_new("");
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_use_markup(GTK_LABEL(label), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 80);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_widget_set_margin_top(label, 8);
        gtk_widget_set_margin_bottom(label, 4);
        gtk_widget_set_margin_start(label, 10);
        gtk_widget_set_margin_end(label, 10);
        gtk_widget_set_can_target(label, FALSE);
        gtk_box_append(GTK_BOX(self->popup), label);
        GtkWidget *actions = gtk_label_new("");
        gtk_label_set_use_markup(GTK_LABEL(actions), TRUE);
        gtk_label_set_xalign(GTK_LABEL(actions), 0.0f);
        gtk_widget_add_css_class(actions, "rh-hover-links");
        gtk_widget_set_margin_start(actions, 10);
        gtk_widget_set_margin_end(actions, 10);
        gtk_widget_set_margin_bottom(actions, 8);
        g_signal_connect(actions, "activate-link",
                         G_CALLBACK(on_hover_link_activate), self);
        self->hover_links = actions;
        gtk_box_append(GTK_BOX(self->popup), actions);
        GtkEventController *popup_motion = gtk_event_controller_motion_new();
        gtk_event_controller_set_propagation_phase(
            popup_motion, GTK_PHASE_CAPTURE);
        g_signal_connect(popup_motion, "enter", G_CALLBACK(on_popup_enter),
                         self);
        g_signal_connect(popup_motion, "motion", G_CALLBACK(on_popup_enter),
                         self);
        g_signal_connect(popup_motion, "leave", G_CALLBACK(on_popup_leave),
                         self);
        gtk_widget_add_controller(self->popup, popup_motion);
        gtk_overlay_add_overlay(GTK_OVERLAY(popup_layer(self)), self->popup);
        gtk_widget_set_visible(self->popup, FALSE);
    }
    GtkWidget *label = gtk_widget_get_first_child(self->popup);
    if (raw_markup) {
        gtk_label_set_markup(GTK_LABEL(label), text);
    } else {
        char *raw = truncate_utf8_bytes(text, 520);
        char *markup = rh_markdown_to_pango(raw);
        gtk_label_set_markup(GTK_LABEL(label), markup);
        g_free(markup);
        g_free(raw);
    }
    if (self->hover_links != NULL) {
        const char *link_markup = quickfix_mode
            ? "<a href=\"rh-action:3\" title=\"Show Quick Fixes\">"
              "<span foreground=\"#82aaff\" underline=\"single\">"
              "Quick Fix\xE2\x80\xA6</span></a>"
            : "<a href=\"rh-action:1\" title=\"Go to Definition\">"
              "<span foreground=\"#82aaff\" underline=\"single\">"
              "Go to Definition</span></a>"
              "    "
              "<a href=\"rh-action:2\" title=\"Open Declaration\">"
              "<span foreground=\"#82aaff\" underline=\"single\">"
              "Open Declaration</span></a>";
        gtk_label_set_markup(GTK_LABEL(self->hover_links), link_markup);
        gtk_widget_set_visible(self->hover_links, TRUE);
    }
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int anchor_offset = char_offset >= 0 ? MIN(char_offset, count)
                                         : rh_editor_get_cursor_offset(self);
    self->hover_anchor_offset = anchor_offset;
    GtkWidget *hover_layer = popup_layer(self);
    int root_w = gtk_widget_get_width(hover_layer);
    int root_h = gtk_widget_get_height(hover_layer);
    int max_w = root_w > 0 ? MAX(180, MIN(600, root_w - 12)) : 600;
    gtk_label_set_max_width_chars(GTK_LABEL(label), MAX(20, max_w / 7));
    /* gtk_widget_measure() includes CSS margins; zero the placement margins
     * before measuring so repeated shows do not inflate the popup width and
     * drift left. They are restored below with the new coordinates. */
    gtk_widget_set_margin_start(self->popup, 0);
    gtk_widget_set_margin_top(self->popup, 0);
    gtk_widget_set_visible(self->popup, TRUE);
    int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
    gtk_widget_measure(self->popup, GTK_ORIENTATION_HORIZONTAL, -1,
                       &min_w, &nat_w, NULL, NULL);
    gtk_widget_measure(self->popup, GTK_ORIENTATION_VERTICAL, nat_w,
                       &min_h, &nat_h, NULL, NULL);
    if (root_w > 0 && nat_w > root_w - 8) {
        nat_w = MAX(160, root_w - 8);
    }
    int x = 0;
    int y = 0;
    int h = 18;
    editor_offset_to_popup(self, anchor_offset, &x, &y, &h);
    int left = x;
    if (root_w > 0 && left + nat_w > root_w - 4) {
        left = MAX(4, root_w - nat_w - 4);
    }
    int top = y + h + 2;
    if (root_h > 0 && top + nat_h > root_h - 4) {
        if (y - nat_h - 2 >= 4) {
            top = y - nat_h - 2;
        } else {
            top = MAX(4, root_h - nat_h - 4);
        }
    }
    gtk_widget_set_margin_start(self->popup, MAX(0, left));
    gtk_widget_set_margin_top(self->popup, MAX(0, top));
}

void rh_editor_show_popup(RhEditor *self, const char *text) {
    show_hover_popup_internal(self, -1, text, FALSE, FALSE);
}

void rh_editor_show_popup_at(RhEditor *self, int char_offset,
                             const char *text) {
    show_hover_popup_internal(self, char_offset, text, FALSE, FALSE);
}

void rh_editor_show_quickfix_popup_at(RhEditor *self, int char_offset,
                                      const char *markup) {
    show_hover_popup_internal(self, char_offset, markup, TRUE, TRUE);
}

void rh_editor_hide_popup(RhEditor *self) {
    if (self != NULL) {
        cancel_hover_hide(self);
    }
    if (self != NULL && self->popup != NULL) {
        gtk_widget_set_visible(self->popup, FALSE);
    }
    if (self != NULL) {
        rh_editor_set_hover_range(self, -1, -1);
    }
}

void rh_editor_set_hover_range(RhEditor *self, int start_char, int end_char) {
    if (self == NULL || self->buffer == NULL || self->hover_range_tag == NULL) {
        return;
    }
    GtkTextIter all_start;
    GtkTextIter all_end;
    gtk_text_buffer_get_bounds(self->buffer, &all_start, &all_end);
    gtk_text_buffer_remove_tag(self->buffer, self->hover_range_tag,
                               &all_start, &all_end);
    if (start_char < 0 || end_char <= start_char) {
        return;
    }
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int start = MAX(0, MIN(start_char, count));
    int end = MAX(start, MIN(end_char, count));
    if (end <= start) {
        return;
    }
    GtkTextIter a;
    GtkTextIter b;
    gtk_text_buffer_get_iter_at_offset(self->buffer, &a, start);
    gtk_text_buffer_get_iter_at_offset(self->buffer, &b, end);
    gtk_text_buffer_apply_tag(self->buffer, self->hover_range_tag, &a, &b);
}

void rh_editor_set_ctrl_click_callback(RhEditor *self,
                                       RhEditorCtrlClickFunc cb,
                                       gpointer user_data) {
    if (self == NULL) {
        return;
    }
    self->ctrl_click_cb = cb;
    self->ctrl_click_data = user_data;
}

void rh_editor_set_hover_action_callback(RhEditor *self,
                                         RhEditorHoverActionFunc cb,
                                         gpointer user_data) {
    if (self == NULL) {
        return;
    }
    self->hover_action_cb = cb;
    self->hover_action_data = user_data;
}

void rh_editor_hide_signature(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    if (self->signature_popup != NULL) {
        gtk_widget_set_visible(self->signature_popup, FALSE);
    }
    g_clear_pointer(&self->signature_text, g_free);
}

static gboolean signature_cycle(RhEditor *self, int delta) {
    if (self == NULL || self->signature_text == NULL ||
        self->signature_label == NULL || delta == 0) {
        return FALSE;
    }
    char **lines = g_strsplit(self->signature_text, "\n", -1);
    guint n = g_strv_length(lines);
    int active = -1;
    int first = -1;
    int count = 0;
    for (guint i = 0; i < n; i++) {
        gboolean is_sig = FALSE;
        if (strncmp(lines[i], "\xE2\x96\xB8 ", 4) == 0) {
            is_sig = TRUE;
            active = (int)i;
        } else if (strncmp(lines[i], "  ", 2) == 0 && lines[i][2] != '\0' &&
                   lines[i][2] != ' ') {
            is_sig = TRUE;
        }
        if (is_sig) {
            if (first < 0) {
                first = (int)i;
            }
            count++;
        }
    }
    if (count <= 1 || first < 0) {
        g_strfreev(lines);
        return FALSE;
    }
    if (active < 0) {
        active = first;
    }
    int target_pos = 0;
    for (guint i = 0; i < n; i++) {
        gboolean is_sig = (strncmp(lines[i], "\xE2\x96\xB8 ", 4) == 0) ||
            (strncmp(lines[i], "  ", 2) == 0 && lines[i][2] != '\0' &&
             lines[i][2] != ' ');
        if (!is_sig) {
            continue;
        }
        if ((int)i == active) {
            break;
        }
        target_pos++;
    }
    target_pos = (target_pos + delta + count) % count;
    int pos = 0;
    for (guint i = 0; i < n; i++) {
        gboolean is_sig = (strncmp(lines[i], "\xE2\x96\xB8 ", 4) == 0) ||
            (strncmp(lines[i], "  ", 2) == 0 && lines[i][2] != '\0' &&
             lines[i][2] != ' ');
        if (!is_sig) {
            continue;
        }
        char *body = (strncmp(lines[i], "\xE2\x96\xB8 ", 4) == 0)
            ? g_strdup(lines[i] + 4) : g_strdup(lines[i] + 2);
        char *replacement = g_strdup_printf("%s%s",
            pos == target_pos ? "\xE2\x96\xB8 " : "  ", body);
        g_free(lines[i]);
        lines[i] = replacement;
        g_free(body);
        pos++;
    }
    char *next = g_strjoinv("\n", lines);
    g_strfreev(lines);
    g_free(self->signature_text);
    self->signature_text = next;
    gtk_label_set_text(GTK_LABEL(self->signature_label), next);
    return TRUE;
}

void rh_editor_show_signature_at(RhEditor *self, int char_offset,
                                 const char *text) {
    if (self == NULL || self->root == NULL || self->buffer == NULL ||
        self->text_view == NULL) {
        return;
    }
    if (text == NULL || text[0] == '\0') {
        rh_editor_hide_signature(self);
        return;
    }
    rh_editor_hide_popup(self);
    if (self->signature_popup == NULL) {
        self->signature_popup = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(self->signature_popup, "rh-hover");
        gtk_widget_set_halign(self->signature_popup, GTK_ALIGN_START);
        gtk_widget_set_valign(self->signature_popup, GTK_ALIGN_START);
        gtk_widget_set_can_target(self->signature_popup, FALSE);
        self->signature_label = gtk_label_new("");
        gtk_label_set_wrap(GTK_LABEL(self->signature_label), TRUE);
        gtk_label_set_xalign(GTK_LABEL(self->signature_label), 0.0f);
        gtk_widget_set_margin_top(self->signature_label, 5);
        gtk_widget_set_margin_bottom(self->signature_label, 5);
        gtk_widget_set_margin_start(self->signature_label, 8);
        gtk_widget_set_margin_end(self->signature_label, 8);
        gtk_widget_set_can_target(self->signature_label, FALSE);
        gtk_box_append(GTK_BOX(self->signature_popup), self->signature_label);
        gtk_overlay_add_overlay(GTK_OVERLAY(popup_layer(self)),
                                self->signature_popup);
        gtk_widget_set_visible(self->signature_popup, FALSE);
    }
    g_free(self->signature_text);
    self->signature_text = g_strdup(text);
    gtk_label_set_text(GTK_LABEL(self->signature_label), text);
    GtkWidget *sig_layer = popup_layer(self);
    int root_w = gtk_widget_get_width(sig_layer);
    int root_h = gtk_widget_get_height(sig_layer);
    int max_w = root_w > 0 ? MAX(180, MIN(620, root_w - 12)) : 620;
    gtk_label_set_max_width_chars(GTK_LABEL(self->signature_label),
                                  MAX(24, max_w / 7));
    gtk_widget_set_visible(self->signature_popup, TRUE);
    int min_w = 0, nat_w = 0, min_h = 0, nat_h = 0;
    gtk_widget_measure(self->signature_popup, GTK_ORIENTATION_HORIZONTAL, -1,
                       &min_w, &nat_w, NULL, NULL);
    gtk_widget_measure(self->signature_popup, GTK_ORIENTATION_VERTICAL, nat_w,
                       &min_h, &nat_h, NULL, NULL);
    int count = gtk_text_buffer_get_char_count(self->buffer);
    int offset = char_offset >= 0 ? MIN(char_offset, count)
                                  : rh_editor_get_cursor_offset(self);
    int x = 0;
    int y = 0;
    int h = 18;
    editor_offset_to_popup(self, offset, &x, &y, &h);
    int left = x;
    if (root_w > 0 && left + nat_w > root_w - 4) {
        left = MAX(4, root_w - nat_w - 4);
    }
    int top = y + h + 2;
    if (root_h > 0 && top + nat_h > root_h - 4) {
        top = y - nat_h - 2 >= 4 ? y - nat_h - 2
                                 : MAX(4, root_h - nat_h - 4);
    }
    gtk_widget_set_margin_start(self->signature_popup, MAX(0, left));
    gtk_widget_set_margin_top(self->signature_popup, MAX(0, top));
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

/* ---- breadcrumbs ------------------------------------------------------ */

static void update_breadcrumb(RhEditor *self) {
    if (self == NULL || self->breadcrumb == NULL) {
        return;
    }
    if (!self->breadcrumbs_enabled || !self->java_source ||
        self->buffer == NULL) {
        gtk_widget_set_visible(self->breadcrumb, FALSE);
        return;
    }
    char *text = rh_editor_get_text(self, NULL);
    int cursor = rh_editor_get_cursor_offset(self);
    char *path = rh_java_enclosing_path(text != NULL ? text : "", cursor);
    g_free(text);
    if (path == NULL || path[0] == '\0') {
        gtk_label_set_text(GTK_LABEL(self->breadcrumb), "");
        gtk_widget_set_visible(self->breadcrumb, FALSE);
    } else {
        gtk_label_set_text(GTK_LABEL(self->breadcrumb), path);
        gtk_widget_set_visible(self->breadcrumb, TRUE);
    }
    g_free(path);
}

/* ---- overlay hints / code lenses ------------------------------------- */

static void clear_overlay_array(RhEditor *self, GPtrArray **slots) {
    if (self == NULL || slots == NULL || *slots == NULL) {
        return;
    }
    GPtrArray *arr = *slots;
    for (guint i = 0; i < arr->len; i++) {
        OverlayEntry *entry = g_ptr_array_index(arr, i);
        if (entry != NULL && entry->widget != NULL) {
            if (gtk_widget_get_parent(entry->widget) != NULL) {
                gtk_widget_unparent(entry->widget);
            }
            entry->widget = NULL;
        }
    }
    g_ptr_array_unref(arr);
    *slots = NULL;
}

static void position_overlay_array(RhEditor *self, GPtrArray *entries,
                                   gboolean right_align) {
    if (self == NULL || entries == NULL || self->root == NULL) {
        return;
    }
    int root_w = gtk_widget_get_width(self->root);
    for (guint i = 0; i < entries->len; i++) {
        OverlayEntry *entry = g_ptr_array_index(entries, i);
        if (entry == NULL || entry->widget == NULL) {
            continue;
        }
        int x = 0, y = 0, h = 18;
        editor_offset_to_overlay(self, entry->char_offset, &x, &y, &h);
        if (right_align && root_w > 0) {
            int min_w = 0, nat_w = 0;
            gtk_widget_measure(entry->widget, GTK_ORIENTATION_HORIZONTAL, -1,
                               &min_w, &nat_w, NULL, NULL);
            x = MAX(4, root_w - nat_w - 14);
        }
        gtk_widget_set_margin_start(entry->widget, MAX(0, x));
        gtk_widget_set_margin_top(entry->widget, MAX(0, y));
    }
}

static void reposition_overlays(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    position_overlay_array(self, self->inlay_hints, FALSE);
    position_overlay_array(self, self->code_lenses, TRUE);
}

void rh_editor_clear_inlay_hints(RhEditor *self) {
    clear_overlay_array(self, self != NULL ? &self->inlay_hints : NULL);
}

void rh_editor_set_inlay_hints(RhEditor *self,
                               const RhEditorInlayHint *hints, guint n_hints) {
    if (self == NULL || self->root == NULL) {
        return;
    }
    rh_editor_clear_inlay_hints(self);
    if (hints == NULL || n_hints == 0) {
        return;
    }
    GPtrArray *arr = g_ptr_array_new_with_free_func(overlay_entry_free);
    for (guint i = 0; i < n_hints; i++) {
        if (hints[i].label == NULL || hints[i].label[0] == '\0') {
            continue;
        }
        OverlayEntry *entry = g_new0(OverlayEntry, 1);
        entry->char_offset = hints[i].char_offset;
        entry->label = g_strdup(hints[i].label);
        entry->widget = gtk_label_new(entry->label);
        gtk_widget_add_css_class(entry->widget, "rh-inlay-hint");
        gtk_widget_set_halign(entry->widget, GTK_ALIGN_START);
        gtk_widget_set_valign(entry->widget, GTK_ALIGN_START);
        gtk_widget_set_can_target(entry->widget, FALSE);
        gtk_widget_set_margin_start(entry->widget, 2);
        gtk_overlay_add_overlay(GTK_OVERLAY(self->root), entry->widget);
        g_ptr_array_add(arr, entry);
    }
    self->inlay_hints = arr;
    position_overlay_array(self, arr, FALSE);
}

static void on_lens_clicked(GtkGestureClick *gesture, int n_press, double x,
                            double y, gpointer user_data) {
    (void)n_press;
    (void)x;
    (void)y;
    RhEditor *self = user_data;
    GtkWidget *widget = gtk_event_controller_get_widget(
        GTK_EVENT_CONTROLLER(gesture));
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget),
                                                  "rh-lens-index")) - 1;
    if (self != NULL && index >= 0 && self->lens_activate_cb != NULL) {
        self->lens_activate_cb(self, index, self->lens_activate_data);
    }
}

void rh_editor_clear_code_lenses(RhEditor *self) {
    clear_overlay_array(self, self != NULL ? &self->code_lenses : NULL);
    if (self != NULL) {
        self->lens_activate_cb = NULL;
        self->lens_activate_data = NULL;
    }
}

void rh_editor_set_code_lenses(RhEditor *self, const RhEditorCodeLens *lenses,
                               guint n_lenses,
                               RhEditorLensActivateFunc on_activate,
                               gpointer user_data) {
    if (self == NULL || self->root == NULL) {
        return;
    }
    rh_editor_clear_code_lenses(self);
    if (lenses == NULL || n_lenses == 0) {
        return;
    }
    self->lens_activate_cb = on_activate;
    self->lens_activate_data = user_data;
    GPtrArray *arr = g_ptr_array_new_with_free_func(overlay_entry_free);
    for (guint i = 0; i < n_lenses; i++) {
        if (lenses[i].label == NULL || lenses[i].label[0] == '\0') {
            continue;
        }
        OverlayEntry *entry = g_new0(OverlayEntry, 1);
        entry->char_offset = lenses[i].char_offset;
        entry->index = (int)i;
        entry->label = g_strdup(lenses[i].label);
        entry->widget = gtk_label_new(entry->label);
        gtk_widget_add_css_class(entry->widget, "rh-code-lens");
        gtk_widget_set_halign(entry->widget, GTK_ALIGN_START);
        gtk_widget_set_valign(entry->widget, GTK_ALIGN_START);
        gtk_widget_set_can_target(entry->widget, TRUE);
        g_object_set_data(G_OBJECT(entry->widget), "rh-lens-index",
                          GINT_TO_POINTER((int)i + 1));
        GtkGesture *click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click),
                                      GDK_BUTTON_PRIMARY);
        g_signal_connect(click, "released", G_CALLBACK(on_lens_clicked), self);
        gtk_widget_add_controller(entry->widget, GTK_EVENT_CONTROLLER(click));
        gtk_overlay_add_overlay(GTK_OVERLAY(self->root), entry->widget);
        g_ptr_array_add(arr, entry);
    }
    self->code_lenses = arr;
    position_overlay_array(self, arr, TRUE);
}

/* ---- code folding ----------------------------------------------------- */

static void clear_fold_tags(RhEditor *self) {
    if (self == NULL || self->buffer == NULL || self->fold_tag == NULL) {
        return;
    }
    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(self->buffer, &start, &end);
    gtk_text_buffer_remove_tag(self->buffer, self->fold_tag, &start, &end);
}

static void apply_fold_tags(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    clear_fold_tags(self);
    if (self->fold_ranges == NULL || self->fold_tag == NULL) {
        return;
    }
    int lines = gtk_text_buffer_get_line_count(self->buffer);
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        if (!fr->folded || fr->end_line <= fr->start_line) {
            continue;
        }
        int first_hidden = fr->start_line + 1;
        if (first_hidden >= lines) {
            continue;
        }
        GtkTextIter start;
        GtkTextIter end;
        gtk_text_buffer_get_iter_at_line(self->buffer, &start, first_hidden);
        if (fr->end_line + 1 < lines) {
            gtk_text_buffer_get_iter_at_line(self->buffer, &end,
                                             fr->end_line + 1);
        } else {
            gtk_text_buffer_get_end_iter(self->buffer, &end);
        }
        if (gtk_text_iter_compare(&start, &end) < 0) {
            gtk_text_buffer_apply_tag(self->buffer, self->fold_tag, &start,
                                      &end);
        }
    }
    /* Never leave the caret inside hidden text. */
    if (self->fold_ranges->len > 0) {
        GtkTextIter cursor;
        gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                         gtk_text_buffer_get_insert(self->buffer));
        int line = gtk_text_iter_get_line(&cursor);
        for (guint i = 0; i < self->fold_ranges->len; i++) {
            RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                                   RhEditorFoldRange, i);
            if (fr->folded && line > fr->start_line && line <= fr->end_line) {
                GtkTextIter target;
                gtk_text_buffer_get_iter_at_line(self->buffer, &target,
                                                 fr->start_line);
                gtk_text_buffer_place_cursor(self->buffer, &target);
                break;
            }
        }
    }
    schedule_gutter_redraw(self);
}

static void reset_folds_on_edit(RhEditor *self) {
    if (self == NULL || self->fold_ranges == NULL || self->fold_ranges->len == 0) {
        return;
    }
    gboolean had_folded = FALSE;
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        if (fr->folded) {
            fr->folded = FALSE;
            had_folded = TRUE;
        }
    }
    if (had_folded) {
        clear_fold_tags(self);
        schedule_gutter_redraw(self);
    }
}

void rh_editor_set_folding_ranges(RhEditor *self,
                                  const RhEditorFoldRange *ranges,
                                  guint n_ranges) {
    if (self == NULL) {
        return;
    }
    if (self->fold_ranges == NULL) {
        self->fold_ranges = g_array_new(FALSE, FALSE,
                                        sizeof(RhEditorFoldRange));
    }
    GArray *old = self->fold_ranges;
    GArray *next = g_array_new(FALSE, FALSE, sizeof(RhEditorFoldRange));
    if (ranges != NULL) {
        for (guint i = 0; i < n_ranges; i++) {
            if (ranges[i].end_line <= ranges[i].start_line ||
                ranges[i].start_line < 0) {
                continue;
            }
            RhEditorFoldRange copy = ranges[i];
            if (old != NULL) {
                for (guint j = 0; j < old->len; j++) {
                    RhEditorFoldRange *prev = &g_array_index(
                        old, RhEditorFoldRange, j);
                    if (prev->start_line == copy.start_line &&
                        prev->end_line == copy.end_line) {
                        copy.folded = prev->folded;
                        break;
                    }
                }
            }
            g_array_append_val(next, copy);
        }
    }
    self->fold_ranges = next;
    g_array_unref(old);
    apply_fold_tags(self);
    gtk_widget_queue_draw(self->gutter);
}

static int fold_range_index_at_line(RhEditor *self, int line0) {
    if (self == NULL || self->fold_ranges == NULL) {
        return -1;
    }
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        if (fr->start_line == line0) {
            return (int)i;
        }
    }
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        if (fr->folded && line0 > fr->start_line && line0 <= fr->end_line) {
            return (int)i;
        }
    }
    return -1;
}

gboolean rh_editor_fold_at_line(RhEditor *self, int line) {
    if (self == NULL || line < 0) {
        return FALSE;
    }
    int idx = fold_range_index_at_line(self, line);
    if (idx < 0) {
        return FALSE;
    }
    RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                           RhEditorFoldRange, (guint)idx);
    fr->folded = !fr->folded;
    apply_fold_tags(self);
    gtk_widget_queue_draw(self->gutter);
    return TRUE;
}

void rh_editor_toggle_fold_at_cursor(RhEditor *self) {
    if (self == NULL || self->buffer == NULL) {
        return;
    }
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(self->buffer, &cursor,
                                     gtk_text_buffer_get_insert(self->buffer));
    int line = gtk_text_iter_get_line(&cursor);
    if (!rh_editor_fold_at_line(self, line)) {
        rh_editor_fold_at_line(self, line - 1);
    }
}

void rh_editor_fold_all(RhEditor *self) {
    if (self == NULL || self->fold_ranges == NULL) {
        return;
    }
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        if (fr->end_line > fr->start_line) {
            fr->folded = TRUE;
        }
    }
    apply_fold_tags(self);
    gtk_widget_queue_draw(self->gutter);
}

void rh_editor_unfold_all(RhEditor *self) {
    if (self == NULL || self->fold_ranges == NULL) {
        return;
    }
    for (guint i = 0; i < self->fold_ranges->len; i++) {
        RhEditorFoldRange *fr = &g_array_index(self->fold_ranges,
                                               RhEditorFoldRange, i);
        fr->folded = FALSE;
    }
    apply_fold_tags(self);
    gtk_widget_queue_draw(self->gutter);
}

void rh_editor_set_breakpoints(RhEditor *self, const int *lines0,
                               guint n_lines) {
    if (self == NULL) {
        return;
    }
    if (self->breakpoint_lines == NULL) {
        self->breakpoint_lines = g_array_new(FALSE, FALSE, sizeof(int));
    }
    g_array_set_size(self->breakpoint_lines, 0);
    if (lines0 != NULL) {
        for (guint i = 0; i < n_lines; i++) {
            if (lines0[i] >= 0) {
                g_array_append_val(self->breakpoint_lines, lines0[i]);
            }
        }
    }
    if (self->gutter != NULL) {
        gtk_widget_queue_draw(self->gutter);
    }
}

/* ---- multi-cursor editing --------------------------------------------- */

static gint compare_ints(gconstpointer a, gconstpointer b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    return ia - ib;
}

static void clear_extra_cursor_widgets(RhEditor *self) {
    if (self == NULL || self->extra_cursor_widgets == NULL) {
        return;
    }
    for (guint i = 0; i < self->extra_cursor_widgets->len; i++) {
        GtkWidget *widget = g_ptr_array_index(self->extra_cursor_widgets, i);
        if (widget != NULL && gtk_widget_get_parent(widget) != NULL) {
            gtk_widget_unparent(widget);
        }
    }
    g_ptr_array_set_size(self->extra_cursor_widgets, 0);
}

static void clear_extra_cursors(RhEditor *self) {
    if (self == NULL || self->extra_cursors == NULL) {
        return;
    }
    if (self->extra_cursors->len > 0) {
        g_array_set_size(self->extra_cursors, 0);
    }
    clear_extra_cursor_widgets(self);
}

static void position_extra_cursor_widgets(RhEditor *self) {
    if (self == NULL || self->extra_cursors == NULL ||
        self->extra_cursor_widgets == NULL) {
        return;
    }
    guint count = MIN(self->extra_cursors->len,
                      self->extra_cursor_widgets->len);
    for (guint i = 0; i < count; i++) {
        GtkWidget *widget = g_ptr_array_index(self->extra_cursor_widgets, i);
        int offset = g_array_index(self->extra_cursors, int, i);
        int x = 0, y = 0, h = 18;
        editor_offset_to_overlay(self, offset, &x, &y, &h);
        gtk_widget_set_margin_start(widget, MAX(0, x));
        gtk_widget_set_margin_top(widget, MAX(0, y));
    }
}

static void reposition_extra_cursor_overlays(RhEditor *self) {
    position_extra_cursor_widgets(self);
}

static void refresh_extra_cursor_overlays(RhEditor *self) {
    if (self == NULL || self->root == NULL) {
        return;
    }
    clear_extra_cursor_widgets(self);
    if (self->extra_cursors == NULL || self->extra_cursors->len == 0) {
        return;
    }
    for (guint i = 0; i < self->extra_cursors->len; i++) {
        GtkWidget *cursor = gtk_label_new("▏");
        gtk_widget_add_css_class(cursor, "rh-multi-cursor");
        gtk_widget_set_halign(cursor, GTK_ALIGN_START);
        gtk_widget_set_valign(cursor, GTK_ALIGN_START);
        gtk_widget_set_can_target(cursor, FALSE);
        gtk_overlay_add_overlay(GTK_OVERLAY(self->root), cursor);
        g_ptr_array_add(self->extra_cursor_widgets, cursor);
    }
    position_extra_cursor_widgets(self);
}

void rh_editor_clear_extra_cursors(RhEditor *self) {
    if (self == NULL) {
        return;
    }
    clear_extra_cursors(self);
}

static void add_cursor_vertical(RhEditor *self, int direction) {
    if (self == NULL || self->buffer == NULL || self->extra_cursors == NULL ||
        (direction != 1 && direction != -1)) {
        return;
    }
    int total_lines = gtk_text_buffer_get_line_count(self->buffer);
    if (total_lines <= 1) {
        return;
    }
    GArray *sources = g_array_new(FALSE, FALSE, sizeof(int));
    int primary = rh_editor_get_cursor_offset(self);
    g_array_append_val(sources, primary);
    for (guint i = 0; i < self->extra_cursors->len; i++) {
        int p = g_array_index(self->extra_cursors, int, i);
        g_array_append_val(sources, p);
    }
    GArray *targets = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < sources->len; i++) {
        int pos = g_array_index(sources, int, i);
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_offset(self->buffer, &iter, pos);
        int line = gtk_text_iter_get_line(&iter);
        int column = gtk_text_iter_get_line_offset(&iter);
        int target_line = line + direction;
        if (target_line < 0 || target_line >= total_lines) {
            continue;
        }
        GtkTextIter target;
        gtk_text_buffer_get_iter_at_line(self->buffer, &target, target_line);
        GtkTextIter line_end = target;
        if (!gtk_text_iter_ends_line(&line_end)) {
            gtk_text_iter_forward_to_line_end(&line_end);
        }
        int line_len = gtk_text_iter_get_line_offset(&line_end);
        gtk_text_iter_set_line_offset(&target, MIN(column, line_len));
        int target_offset = gtk_text_iter_get_offset(&target);
        if (target_offset == primary) {
            continue;
        }
        gboolean exists = FALSE;
        for (guint j = 0; j < self->extra_cursors->len; j++) {
            if ((int)g_array_index(self->extra_cursors, int, j) ==
                target_offset) {
                exists = TRUE;
                break;
            }
        }
        for (guint j = 0; j < targets->len && !exists; j++) {
            if ((int)g_array_index(targets, int, j) == target_offset) {
                exists = TRUE;
            }
        }
        if (!exists) {
            g_array_append_val(targets, target_offset);
        }
    }
    if (targets->len > 0) {
        for (guint i = 0; i < targets->len; i++) {
            int offset = g_array_index(targets, int, i);
            g_array_append_val(self->extra_cursors, offset);
        }
        refresh_extra_cursor_overlays(self);
    }
    g_array_free(targets, TRUE);
    g_array_free(sources, TRUE);
}

void rh_editor_add_cursor_above(RhEditor *self) {
    add_cursor_vertical(self, -1);
}

void rh_editor_add_cursor_below(RhEditor *self) {
    add_cursor_vertical(self, 1);
}

static gboolean apply_multi_cursor_edit(RhEditor *self, int op,
                                        const char *insert_text) {
    if (self == NULL || self->buffer == NULL || self->extra_cursors == NULL) {
        return FALSE;
    }
    char *text = rh_editor_get_text(self, NULL);
    if (text == NULL) {
        return FALSE;
    }
    int primary = rh_editor_get_cursor_offset(self);
    GArray *positions = g_array_new(FALSE, FALSE, sizeof(int));
    g_array_append_val(positions, primary);
    for (guint i = 0; i < self->extra_cursors->len; i++) {
        int pos = g_array_index(self->extra_cursors, int, i);
        g_array_append_val(positions, pos);
    }
    g_array_sort(positions, compare_ints);
    int *unique = g_new0(int, positions->len);
    guint n_unique = 0;
    int primary_unique = 0;
    for (guint i = 0; i < positions->len; i++) {
        int p = g_array_index(positions, int, i);
        if (n_unique == 0 || unique[n_unique - 1] != p) {
            unique[n_unique++] = p;
        }
        if (p == primary) {
            int idx = 0;
            while (idx < (int)n_unique && unique[idx] != primary) {
                idx++;
            }
            primary_unique = idx;
        }
    }
    int *next_positions = g_new0(int, n_unique);
    char *next_text = NULL;
    if (op == 0) {
        next_text = rh_multicursor_insert(text, unique, n_unique,
                                          insert_text, next_positions);
    } else if (op == 1) {
        next_text = rh_multicursor_backspace(text, unique, n_unique,
                                             next_positions);
    } else {
        next_text = rh_multicursor_delete(text, unique, n_unique,
                                          next_positions);
    }
    int old_count = (int)g_utf8_strlen(text, -1);
    self->multi_cursor_applying = TRUE;
    rh_editor_replace_range(self, 0, old_count, next_text);
    int new_primary = next_positions[primary_unique];
    rh_editor_set_cursor_offset(self, new_primary);
    g_array_set_size(self->extra_cursors, 0);
    for (guint i = 0; i < n_unique; i++) {
        if ((int)i != primary_unique) {
            int p = next_positions[i];
            g_array_append_val(self->extra_cursors, p);
        }
    }
    self->multi_cursor_applying = FALSE;
    refresh_extra_cursor_overlays(self);
    g_free(next_positions);
    g_free(unique);
    g_array_free(positions, TRUE);
    g_free(next_text);
    g_free(text);
    return TRUE;
}

static gboolean multi_cursor_key(RhEditor *self, guint keyval,
                                 GdkModifierType state) {
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) != 0) {
        clear_extra_cursors(self);
        return FALSE;
    }
    if (keyval == GDK_KEY_Escape) {
        clear_extra_cursors(self);
        return TRUE;
    }
    if (keyval == GDK_KEY_BackSpace) {
        return apply_multi_cursor_edit(self, 1, NULL);
    }
    if (keyval == GDK_KEY_Delete) {
        return apply_multi_cursor_edit(self, 2, NULL);
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        return apply_multi_cursor_edit(self, 0, "\n");
    }
    if (keyval == GDK_KEY_Tab) {
        char spaces[32];
        int count = MIN(self->insert_spaces ? MAX(1, self->tab_width) : 4, 31);
        if (self->insert_spaces) {
            for (int i = 0; i < count; i++) {
                spaces[i] = ' ';
            }
        } else {
            spaces[0] = '\t';
            count = 1;
        }
        spaces[count] = '\0';
        return apply_multi_cursor_edit(self, 0, spaces);
    }
    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ||
        keyval == GDK_KEY_Up || keyval == GDK_KEY_Down ||
        keyval == GDK_KEY_Home || keyval == GDK_KEY_End ||
        keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down) {
        clear_extra_cursors(self);
        return FALSE;
    }
    gunichar ch = gdk_keyval_to_unicode(keyval);
    if (ch >= 0x20 && ch != 0x7f) {
        char buf[8];
        int len = g_unichar_to_utf8(ch, buf);
        buf[len] = '\0';
        return apply_multi_cursor_edit(self, 0, buf);
    }
    return FALSE;
}
