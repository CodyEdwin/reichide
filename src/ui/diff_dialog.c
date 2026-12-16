/*
 * reichide/ui/diff_dialog.c — modal unified diff viewer.
 */
#include "reichide/ui/diff_dialog.h"

#include "reichide/core/diff.h"

static void apply_diff_tag(GtkTextBuffer *buffer, GtkTextTag *tag,
                           const char *text) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    if (tag != NULL && text != NULL && text[0] != '\0') {
        gtk_text_buffer_insert_with_tags(buffer, &end, text, -1, tag, NULL);
    } else {
        gtk_text_buffer_insert(buffer, &end, text != NULL ? text : "", -1);
    }
}

void rh_diff_dialog_present(GtkWindow *parent, const char *title,
                            const char *left_label, const char *left_text,
                            const char *right_label, const char *right_text) {
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window),
                         title != NULL ? title : "Compare");
    if (parent != NULL) {
        gtk_window_set_transient_for(GTK_WINDOW(window), parent);
    }
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 880, 620);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);
    gtk_widget_set_margin_start(box, 8);
    gtk_widget_set_margin_end(box, 8);
    GtkWidget *header = gtk_label_new(NULL);
    char *markup = g_markup_printf_escaped(
        "<b>%s</b>  (– old)  ↔  <b>%s</b>  (+ new)",
        left_label != NULL ? left_label : "Previous",
        right_label != NULL ? right_label : "Current");
    gtk_label_set_markup(GTK_LABEL(header), markup);
    g_free(markup);
    gtk_label_set_xalign(GTK_LABEL(header), 0.0f);
    gtk_box_append(GTK_BOX(box), header);

    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_NONE);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextTag *del_tag = gtk_text_buffer_create_tag(
        buffer, "diff-del", "foreground", "#e05a5a", NULL);
    GtkTextTag *add_tag = gtk_text_buffer_create_tag(
        buffer, "diff-add", "foreground", "#3ddc84", NULL);
    GtkTextTag *meta_tag = gtk_text_buffer_create_tag(
        buffer, "diff-meta", "foreground", "#7b8794", NULL);

    GPtrArray *lines = rh_diff_lines(left_text, right_text);
    int added = 0;
    int removed = 0;
    rh_diff_counts(lines, &added, &removed);
    char *summary = g_strdup_printf("  +%d -%d\n", added, removed);
    apply_diff_tag(buffer, meta_tag, summary);
    g_free(summary);
    for (guint i = 0; i < lines->len; i++) {
        RhDiffLine *line = g_ptr_array_index(lines, i);
        char prefix = ' ';
        GtkTextTag *tag = NULL;
        if (line->kind == RH_DIFF_DELETE) {
            prefix = '-';
            tag = del_tag;
        } else if (line->kind == RH_DIFF_INSERT) {
            prefix = '+';
            tag = add_tag;
        }
        char *rendered = g_strdup_printf("%c %4d %4d | %s\n", prefix,
                                         line->old_line, line->new_line,
                                         line->text != NULL ? line->text : "");
        apply_diff_tag(buffer, tag, rendered);
        g_free(rendered);
    }
    rh_diff_free(lines);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                             window);
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
}
