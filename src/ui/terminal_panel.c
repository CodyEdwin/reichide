/*
 * reichide/ui/terminal_panel.c — libvterm-backed GTK4 terminal widget.
 *
 * Rendering draws the visible screen (or scrollback rows when scrolled up)
 * in one Cairo snapshot using grouped attribute runs. Input is translated to
 * libvterm keyboard sequences and flushed to the PTY; PTY output is fed to
 * libvterm on the main loop and damage callbacks request redraws.
 */
#include "reichide/ui/terminal_panel.h"

#include "reichide/core/pty.h"
#include "reichide/core/util.h"

#include <errno.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>
#include <sys/wait.h>
#include <vterm.h>

#define TERM_PAD 6
#define TERM_SCROLLBACK_MAX 1000

typedef struct {
    VTermScreenCell *cells;
    int count;
} ScrollLine;

typedef struct _RhTermView RhTermView;
typedef struct _RhTermViewClass RhTermViewClass;

struct _RhTermView {
    GtkWidget parent_instance;
    struct _RhTerminalPanel *panel;
    VTerm *vt;
    VTermState *state;
    VTermScreen *screen;
    int rows;
    int cols;
    int cell_w;
    int cell_h;
    PangoFontDescription *font_desc[4]; /* normal, bold, italic, bold-italic */
    GPtrArray *scrollback; /* ScrollLine* */
    int scroll_offset;
    gboolean cursor_visible;
    double default_fg[3];
    double default_bg[3];
};

struct _RhTermViewClass {
    GtkWidgetClass parent_class;
};

struct _RhTerminalPanel {
    GtkWidget *root;
    GtkWidget *status_label;
    RhTermView *view;
    RhPty *pty;
    guint io_source;
    char *cwd;
    gboolean running;
    RhTerminalPanelFocusFunc focus_callback;
    gpointer focus_data;
};

G_DEFINE_TYPE(RhTermView, rh_term_view, GTK_TYPE_WIDGET)

#define RH_TERM_VIEW(obj) ((RhTermView *)(obj))

static void term_view_reset_scrollback(RhTermView *self);
static void term_view_update_size(RhTermView *self);

/* ---- scrollback ------------------------------------------------------- */

static void scroll_line_free(gpointer data) {
    ScrollLine *line = data;
    if (line == NULL) {
        return;
    }
    g_free(line->cells);
    g_free(line);
}

static void term_view_reset_scrollback(RhTermView *self) {
    if (self->scrollback != NULL) {
        g_ptr_array_set_size(self->scrollback, 0);
    }
    self->scroll_offset = 0;
}

static int on_sb_pushline(int cols, const VTermScreenCell *cells,
                          void *user) {
    RhTermView *self = user;
    if (self == NULL || self->scrollback == NULL) {
        return 1;
    }
    ScrollLine *line = g_new0(ScrollLine, 1);
    line->count = cols;
    line->cells = g_new0(VTermScreenCell, (gsize)cols);
    if (cells != NULL && cols > 0) {
        memcpy(line->cells, cells, sizeof(VTermScreenCell) * (gsize)cols);
    }
    g_ptr_array_add(self->scrollback, line);
    if (self->scrollback->len > TERM_SCROLLBACK_MAX) {
        g_ptr_array_remove_index(self->scrollback, 0);
    }
    if (self->scroll_offset > 0) {
        self->scroll_offset++;
    }
    if (self->scroll_offset > (int)self->scrollback->len) {
        self->scroll_offset = (int)self->scrollback->len;
    }
    return 1;
}

static int on_sb_popline(int cols, VTermScreenCell *cells, void *user) {
    RhTermView *self = user;
    if (self == NULL || self->scrollback == NULL ||
        self->scrollback->len == 0) {
        return 0;
    }
    ScrollLine *line = g_ptr_array_steal_index(
        self->scrollback, self->scrollback->len - 1);
    memset(cells, 0, sizeof(VTermScreenCell) * (gsize)cols);
    int copy = MIN(cols, line->count);
    memcpy(cells, line->cells, sizeof(VTermScreenCell) * (gsize)copy);
    for (int i = copy; i < cols; i++) {
        cells[i].bg.type = VTERM_COLOR_DEFAULT_BG;
        cells[i].fg.type = VTERM_COLOR_DEFAULT_FG;
        cells[i].width = 1;
    }
    scroll_line_free(line);
    if (self->scroll_offset > (int)self->scrollback->len) {
        self->scroll_offset = (int)self->scrollback->len;
    }
    return 1;
}

static int on_sb_clear(void *user) {
    RhTermView *self = user;
    if (self != NULL) {
        term_view_reset_scrollback(self);
    }
    return 1;
}

