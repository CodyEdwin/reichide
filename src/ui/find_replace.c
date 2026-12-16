/*
 * reichide/ui/find_replace.c — Find and Replace popover for RhEditor.
 *
 * State lives in a FindState attached to the popover with
 * g_object_set_data_full; the popover itself is parented to the editor widget
 * and looked up through the editor widget's data so reopening reuses it.
 * Pattern operations work on byte offsets from core/search and convert to
 * GtkTextBuffer character offsets before selecting/replacing.
 */
#include "reichide/ui/find_replace.h"

#include "reichide/core/search.h"

#include <string.h>

typedef struct {
    RhEditor *editor;
    GtkWidget *popover;
    GtkWidget *search;
    GtkWidget *replace;
    GtkWidget *replace_row;
    GtkWidget *status;
    GtkWidget *case_btn;
    GtkWidget *regex_btn;
    guint update_source;
} FindState;

#define COUNT_DEBOUNCE_MS 120
#define COUNT_LIMIT 99999u

static const char *search_text(FindState *self) {
    const char *text = gtk_editable_get_text(GTK_EDITABLE(self->search));
    return text != NULL ? text : "";
}

static gboolean regex_enabled(FindState *self) {
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->regex_btn));
}

static gboolean case_enabled(FindState *self) {
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->case_btn));
}

static void set_status(FindState *self, const char *text,
                       const char *tooltip) {
    if (self->status == NULL) {
        return;
    }
    gtk_label_set_text(GTK_LABEL(self->status), text != NULL ? text : "");
    gtk_widget_set_tooltip_text(self->status, tooltip);
}

/* Compile the current search entry. Empty queries return NULL without
 * touching the status; invalid regexes update the status/tooltip. */
static RhTextPattern *compile_pattern(FindState *self) {
    const char *query = search_text(self);
    if (query[0] == '\0') {
        return NULL;
    }
    GError *error = NULL;
    RhTextPattern *pattern = rh_text_pattern_new(query, regex_enabled(self),
                                                 case_enabled(self), &error);
    if (pattern == NULL) {
        set_status(self, "Invalid regex",
                   error != NULL ? error->message : "Invalid pattern");
        g_clear_error(&error);
    }
    return pattern;
}

static gsize char_to_byte(const char *text, int offset) {
    glong length = g_utf8_strlen(text, -1);
    if (offset < 0) {
        offset = 0;
    }
    if ((glong)offset > length) {
        offset = (int)length;
    }
    const char *pointer = g_utf8_offset_to_pointer(text, offset);
    return (gsize)(pointer - text);
}

static int byte_to_char(const char *text, gsize offset) {
    return (int)g_utf8_pointer_to_offset(text, text + offset);
}

static void format_match_count(FindState *self, guint count) {
    if (count == 0) {
        set_status(self, "No matches", NULL);
        return;
    }
    if (count >= COUNT_LIMIT) {
        set_status(self, "99999+ matches", NULL);
        return;
    }
    char text[48];
    g_snprintf(text, sizeof(text), "%u match%s", count, count == 1 ? "" : "es");
    set_status(self, text, NULL);
}

static void update_count(FindState *self) {
    RhTextPattern *pattern = compile_pattern(self);
    if (pattern == NULL) {
        if (search_text(self)[0] == '\0') {
            set_status(self, "", NULL);
        }
        return;
    }
    gsize len = 0;
    char *text = rh_editor_get_text(self->editor, &len);
    guint count = rh_text_pattern_count(pattern, text, len, COUNT_LIMIT);
    format_match_count(self, count);
    g_free(text);
    rh_text_pattern_free(pattern);
}

static gboolean update_count_cb(gpointer user_data) {
    FindState *self = user_data;
    self->update_source = 0;
    update_count(self);
    return G_SOURCE_REMOVE;
}

static void schedule_update(FindState *self) {
    if (self->update_source != 0) {
        g_source_remove(self->update_source);
    }
    self->update_source = g_timeout_add(COUNT_DEBOUNCE_MS, update_count_cb,
                                        self);
}

