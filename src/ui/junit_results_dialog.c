/*
 * reichide/ui/junit_results_dialog.c — JUnit failure list and detail viewer.
 */
#include "reichide/ui/junit_results_dialog.h"

#include "reichide/ui/diff_dialog.h"

#include <string.h>

typedef struct {
    GtkWindow *window;
    GPtrArray *failures;
    RhJunitRerunFunc rerun_cb;
    gpointer user_data;
    GtkWidget *list;
    GtkTextBuffer *detail;
    GtkWidget *diff_button;
    RhJunitFailure *selected;
} JunitDialog;

static void junit_dialog_free(JunitDialog *dlg) {
    if (dlg == NULL) {
        return;
    }
    if (dlg->failures != NULL) {
        g_ptr_array_unref(dlg->failures);
    }
    g_free(dlg);
}

static void on_dialog_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    junit_dialog_free(user_data);
}

static void show_failure_detail(JunitDialog *dlg, RhJunitFailure *f) {
    dlg->selected = f;
    if (f == NULL) {
        gtk_text_buffer_set_text(dlg->detail, "Select a failed test.", -1);
        gtk_widget_set_sensitive(dlg->diff_button, FALSE);
        return;
    }
    GString *text = g_string_new(NULL);
    g_string_append_printf(text, "%s.%s\n", f->class_name, f->test_name);
    if (f->type != NULL && f->type[0] != '\0') {
        g_string_append_printf(text, "%s\n", f->type);
    }
    if (f->message != NULL && f->message[0] != '\0') {
        g_string_append_printf(text, "\n%s\n", f->message);
    }
    if (f->expected != NULL && f->expected[0] != '\0' &&
        f->actual != NULL && f->actual[0] != '\0') {
        g_string_append_printf(text, "\nExpected: %s\nActual:   %s\n",
                               f->expected, f->actual);
    }
    if (f->detail != NULL && f->detail[0] != '\0') {
        g_string_append_printf(text, "\n%s\n", f->detail);
    }
    gtk_text_buffer_set_text(dlg->detail, text->str, -1);
    g_string_free(text, TRUE);
    gboolean has_diff = f->expected != NULL && f->expected[0] != '\0' &&
                        f->actual != NULL && f->actual[0] != '\0' &&
                        g_strcmp0(f->expected, f->actual) != 0;
    gtk_widget_set_sensitive(dlg->diff_button, has_diff);
}

static void on_failure_selected(GtkListBox *list, GtkListBoxRow *row,
                                gpointer user_data) {
    (void)list;
    JunitDialog *dlg = user_data;
    RhJunitFailure *f = row != NULL
        ? g_object_get_data(G_OBJECT(row), "rh-junit-failure") : NULL;
    show_failure_detail(dlg, f);
}

static void on_show_diff_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JunitDialog *dlg = user_data;
    if (dlg->selected == NULL) {
        return;
    }
    char *title = g_strdup_printf("Failure Diff — %s.%s",
                                  dlg->selected->class_name,
                                  dlg->selected->test_name);
    rh_diff_dialog_present(dlg->window, title, "Expected",
                           dlg->selected->expected, "Actual",
                           dlg->selected->actual);
    g_free(title);
}

static void on_rerun_clicked(GtkButton *button, gpointer user_data) {
    (void)button;
    JunitDialog *dlg = user_data;
    if (dlg->rerun_cb == NULL) {
        return;
    }
    GPtrArray *filters = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; dlg->failures != NULL && i < dlg->failures->len; i++) {
        RhJunitFailure *f = g_ptr_array_index(dlg->failures, i);
        char *filter = f->test_name != NULL && f->test_name[0] != '\0'
            ? g_strdup_printf("%s.%s", f->class_name, f->test_name)
            : g_strdup(f->class_name);
        g_ptr_array_add(filters, filter);
    }
    RhJunitRerunFunc cb = dlg->rerun_cb;
    gpointer data = dlg->user_data;
    cb(filters, data);
    g_ptr_array_unref(filters);
}