static int on_screen_damage(VTermRect rect, void *user) {
    (void)rect;
    RhTermView *self = user;
    if (self != NULL) {
        gtk_widget_queue_draw(GTK_WIDGET(self));
    }
    return 1;
}

static int on_screen_movecursor(VTermPos pos, VTermPos oldpos, int visible,
                                void *user) {
    (void)pos;
    (void)oldpos;
    RhTermView *self = user;
    if (self != NULL) {
        self->cursor_visible = visible != 0;
        gtk_widget_queue_draw(GTK_WIDGET(self));
    }
    return 1;
}

static int on_screen_settermprop(VTermProp prop, VTermValue *val, void *user) {
    RhTermView *self = user;
    if (self != NULL && prop == VTERM_PROP_CURSORVISIBLE && val != NULL) {
        self->cursor_visible = val->boolean != 0;
        gtk_widget_queue_draw(GTK_WIDGET(self));
    }
    return 1;
}

/* ---- coloring --------------------------------------------------------- */

static void color_to_rgb(RhTermView *self, const VTermColor *color,
                         gboolean background, double out[3]) {
    VTermColor copy = *color;
    if ((background && VTERM_COLOR_IS_DEFAULT_BG(&copy)) ||
        (!background && VTERM_COLOR_IS_DEFAULT_FG(&copy))) {
        const double *base = background ? self->default_bg : self->default_fg;
        out[0] = base[0];
        out[1] = base[1];
        out[2] = base[2];
        return;
    }
    vterm_screen_convert_color_to_rgb(self->screen, &copy);
    out[0] = copy.rgb.red / 255.0;
    out[1] = copy.rgb.green / 255.0;
    out[2] = copy.rgb.blue / 255.0;
}

typedef struct {
    double fg[3];
    double bg[3];
    gboolean bold;
    gboolean italic;
    gboolean underline;
    gboolean strike;
} DrawStyle;

static void style_from_cell(RhTermView *self, const VTermScreenCell *cell,
                            DrawStyle *style) {
    color_to_rgb(self, &cell->fg, FALSE, style->fg);
    color_to_rgb(self, &cell->bg, TRUE, style->bg);
    if (cell->attrs.reverse) {
        double tmp[3];
        memcpy(tmp, style->fg, sizeof(tmp));
        memcpy(style->fg, style->bg, sizeof(tmp));
        memcpy(style->bg, tmp, sizeof(tmp));
    }
    style->bold = cell->attrs.bold != 0;
    style->italic = cell->attrs.italic != 0;
    style->underline = cell->attrs.underline != 0;
    style->strike = cell->attrs.strike != 0;
}

static gboolean style_equal(const DrawStyle *a, const DrawStyle *b) {
    return a->bold == b->bold && a->italic == b->italic &&
           a->underline == b->underline && a->strike == b->strike &&
           fabs(a->fg[0] - b->fg[0]) < 0.001 &&
           fabs(a->fg[1] - b->fg[1]) < 0.001 &&
           fabs(a->fg[2] - b->fg[2]) < 0.001 &&
           fabs(a->bg[0] - b->bg[0]) < 0.001 &&
           fabs(a->bg[1] - b->bg[1]) < 0.001 &&
           fabs(a->bg[2] - b->bg[2]) < 0.001;
}

static gboolean color_is_default_bg(RhTermView *self, const double rgb[3]) {
    return fabs(rgb[0] - self->default_bg[0]) < 0.001 &&
           fabs(rgb[1] - self->default_bg[1]) < 0.001 &&
           fabs(rgb[2] - self->default_bg[2]) < 0.001;
}

static void append_cell_text(GString *text, const VTermScreenCell *cell) {
    if (cell->width == 0) {
        return;
    }
    if (cell->chars[0] == 0) {
        for (int i = 0; i < cell->width; i++) {
            g_string_append_c(text, ' ');
        }
        return;
    }
    for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell->chars[i] != 0; i++) {
        char encoded[8];
        int len = g_unichar_to_utf8(cell->chars[i], encoded);
        g_string_append_len(text, encoded, len);
    }
}