static gboolean find_step(FindState *self, gboolean forward) {
    RhTextPattern *pattern = compile_pattern(self);
    if (pattern == NULL) {
        return FALSE;
    }
    gsize len = 0;
    char *text = rh_editor_get_text(self->editor, &len);
    int sel_start = 0;
    int sel_end = 0;
    gboolean has_selection = rh_editor_get_selection(self->editor, &sel_start,
                                                     &sel_end);
    gsize match_start = 0;
    gsize match_end = 0;
    gboolean found = FALSE;
    if (forward) {
        int from_char = has_selection ? sel_end
                                      : rh_editor_get_cursor_offset(self->editor);
        gsize from = char_to_byte(text, from_char);
        found = rh_text_pattern_next(pattern, text, len, from, &match_start,
                                     &match_end);
        if (!found && from > 0) {
            found = rh_text_pattern_next(pattern, text, len, 0, &match_start,
                                         &match_end);
        }
    } else {
        int before_char = has_selection ? sel_start
                                        : rh_editor_get_cursor_offset(self->editor);
        gsize before = char_to_byte(text, before_char);
        found = rh_text_pattern_prev(pattern, text, len, before, &match_start,
                                     &match_end);
        if (!found) {
            found = rh_text_pattern_prev(pattern, text, len, (gsize)-1,
                                         &match_start, &match_end);
        }
    }
    if (found) {
        int start = byte_to_char(text, match_start);
        int end = byte_to_char(text, match_end);
        rh_editor_select_range(self->editor, start, end);
        guint total = rh_text_pattern_count(pattern, text, len, COUNT_LIMIT);
        format_match_count(self, total);
    } else {
        set_status(self, "No matches", NULL);
    }
    g_free(text);
    rh_text_pattern_free(pattern);
    return found;
}

/* Replace the current selection with @pattern's replacement, but only if
 * the selection is exactly one match. Returns TRUE when replaced. */
static gboolean replace_exact_selection(FindState *self,
                                        RhTextPattern *pattern,
                                        const char *text) {
    int sel_start = 0;
    int sel_end = 0;
    if (!rh_editor_get_selection(self->editor, &sel_start, &sel_end) ||
        sel_end <= sel_start) {
        return FALSE;
    }
    gsize seg_start = char_to_byte(text, sel_start);
    gsize seg_end = char_to_byte(text, sel_end);
    const char *segment = text + seg_start;
    gsize seg_len = seg_end - seg_start;
    gsize match_start = 0;
    gsize match_end = 0;
    if (!rh_text_pattern_next(pattern, segment, seg_len, 0, &match_start,
                              &match_end) ||
        match_start != 0 || match_end != seg_len) {
        return FALSE;
    }
    if (rh_text_pattern_count(pattern, segment, seg_len, 2) != 1) {
        return FALSE;
    }
    guint count = 0;
    const char *replacement = gtk_editable_get_text(
        GTK_EDITABLE(self->replace));
    char *replaced = rh_text_pattern_replace_all(
        pattern, segment, seg_len, replacement != NULL ? replacement : "",
        &count, NULL);
    if (replaced == NULL || count == 0) {
        g_free(replaced);
        return FALSE;
    }
    rh_editor_replace_range(self->editor, sel_start, sel_end, replaced);
    int after = sel_start + (int)g_utf8_strlen(replaced, -1);
    rh_editor_set_cursor_offset(self->editor, after);
    g_free(replaced);
    return TRUE;
}

static void action_replace(FindState *self) {
    RhTextPattern *pattern = compile_pattern(self);
    if (pattern == NULL) {
        return;
    }
    gsize len = 0;
    char *text = rh_editor_get_text(self->editor, &len);
    if (replace_exact_selection(self, pattern, text)) {
        find_step(self, TRUE);
    } else {
        g_free(text);
        rh_text_pattern_free(pattern);
        if (!find_step(self, TRUE)) {
            return;
        }
        pattern = compile_pattern(self);
        if (pattern == NULL) {
            return;
        }
        text = rh_editor_get_text(self->editor, &len);
        if (replace_exact_selection(self, pattern, text)) {
            find_step(self, TRUE);
        }
    }
    g_free(text);
    rh_text_pattern_free(pattern);
}