void rh_junit_results_dialog_present(GtkWindow *parent, const char *title,
                                     GPtrArray *failures,
                                     RhJunitRerunFunc rerun_cb,
                                     gpointer user_data) {
    JunitDialog *dlg = g_new0(JunitDialog, 1);
    dlg->failures = failures != NULL
        ? failures : g_ptr_array_new_with_free_func(rh_junit_failure_free);
    dlg->rerun_cb = rerun_cb;
    dlg->user_data = user_data;
    dlg->window = GTK_WINDOW(gtk_window_new());
    char *full_title = g_strdup_printf("%s — %u failed",
                                       title != NULL ? title : "Test Results",
                                       dlg->failures->len);
    gtk_window_set_title(dlg->window, full_title);
    g_free(full_title);
    if (parent != NULL) {
        gtk_window_set_transient_for(dlg->window, parent);
    }
    gtk_window_set_modal(dlg->window, TRUE);
    gtk_window_set_default_size(dlg->window, 860, 560);
    g_signal_connect(dlg->window, "destroy", G_CALLBACK(on_dialog_destroy), dlg);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);

    dlg->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(dlg->list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(dlg->list, "row-selected",
                     G_CALLBACK(on_failure_selected), dlg);
    for (guint i = 0; i < dlg->failures->len; i++) {
        RhJunitFailure *f = g_ptr_array_index(dlg->failures, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_margin_start(box, 4);
        gtk_widget_set_margin_end(box, 4);
        gtk_widget_set_margin_top(box, 3);
        gtk_widget_set_margin_bottom(box, 3);
        char *label_text = g_strdup_printf("%s.%s", f->class_name,
                                           f->test_name);
        GtkWidget *label = gtk_label_new(label_text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_add_css_class(label, "rh-problem-path");
        g_free(label_text);
        gtk_box_append(GTK_BOX(box), label);
        if (f->message != NULL && f->message[0] != '\0') {
            GtkWidget *msg = gtk_label_new(f->message);
            gtk_label_set_xalign(GTK_LABEL(msg), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(msg), PANGO_ELLIPSIZE_END);
            gtk_widget_add_css_class(msg, "rh-problem-message");
            gtk_box_append(GTK_BOX(box), msg);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-junit-failure", f);
        gtk_list_box_append(GTK_LIST_BOX(dlg->list), row);
    }
    GtkWidget *list_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(list_scroll),
                                  dlg->list);
    gtk_paned_set_start_child(GTK_PANED(paned), list_scroll);

    GtkWidget *preview = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(preview), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(preview), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(preview), GTK_WRAP_WORD_CHAR);
    dlg->detail = gtk_text_view_get_buffer(GTK_TEXT_VIEW(preview));
    gtk_text_buffer_set_text(dlg->detail,
                             "Select a failed test to view details.", -1);
    GtkWidget *preview_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(preview_scroll),
                                  preview);
    gtk_paned_set_end_child(GTK_PANED(paned), preview_scroll);
    gtk_paned_set_position(GTK_PANED(paned), 320);
    gtk_box_append(GTK_BOX(root), paned);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    dlg->diff_button = gtk_button_new_with_label("Show Failure Diff");
    gtk_widget_set_sensitive(dlg->diff_button, FALSE);
    g_signal_connect(dlg->diff_button, "clicked",
                     G_CALLBACK(on_show_diff_clicked), dlg);
    gtk_box_append(GTK_BOX(buttons), dlg->diff_button);
    GtkWidget *rerun = gtk_button_new_with_label("Re-run Failed Tests");
    gtk_widget_add_css_class(rerun, "suggested-action");
    g_signal_connect(rerun, "clicked", G_CALLBACK(on_rerun_clicked), dlg);
    gtk_box_append(GTK_BOX(buttons), rerun);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                             dlg->window);
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(root), buttons);
    gtk_window_set_child(dlg->window, root);
    gtk_window_present(dlg->window);
    if (dlg->failures->len > 0) {
        gtk_list_box_select_row(GTK_LIST_BOX(dlg->list),
                                gtk_list_box_get_row_at_index(
                                    GTK_LIST_BOX(dlg->list), 0));
    }
}