static void draw_line(RhTermView *self, cairo_t *cr,
                      const VTermScreenCell *line, int row, int cols,
                      PangoLayout *layout) {
    int col = 0;
    while (col < cols) {
        DrawStyle style;
        style_from_cell(self, &line[col], &style);
        int start = col;
        GString *text = g_string_new(NULL);
        int width_cols = 0;
        while (col < cols) {
            DrawStyle next;
            style_from_cell(self, &line[col], &next);
            if (col > start && !style_equal(&style, &next)) {
                break;
            }
            int advance = line[col].width > 0 ? line[col].width : 1;
            append_cell_text(text, &line[col]);
            width_cols += advance;
            col += advance > 0 ? advance : 1;
        }
        double x = TERM_PAD + start * self->cell_w;
        double y = TERM_PAD + row * self->cell_h;
        double run_w = width_cols * self->cell_w;
        if (!color_is_default_bg(self, style.bg)) {
            cairo_set_source_rgb(cr, style.bg[0], style.bg[1], style.bg[2]);
            cairo_rectangle(cr, x, y, run_w, self->cell_h);
            cairo_fill(cr);
        }
        int variant = (style.bold ? 1 : 0) | (style.italic ? 2 : 0);
        pango_layout_set_font_description(layout, self->font_desc[variant]);
        pango_layout_set_text(layout, text->str, (int)text->len);
        cairo_set_source_rgb(cr, style.fg[0], style.fg[1], style.fg[2]);
        cairo_move_to(cr, x, y);
        pango_cairo_show_layout(cr, layout);
        if (style.underline || style.strike) {
            cairo_set_line_width(cr, 1.0);
            if (style.underline) {
                double uy = y + self->cell_h - 2.0;
                cairo_move_to(cr, x, uy);
                cairo_line_to(cr, x + run_w, uy);
                cairo_stroke(cr);
            }
            if (style.strike) {
                double sy = y + self->cell_h / 2.0;
                cairo_move_to(cr, x, sy);
                cairo_line_to(cr, x + run_w, sy);
                cairo_stroke(cr);
            }
        }
        g_string_free(text, TRUE);
    }
}

static void rh_term_view_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    RhTermView *self = RH_TERM_VIEW(widget);
    int width = gtk_widget_get_width(widget);
    int height = gtk_widget_get_height(widget);
    if (width <= 0 || height <= 0 || self->rows <= 0 || self->cols <= 0) {
        return;
    }
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, width, height);
    cairo_t *cr = gtk_snapshot_append_cairo(snapshot, &bounds);
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, self->default_bg[0], self->default_bg[1],
                         self->default_bg[2]);
    cairo_paint(cr);

    PangoLayout *layout = gtk_widget_create_pango_layout(widget, NULL);
    VTermScreenCell *line = g_new0(VTermScreenCell, (gsize)self->cols);
    int sb_len = self->scrollback != NULL ? (int)self->scrollback->len : 0;
    int top = sb_len - self->scroll_offset;
    for (int row = 0; row < self->rows; row++) {
        int logical = top + row;
        if (logical < 0) {
            continue;
        }
        if (logical < sb_len) {
            ScrollLine *scroll = g_ptr_array_index(self->scrollback,
                                                   (guint)logical);
            int copy = MIN(self->cols, scroll->count);
            memset(line, 0, sizeof(VTermScreenCell) * (gsize)self->cols);
            memcpy(line, scroll->cells,
                   sizeof(VTermScreenCell) * (gsize)copy);
            for (int c = copy; c < self->cols; c++) {
                line[c].width = 1;
                line[c].fg.type = VTERM_COLOR_DEFAULT_FG;
                line[c].bg.type = VTERM_COLOR_DEFAULT_BG;
            }
        } else {
            int screen_row = logical - sb_len;
            if (screen_row < 0 || screen_row >= self->rows) {
                continue;
            }
            for (int col = 0; col < self->cols; col++) {
                VTermPos pos = {.row = screen_row, .col = col};
                if (!vterm_screen_get_cell(self->screen, pos, &line[col])) {
                    memset(&line[col], 0, sizeof(line[col]));
                    line[col].width = 1;
                    line[col].fg.type = VTERM_COLOR_DEFAULT_FG;
                    line[col].bg.type = VTERM_COLOR_DEFAULT_BG;
                }
                if (line[col].width == 2 && col + 1 < self->cols) {
                    line[col + 1] = line[col];
                    line[col + 1].width = 0;
                    line[col + 1].chars[0] = 0;
                    col++;
                }
            }
            /* Copy any continuation cells that were not backfilled. */
            for (int col = 0; col < self->cols; col++) {
                if (line[col].width == 0 && col > 0) {
                    line[col] = line[col - 1];
                    line[col].width = 0;
                    line[col].chars[0] = 0;
                }
            }
        }
        draw_line(self, cr, line, row, self->cols, layout);
    }
    g_free(line);

    if (self->cursor_visible && self->scroll_offset == 0) {
        VTermPos cursor;
        vterm_state_get_cursorpos(self->state, &cursor);
        if (cursor.row >= 0 && cursor.row < self->rows && cursor.col >= 0 &&
            cursor.col < self->cols) {
            double cx = TERM_PAD + cursor.col * self->cell_w;
            double cy = TERM_PAD + cursor.row * self->cell_h;
            cairo_set_source_rgba(cr, 0.48, 0.17, 0.75, 0.45);
            cairo_rectangle(cr, cx, cy, self->cell_w, self->cell_h);
            cairo_fill_preserve(cr);
            cairo_set_source_rgb(cr, 0.85, 0.95, 0.9);
            cairo_set_line_width(cr, 1.2);
            cairo_stroke(cr);
        }
    }
    g_object_unref(layout);
    cairo_restore(cr);
    cairo_destroy(cr);
}