static void action_replace_all(FindState *self) {
    RhTextPattern *pattern = compile_pattern(self);
    if (pattern == NULL) {
        return;
    }
    gsize len = 0;
    char *text = rh_editor_get_text(self->editor, &len);
    guint count = 0;
    const char *replacement = gtk_editable_get_text(
        GTK_EDITABLE(self->replace));
    char *replaced = rh_text_pattern_replace_all(
        pattern, text, len, replacement != NULL ? replacement : "", &count,
        NULL);
    if (replaced != NULL && count > 0) {
        int char_count = (int)g_utf8_strlen(text, -1);
        rh_editor_replace_range(self->editor, 0, char_count, replaced);
        char status[64];
        g_snprintf(status, sizeof(status), "Replaced %u", count);
        set_status(self, status, NULL);
    } else if (count == 0) {
        set_status(self, "No matches", NULL);
    }
    g_free(replaced);
    g_free(text);
    rh_text_pattern_free(pattern);
}

static void close_popover(FindState *self) {
    if (self != NULL && self->popover != NULL) {
        gtk_popover_popdown(GTK_POPOVER(self->popover));
        rh_editor_focus(self->editor);
    }
}

static void on_search_changed(GtkSearchEntry *entry, gpointer user_data) {
    (void)entry;
    schedule_update(user_data);
}

static void on_search_activate(GtkSearchEntry *entry, gpointer user_data) {
    (void)entry;
    find_step(user_data, TRUE);
}

static void on_search_stop(GtkSearchEntry *entry, gpointer user_data) {
    (void)entry;
    close_popover(user_data);
}

static void on_next_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    find_step(user_data, TRUE);
}

static void on_prev_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    find_step(user_data, FALSE);
}

static void on_replace_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    action_replace(user_data);
}

static void on_replace_all_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    action_replace_all(user_data);
}

static void on_close_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    close_popover(user_data);
}

static void on_option_toggled(GtkToggleButton *button, gpointer user_data) {
    (void)button;
    schedule_update(user_data);
}

static gboolean on_popover_key(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    FindState *self = user_data;
    if (keyval == GDK_KEY_Escape) {
        close_popover(self);
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) != 0 &&
        (keyval == GDK_KEY_h || keyval == GDK_KEY_H)) {
        /* Ctrl+H should toggle the replace row even while an entry owns
         * focus (GtkEntry would otherwise treat it as backspace). */
        gtk_widget_set_visible(self->replace_row, TRUE);
        gtk_widget_grab_focus(self->replace);
        return TRUE;
    }
    if ((state & GDK_CONTROL_MASK) != 0 &&
        (keyval == GDK_KEY_f || keyval == GDK_KEY_F)) {
        gtk_widget_set_visible(self->replace_row, FALSE);
        gtk_widget_grab_focus(self->search);
        return TRUE;
    }
    return FALSE;
}

static void find_state_free(gpointer data) {
    FindState *self = data;
    if (self == NULL) {
        return;
    }
    if (self->update_source != 0) {
        g_source_remove(self->update_source);
        self->update_source = 0;
    }
    g_free(self);
}

static GtkWidget *make_text_button(const char *label, const char *tooltip) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(button, "rh-find-button");
    gtk_widget_set_tooltip_text(button, tooltip);
    return button;
}