static void rh_term_view_size_allocate(GtkWidget *widget, int width,
                                       int height, int baseline) {
    GTK_WIDGET_CLASS(rh_term_view_parent_class)
        ->size_allocate(widget, width, height, baseline);
    RhTermView *self = RH_TERM_VIEW(widget);
    if (self->cell_w <= 0 || self->cell_h <= 0) {
        return;
    }
    int cols = (width - TERM_PAD * 2) / self->cell_w;
    int rows = (height - TERM_PAD * 2) / self->cell_h;
    cols = MAX(1, cols);
    rows = MAX(1, rows);
    if (cols != self->cols || rows != self->rows) {
        self->cols = cols;
        self->rows = rows;
        if (self->vt != NULL) {
            vterm_set_size(self->vt, rows, cols);
            vterm_screen_flush_damage(self->screen);
        }
        if (self->panel != NULL && self->panel->pty != NULL) {
            GError *error = NULL;
            rh_pty_resize(self->panel->pty, rows, cols, &error);
            g_clear_error(&error);
        }
        gtk_widget_queue_draw(widget);
    }
}

static void term_view_send_buffer(RhTermView *self) {
    if (self->panel == NULL || self->panel->pty == NULL || self->vt == NULL) {
        return;
    }
    char buffer[256];
    for (;;) {
        size_t n = vterm_output_read(self->vt, buffer, sizeof(buffer));
        if (n == 0) {
            break;
        }
        GError *error = NULL;
        if (!rh_pty_write(self->panel->pty, buffer, n, &error)) {
            g_clear_error(&error);
            break;
        }
    }
}

static gboolean rh_term_view_key_pressed(GtkEventControllerKey *controller,
                                         guint keyval, guint keycode,
                                         GdkModifierType state,
                                         gpointer user_data) {
    (void)controller;
    (void)keycode;
    RhTermView *self = user_data;
    if (self == NULL || self->vt == NULL) {
        return FALSE;
    }
    VTermModifier mods = VTERM_MOD_NONE;
    if (state & GDK_SHIFT_MASK) {
        mods |= VTERM_MOD_SHIFT;
    }
    if (state & GDK_CONTROL_MASK) {
        mods |= VTERM_MOD_CTRL;
    }
    if (state & GDK_ALT_MASK) {
        mods |= VTERM_MOD_ALT;
    }
    VTermKey special = VTERM_KEY_NONE;
    switch (keyval) {
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        special = VTERM_KEY_ENTER;
        break;
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
        special = VTERM_KEY_TAB;
        mods &= ~VTERM_MOD_SHIFT;
        if (keyval == GDK_KEY_ISO_Left_Tab) {
            mods |= VTERM_MOD_SHIFT;
        }
        break;
    case GDK_KEY_BackSpace:
        special = VTERM_KEY_BACKSPACE;
        break;
    case GDK_KEY_Escape:
        special = VTERM_KEY_ESCAPE;
        break;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        special = VTERM_KEY_UP;
        break;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        special = VTERM_KEY_DOWN;
        break;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
        special = VTERM_KEY_LEFT;
        break;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
        special = VTERM_KEY_RIGHT;
        break;
    case GDK_KEY_Insert:
    case GDK_KEY_KP_Insert:
        special = VTERM_KEY_INS;
        break;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
        special = VTERM_KEY_DEL;
        break;
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home:
        special = VTERM_KEY_HOME;
        break;
    case GDK_KEY_End:
    case GDK_KEY_KP_End:
        special = VTERM_KEY_END;
        break;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
        special = VTERM_KEY_PAGEUP;
        break;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
        special = VTERM_KEY_PAGEDOWN;
        break;
    default:
        if (keyval >= GDK_KEY_F1 && keyval <= GDK_KEY_F12) {
            special = VTERM_KEY_FUNCTION(keyval - GDK_KEY_F1 + 1);
        } else if (keyval >= GDK_KEY_KP_0 && keyval <= GDK_KEY_KP_9) {
            special = (VTermKey)(VTERM_KEY_KP_0 + (keyval - GDK_KEY_KP_0));
        } else if (keyval == GDK_KEY_KP_Add) {
            special = VTERM_KEY_KP_PLUS;
        } else if (keyval == GDK_KEY_KP_Subtract) {
            special = VTERM_KEY_KP_MINUS;
        } else if (keyval == GDK_KEY_KP_Multiply) {
            special = VTERM_KEY_KP_MULT;
        } else if (keyval == GDK_KEY_KP_Divide) {
            special = VTERM_KEY_KP_DIVIDE;
        } else if (keyval == GDK_KEY_KP_Decimal) {
            special = VTERM_KEY_KP_PERIOD;
        }
        break;
    }
    if (special != VTERM_KEY_NONE) {
        vterm_keyboard_key(self->vt, special, mods);
    } else {
        gunichar ch = gdk_keyval_to_unicode(keyval);
        if (ch == 0) {
            return FALSE;
        }
        if ((state & GDK_CONTROL_MASK) && (state & GDK_SHIFT_MASK) &&
            (keyval == GDK_KEY_v || keyval == GDK_KEY_V)) {
            return FALSE; /* reserved for future clipboard paste */
        }
        vterm_keyboard_unichar(self->vt, ch, mods);
    }
    if (self->scroll_offset != 0) {
        self->scroll_offset = 0;
        gtk_widget_queue_draw(GTK_WIDGET(self));
    }
    term_view_send_buffer(self);
    return TRUE;
}

static void rh_term_view_click_pressed(GtkGestureClick *gesture, int n_press,
                                       double x, double y, gpointer user_data) {
    (void)gesture;
    (void)n_press;
    (void)x;
    (void)y;
    gtk_widget_grab_focus(GTK_WIDGET(user_data));
}

static gboolean rh_term_view_scrolled(GtkEventControllerScroll *controller,
                                      double dx, double dy, gpointer user_data) {
    (void)controller;
    (void)dx;
    RhTermView *self = user_data;
    if (self->scrollback == NULL || self->scroll_offset < 0) {
        return TRUE;
    }
    int len = (int)self->scrollback->len;
    if (len == 0) {
        return TRUE;
    }
    int step = dy < 0 ? 1 : -1;
    int lines = MAX(1, (int)ceil(fabs(dy) * 3.0));
    self->scroll_offset += step * lines;
    if (self->scroll_offset < 0) {
        self->scroll_offset = 0;
    }
    if (self->scroll_offset > len) {
        self->scroll_offset = len;
    }
    gtk_widget_queue_draw(GTK_WIDGET(self));
    return TRUE;
}

static void on_terminal_focus_enter(GtkEventControllerFocus *controller,
                                    gpointer user_data) {
    (void)controller;
    RhTermView *self = user_data;
    gtk_widget_queue_draw(GTK_WIDGET(self));
    if (self->panel != NULL && self->panel->focus_callback != NULL) {
        self->panel->focus_callback(TRUE, self->panel->focus_data);
    }
}

static void on_terminal_focus_leave(GtkEventControllerFocus *controller,
                                    gpointer user_data) {
    (void)controller;
    RhTermView *self = user_data;
    gtk_widget_queue_draw(GTK_WIDGET(self));
    if (self->panel != NULL && self->panel->focus_callback != NULL) {
        self->panel->focus_callback(FALSE, self->panel->focus_data);
    }
}

static void rh_term_view_finalize(GObject *object) {
    RhTermView *self = RH_TERM_VIEW(object);
    if (self->vt != NULL) {
        vterm_free(self->vt);
        self->vt = NULL;
    }
    if (self->scrollback != NULL) {
        g_ptr_array_unref(self->scrollback);
        self->scrollback = NULL;
    }
    for (int i = 0; i < 4; i++) {
        g_clear_pointer(&self->font_desc[i], pango_font_description_free);
    }
    G_OBJECT_CLASS(rh_term_view_parent_class)->finalize(object);
}

static void rh_term_view_class_init(RhTermViewClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    object_class->finalize = rh_term_view_finalize;
    widget_class->snapshot = rh_term_view_snapshot;
    widget_class->size_allocate = rh_term_view_size_allocate;
    gtk_widget_class_set_css_name(widget_class, "rhterminal");
}