static FindState *create_popover(RhEditor *editor, GtkWidget *parent) {
    FindState *self = g_new0(FindState, 1);
    self->editor = editor;
    self->popover = gtk_popover_new();
    gtk_widget_add_css_class(self->popover, "rh-find-popover");
    gtk_popover_set_position(GTK_POPOVER(self->popover), GTK_POS_TOP);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(content, 8);
    gtk_widget_set_margin_bottom(content, 8);
    gtk_widget_set_margin_start(content, 8);
    gtk_widget_set_margin_end(content, 8);

    GtkWidget *find_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    self->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->search),
                                          "Find…");
    gtk_editable_set_width_chars(GTK_EDITABLE(self->search), 26);
    gtk_widget_set_hexpand(self->search, TRUE);
    GtkWidget *prev = make_text_button("↑", "Previous match");
    GtkWidget *next = make_text_button("↓", "Next match");
    self->case_btn = gtk_toggle_button_new_with_label("Aa");
    gtk_widget_set_tooltip_text(self->case_btn, "Match case");
    gtk_widget_add_css_class(self->case_btn, "rh-find-button");
    self->regex_btn = gtk_toggle_button_new_with_label(".*");
    gtk_widget_set_tooltip_text(self->regex_btn, "Regular expression");
    gtk_widget_add_css_class(self->regex_btn, "rh-find-button");
    self->status = gtk_label_new("");
    gtk_label_set_width_chars(GTK_LABEL(self->status), 11);
    gtk_label_set_xalign(GTK_LABEL(self->status), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(self->status), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(self->status, "rh-find-status");
    GtkWidget *close = make_text_button("✕", "Close (Esc)");
    gtk_box_append(GTK_BOX(find_row), self->search);
    gtk_box_append(GTK_BOX(find_row), prev);
    gtk_box_append(GTK_BOX(find_row), next);
    gtk_box_append(GTK_BOX(find_row), self->case_btn);
    gtk_box_append(GTK_BOX(find_row), self->regex_btn);
    gtk_box_append(GTK_BOX(find_row), self->status);
    gtk_box_append(GTK_BOX(find_row), close);
    gtk_box_append(GTK_BOX(content), find_row);

    self->replace_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    self->replace = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->replace), "Replace…");
    gtk_widget_set_hexpand(self->replace, TRUE);
    GtkWidget *replace_button = make_text_button("Replace", "Replace match");
    GtkWidget *replace_all_button = make_text_button("Replace All",
                                                     "Replace all matches");
    gtk_box_append(GTK_BOX(self->replace_row), self->replace);
    gtk_box_append(GTK_BOX(self->replace_row), replace_button);
    gtk_box_append(GTK_BOX(self->replace_row), replace_all_button);
    gtk_box_append(GTK_BOX(content), self->replace_row);
    gtk_widget_set_visible(self->replace_row, FALSE);

    gtk_popover_set_child(GTK_POPOVER(self->popover), content);
    gtk_widget_set_parent(self->popover, parent);
    g_object_set_data_full(G_OBJECT(self->popover), "rh-find-state", self,
                           find_state_free);

    g_signal_connect(self->search, "search-changed",
                     G_CALLBACK(on_search_changed), self);
    g_signal_connect(self->search, "activate", G_CALLBACK(on_search_activate),
                     self);
    g_signal_connect(self->search, "stop-search", G_CALLBACK(on_search_stop),
                     self);
    g_signal_connect(prev, "clicked", G_CALLBACK(on_prev_clicked), self);
    g_signal_connect(next, "clicked", G_CALLBACK(on_next_clicked), self);
    g_signal_connect(close, "clicked", G_CALLBACK(on_close_clicked), self);
    g_signal_connect(replace_button, "clicked",
                     G_CALLBACK(on_replace_clicked), self);
    g_signal_connect(replace_all_button, "clicked",
                     G_CALLBACK(on_replace_all_clicked), self);
    g_signal_connect(self->case_btn, "toggled",
                     G_CALLBACK(on_option_toggled), self);
    g_signal_connect(self->regex_btn, "toggled",
                     G_CALLBACK(on_option_toggled), self);
    g_signal_connect(self->replace, "activate",
                     G_CALLBACK(on_replace_clicked), self);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_popover_key), self);
    gtk_widget_add_controller(content, keys);
    return self;
}

void rh_find_replace_present(RhEditor *editor, gboolean show_replace) {
    if (editor == NULL) {
        return;
    }
    GtkWidget *parent = rh_editor_get_widget(editor);
    if (parent == NULL) {
        return;
    }
    GtkWidget *popover = g_object_get_data(G_OBJECT(parent),
                                           "rh-find-popover");
    if (popover == NULL) {
        FindState *created = create_popover(editor, parent);
        popover = created->popover;
        g_object_set_data(G_OBJECT(parent), "rh-find-popover", popover);
    }
    FindState *self = g_object_get_data(G_OBJECT(popover), "rh-find-state");
    if (self == NULL) {
        return;
    }
    gtk_widget_set_visible(self->replace_row, show_replace);
    char *selection = rh_editor_get_selection_text(editor);
    if (selection[0] != '\0' && strchr(selection, '\n') == NULL &&
        g_utf8_strlen(selection, -1) <= 120) {
        gtk_editable_set_text(GTK_EDITABLE(self->search), selection);
    }
    g_free(selection);
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_widget_grab_focus(self->search);
    schedule_update(self);
}