static void rh_term_view_init(RhTermView *self) {
    self->rows = 24;
    self->cols = 80;
    self->cell_w = 8;
    self->cell_h = 16;
    self->cursor_visible = TRUE;
    self->scrollback = g_ptr_array_new_with_free_func(scroll_line_free);
    self->default_fg[0] = 0.84;
    self->default_fg[1] = 0.90;
    self->default_fg[2] = 0.92;
    self->default_bg[0] = 0.039;
    self->default_bg[1] = 0.02;
    self->default_bg[2] = 0.07;
    for (int i = 0; i < 4; i++) {
        self->font_desc[i] = pango_font_description_new();
        pango_font_description_set_family(self->font_desc[i], "Monospace");
        pango_font_description_set_absolute_size(self->font_desc[i],
                                                 12 * PANGO_SCALE);
        pango_font_description_set_weight(
            self->font_desc[i], (i & 1) ? PANGO_WEIGHT_BOLD
                                       : PANGO_WEIGHT_NORMAL);
        pango_font_description_set_style(
            self->font_desc[i], (i & 2) ? PANGO_STYLE_ITALIC
                                       : PANGO_STYLE_NORMAL);
    }
    self->vt = vterm_new(self->rows, self->cols);
    vterm_set_utf8(self->vt, 1);
    self->state = vterm_obtain_state(self->vt);
    self->screen = vterm_obtain_screen(self->vt);
    VTermColor bg;
    vterm_color_rgb(&bg, 10, 5, 18);
    VTermColor fg;
    vterm_color_rgb(&fg, 214, 230, 235);
    vterm_state_set_default_colors(self->state, &fg, &bg);
    static const VTermScreenCallbacks callbacks = {
        .damage = on_screen_damage,
        .movecursor = on_screen_movecursor,
        .settermprop = on_screen_settermprop,
        .sb_pushline = on_sb_pushline,
        .sb_popline = on_sb_popline,
        .sb_clear = on_sb_clear,
    };
    vterm_screen_set_callbacks(self->screen, &callbacks, self);
    vterm_screen_enable_altscreen(self->screen, 1);
    vterm_screen_set_damage_merge(self->screen, VTERM_DAMAGE_SCROLL);
    vterm_screen_reset(self->screen, 1);

    gtk_widget_set_focusable(GTK_WIDGET(self), TRUE);
    gtk_widget_set_hexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_overflow(GTK_WIDGET(self), GTK_OVERFLOW_HIDDEN);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(rh_term_view_click_pressed),
                     self);
    gtk_widget_add_controller(GTK_WIDGET(self),
                             GTK_EVENT_CONTROLLER(click));
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(
        GTK_EVENT_CONTROLLER(keys), GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(rh_term_view_key_pressed),
                     self);
    gtk_widget_add_controller(GTK_WIDGET(self),
                             GTK_EVENT_CONTROLLER(keys));
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(rh_term_view_scrolled),
                     self);
    gtk_widget_add_controller(GTK_WIDGET(self),
                             GTK_EVENT_CONTROLLER(scroll));
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "enter", G_CALLBACK(on_terminal_focus_enter),
                     self);
    g_signal_connect(focus, "leave", G_CALLBACK(on_terminal_focus_leave),
                     self);
    gtk_widget_add_controller(GTK_WIDGET(self),
                             GTK_EVENT_CONTROLLER(focus));
}

static void term_view_set_font(RhTermView *self, const RhSettings *settings) {
    const char *family = settings != NULL
                             ? rh_settings_get_font_family(settings)
                             : "Monospace";
    int size = settings != NULL ? rh_settings_get_font_size(settings) : 12;
    if (family == NULL || family[0] == '\0') {
        family = "Monospace";
    }
    if (size < 8) {
        size = 8;
    }
    if (size > 28) {
        size = 28;
    }
    for (int i = 0; i < 4; i++) {
        pango_font_description_set_family(self->font_desc[i], family);
        pango_font_description_set_absolute_size(
            self->font_desc[i], size * PANGO_SCALE);
    }
    term_view_update_size(self);
}

static void term_view_update_size(RhTermView *self) {
    PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(self),
                                                         "M");
    pango_layout_set_font_description(layout, self->font_desc[0]);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(layout, NULL, &logical);
    self->cell_w = MAX(4, logical.width);
    pango_layout_set_text(layout, "Mg", -1);
    pango_layout_get_pixel_extents(layout, NULL, &logical);
    self->cell_h = MAX(8, logical.height + 2);
    g_object_unref(layout);
}

/* ---- IO / lifecycle --------------------------------------------------- */

static void term_feed_text(RhTerminalPanel *self, const char *text,
                           gsize len) {
    if (self->view == NULL || self->view->vt == NULL || text == NULL ||
        len == 0) {
        return;
    }
    vterm_input_write(self->view->vt, text, len);
    vterm_screen_flush_damage(self->view->screen);
    gtk_widget_queue_draw(GTK_WIDGET(self->view));
}

static void terminal_set_status(RhTerminalPanel *self, const char *status) {
    if (self->status_label != NULL) {
        gtk_label_set_text(GTK_LABEL(self->status_label), status);
    }
}

static void terminal_close_pty(RhTerminalPanel *self, gboolean report) {
    if (self->io_source != 0) {
        g_source_remove(self->io_source);
        self->io_source = 0;
    }
    int status = 0;
    int polled = self->pty != NULL ? rh_pty_poll(self->pty, &status) : -1;
    if (self->pty != NULL) {
        rh_pty_close(self->pty);
        self->pty = NULL;
    }
    gboolean was_running = self->running;
    self->running = FALSE;
    if (report && was_running && self->view != NULL) {
        self->view->cursor_visible = FALSE;
        gtk_widget_queue_draw(GTK_WIDGET(self->view));
    }
    if (report && was_running) {
        char message[160];
        if (polled == 1 && WIFEXITED(status)) {
            g_snprintf(message, sizeof(message),
                       "\r\n[Process exited with code %d]\r\n",
                       WEXITSTATUS(status));
        } else if (polled == 1 && WIFSIGNALED(status)) {
            g_snprintf(message, sizeof(message),
                       "\r\n[Process terminated by signal %d]\r\n",
                       WTERMSIG(status));
        } else {
            g_snprintf(message, sizeof(message),
                       "\r\n[Terminal session ended]\r\n");
        }
        term_feed_text(self, message, strlen(message));
        if (polled == 1) {
            char label[96];
            if (WIFEXITED(status)) {
                g_snprintf(label, sizeof(label), "Terminal \xC2\xB7 exited (%d)",
                           WEXITSTATUS(status));
            } else {
                g_snprintf(label, sizeof(label), "Terminal \xC2\xB7 exited");
            }
            terminal_set_status(self, label);
        } else {
            terminal_set_status(self, "Terminal \xC2\xB7 closed");
        }
    }
}

static gboolean on_pty_io(GIOChannel *channel, GIOCondition condition,
                          gpointer user_data) {
    (void)channel;
    RhTerminalPanel *self = user_data;
    if (self->pty == NULL) {
        self->io_source = 0;
        return G_SOURCE_REMOVE;
    }
    if (condition & (G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
        char buffer[4096];
        for (;;) {
            gssize n = rh_pty_read(self->pty, buffer, sizeof(buffer));
            if (n > 0) {
                term_feed_text(self, buffer, (gsize)n);
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                          errno == EINTR)) {
                break;
            }
            /* EOF/EIO: child side closed (or error). */
            terminal_close_pty(self, TRUE);
            return G_SOURCE_REMOVE;
        }
    }
    if (condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
        terminal_close_pty(self, TRUE);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static const char *pick_shell(void) {
    const char *shell = g_getenv("SHELL");
    if (shell != NULL && shell[0] != '\0' &&
        g_file_test(shell, G_FILE_TEST_IS_EXECUTABLE)) {
        return shell;
    }
    if (g_file_test("/bin/bash", G_FILE_TEST_IS_EXECUTABLE)) {
        return "/bin/bash";
    }
    return "/bin/sh";
}

void rh_terminal_panel_start(RhTerminalPanel *self) {
    if (self == NULL || self->running || self->view == NULL) {
        return;
    }
    if (self->pty != NULL) {
        terminal_close_pty(self, FALSE);
    }
    if (self->view->cell_w <= 0 || self->view->cell_h <= 0) {
        term_view_update_size(self->view);
    }
    if (self->cwd == NULL || self->cwd[0] == '\0' ||
        !g_file_test(self->cwd, G_FILE_TEST_IS_DIR)) {
        g_free(self->cwd);
        self->cwd = g_strdup(g_get_home_dir());
    }
    g_setenv("TERM", "xterm-256color", TRUE);
    g_setenv("COLORTERM", "truecolor", TRUE);
    const char *shell = pick_shell();
    const char *argv[] = {shell, NULL};
    GError *error = NULL;
    self->pty = rh_pty_spawn(argv, self->cwd, self->view->rows,
                             self->view->cols, &error);
    if (self->pty == NULL) {
        char *message = g_strdup_printf(
            "\r\n[Could not start terminal: %s]\r\n",
            error != NULL ? error->message : "unknown error");
        term_feed_text(self, message, strlen(message));
        terminal_set_status(self, "Terminal \xC2\xB7 failed to start");
        g_free(message);
        g_clear_error(&error);
        return;
    }
    self->running = TRUE;
    GIOChannel *channel = g_io_channel_unix_new(rh_pty_get_fd(self->pty));
    g_io_channel_set_encoding(channel, NULL, NULL);
    g_io_channel_set_buffered(channel, FALSE);
    g_io_channel_set_close_on_unref(channel, FALSE);
    self->io_source = g_io_add_watch(
        channel, G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL, on_pty_io, self);
    g_io_channel_unref(channel);
    char label[160];
    g_snprintf(label, sizeof(label), "Terminal \xC2\xB7 %s \xC2\xB7 %s",
               rh_path_basename(shell), self->cwd != NULL ? self->cwd : "");
    terminal_set_status(self, label);
}

void rh_terminal_panel_restart(RhTerminalPanel *self) {
    if (self == NULL) {
        return;
    }
    terminal_close_pty(self, FALSE);
    if (self->view != NULL) {
        term_view_reset_scrollback(self->view);
        vterm_screen_reset(self->view->screen, 1);
        self->view->cursor_visible = TRUE;
        vterm_screen_flush_damage(self->view->screen);
        gtk_widget_queue_draw(GTK_WIDGET(self->view));
    }
    rh_terminal_panel_start(self);
}

void rh_terminal_panel_focus(RhTerminalPanel *self) {
    if (self != NULL && self->view != NULL) {
        gtk_widget_grab_focus(GTK_WIDGET(self->view));
    }
}

gboolean rh_terminal_panel_is_running(const RhTerminalPanel *self) {
    return self != NULL && self->running;
}

void rh_terminal_panel_set_focus_callback(RhTerminalPanel *self,
                                          RhTerminalPanelFocusFunc callback,
                                          gpointer user_data) {
    if (self == NULL) {
        return;
    }
    self->focus_callback = callback;
    self->focus_data = user_data;
    if (self->view != NULL && gtk_widget_has_focus(GTK_WIDGET(self->view)) &&
        callback != NULL) {
        callback(TRUE, user_data);
    }
}

void rh_terminal_panel_set_cwd(RhTerminalPanel *self, const char *cwd) {
    if (self == NULL || cwd == NULL || cwd[0] == '\0' ||
        !g_file_test(cwd, G_FILE_TEST_IS_DIR)) {
        return;
    }
    char *canonical = g_canonicalize_filename(cwd, NULL);
    g_free(self->cwd);
    self->cwd = canonical;
}

static void on_terminal_restart_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    rh_terminal_panel_restart(user_data);
}

static void on_terminal_view_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    RhTerminalPanel *self = user_data;
    if (self->io_source != 0) {
        g_source_remove(self->io_source);
        self->io_source = 0;
    }
    if (self->pty != NULL) {
        rh_pty_close(self->pty);
        self->pty = NULL;
    }
    self->running = FALSE;
    self->view = NULL;
    self->status_label = NULL;
    self->root = NULL;
}

RhTerminalPanel *rh_terminal_panel_new(const RhSettings *settings) {
    RhTerminalPanel *self = g_new0(RhTerminalPanel, 1);
    self->cwd = g_strdup(g_get_home_dir());
    self->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(header, "rh-bar");
    self->status_label = gtk_label_new("Terminal \xC2\xB7 not started");
    gtk_label_set_xalign(GTK_LABEL(self->status_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->status_label),
                            PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(self->status_label, TRUE);
    gtk_widget_set_margin_start(self->status_label, 8);
    gtk_widget_set_margin_top(self->status_label, 3);
    gtk_widget_set_margin_bottom(self->status_label, 3);
    gtk_widget_add_css_class(self->status_label, "rh-terminal-status");
    gtk_widget_add_css_class(self->status_label, "dim-label");
    gtk_box_append(GTK_BOX(header), self->status_label);
    GtkWidget *restart = gtk_button_new_with_label("Restart");
    gtk_widget_add_css_class(restart, "rh-find-button");
    gtk_widget_set_tooltip_text(restart, "Restart shell in working directory");
    gtk_widget_set_margin_end(restart, 4);
    g_signal_connect(restart, "clicked",
                     G_CALLBACK(on_terminal_restart_clicked), self);
    gtk_box_append(GTK_BOX(header), restart);
    gtk_box_append(GTK_BOX(self->root), header);

    self->view = g_object_new(rh_term_view_get_type(), NULL);
    self->view->panel = self;
    term_view_set_font(self->view, settings);
    g_signal_connect(self->view, "destroy",
                     G_CALLBACK(on_terminal_view_destroy), self);
    gtk_box_append(GTK_BOX(self->root), GTK_WIDGET(self->view));
    return self;
}

GtkWidget *rh_terminal_panel_get_widget(RhTerminalPanel *self) {
    return self != NULL ? self->root : NULL;
}

void rh_terminal_panel_free(RhTerminalPanel *self) {
    if (self == NULL) {
        return;
    }
    if (self->io_source != 0) {
        g_source_remove(self->io_source);
        self->io_source = 0;
    }
    if (self->pty != NULL) {
        rh_pty_close(self->pty);
        self->pty = NULL;
    }
    g_free(self->cwd);
    g_free(self);
}
