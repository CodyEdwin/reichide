/*
 * reichide/ui/refactor_preview.c — changed-files + diff refactoring preview.
 */
#include "reichide/ui/refactor_preview.h"

#include "reichide/core/diff.h"

#include <string.h>

typedef struct {
    char *path;
    char *before;
    char *after;
    int added;
    int removed;
} PreviewFile;

typedef struct {
    GtkWindow *window;
    GPtrArray *files; /* PreviewFile* */
    GtkListBox *list;
    GtkTextView *diff_view;
    GtkTextBuffer *diff_buffer;
    GtkLabel *summary;
    RhRefactorPreviewApplyFunc on_apply;
    RhRefactorPreviewDestroyFunc on_destroy;
    gpointer user_data;
    gboolean destroyed;
} PreviewDialog;

static void preview_file_free(gpointer data) {
    PreviewFile *file = data;
    if (file == NULL) {
        return;
    }
    g_free(file->path);
    g_free(file->before);
    g_free(file->after);
    g_free(file);
}

static void insert_diff_text(GtkTextBuffer *buffer, GtkTextTag *tag,
                             const char *text) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    if (tag != NULL && text != NULL && text[0] != '\0') {
        gtk_text_buffer_insert_with_tags(buffer, &end, text, -1, tag, NULL);
    } else {
        gtk_text_buffer_insert(buffer, &end, text != NULL ? text : "", -1);
    }
}

static void preview_render_diff(PreviewDialog *self, guint index) {
    if (self == NULL || self->diff_buffer == NULL ||
        index >= self->files->len) {
        return;
    }
    PreviewFile *file = g_ptr_array_index(self->files, index);
    GtkTextBuffer *buffer = self->diff_buffer;
    GtkTextTagTable *tags = gtk_text_buffer_get_tag_table(buffer);
    GtkTextTag *del_tag = gtk_text_tag_table_lookup(tags, "preview-del");
    GtkTextTag *add_tag = gtk_text_tag_table_lookup(tags, "preview-add");
    GtkTextTag *meta_tag = gtk_text_tag_table_lookup(tags, "preview-meta");
    gtk_text_buffer_set_text(buffer, "", 0);
    char *header = g_strdup_printf("%s   +%d -%d\n\n", file->path,
                                   file->added, file->removed);
    insert_diff_text(buffer, meta_tag, header);
    g_free(header);
    GPtrArray *lines = rh_diff_lines(file->before, file->after);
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
        insert_diff_text(buffer, tag, rendered);
        g_free(rendered);
    }
    rh_diff_free(lines);
}

static void on_preview_row_selected(GtkListBox *list, GtkListBoxRow *row,
                                    gpointer user_data) {
    (void)list;
    PreviewDialog *self = user_data;
    if (row == NULL) {
        return;
    }
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row),
                                                  "rh-preview-index")) - 1;
    if (index >= 0) {
        preview_render_diff(self, (guint)index);
    }
}

static void on_preview_cancel(GtkButton *button, gpointer user_data) {
    (void)button;
    PreviewDialog *self = user_data;
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static void on_preview_apply(GtkButton *button, gpointer user_data) {
    (void)button;
    PreviewDialog *self = user_data;
    if (self->on_apply != NULL) {
        self->on_apply(self->user_data);
    }
    if (self->window != NULL) {
        gtk_window_destroy(self->window);
    }
}

static gboolean on_preview_key(GtkEventControllerKey *controller,
                               guint keyval, guint keycode,
                               GdkModifierType state, gpointer user_data) {
    (void)controller;
    (void)keycode;
    (void)state;
    PreviewDialog *self = user_data;
    if (keyval == GDK_KEY_Escape && self->window != NULL) {
        gtk_window_destroy(self->window);
        return TRUE;
    }
    return FALSE;
}

static void on_preview_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    PreviewDialog *self = user_data;
    if (self->destroyed) {
        return;
    }
    self->destroyed = TRUE;
    self->window = NULL;
    if (self->on_destroy != NULL) {
        self->on_destroy(self->user_data);
    }
    if (self->files != NULL) {
        g_ptr_array_unref(self->files);
    }
    g_free(self);
}

void rh_refactor_preview_present(GtkWindow *parent, const char *title,
                                 GPtrArray *files,
                                 RhRefactorPreviewApplyFunc on_apply,
                                 RhRefactorPreviewDestroyFunc on_destroy,
                                 gpointer user_data) {
    PreviewDialog *self = g_new0(PreviewDialog, 1);
    self->files = g_ptr_array_new_with_free_func(preview_file_free);
    for (guint i = 0; files != NULL && i < files->len; i++) {
        RhEditPreviewFile *source = g_ptr_array_index(files, i);
        PreviewFile *file = g_new0(PreviewFile, 1);
        file->path = g_strdup(source->path);
        file->before = g_strdup(source->before);
        file->after = g_strdup(source->after);
        file->added = source->added;
        file->removed = source->removed;
        g_ptr_array_add(self->files, file);
    }
    self->on_apply = on_apply;
    self->on_destroy = on_destroy;
    self->user_data = user_data;

    self->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(self->window,
                         title != NULL ? title : "Preview Changes");
    if (parent != NULL) {
        gtk_window_set_transient_for(self->window, parent);
    }
    gtk_window_set_modal(self->window, TRUE);
    gtk_window_set_default_size(self->window, 960, 640);
    g_signal_connect(self->window, "destroy",
                     G_CALLBACK(on_preview_destroy), self);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_preview_key), self);
    gtk_widget_add_controller(GTK_WIDGET(self->window), keys);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);

    self->summary = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(self->summary, 0.0f);
    char *summary_text = g_strdup_printf(
        "%u file%s changed — review the diff before applying",
        self->files->len, self->files->len == 1 ? "" : "s");
    gtk_label_set_text(self->summary, summary_text);
    g_free(summary_text);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(self->summary));

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    self->list = GTK_LIST_BOX(list);
    g_signal_connect(list, "row-selected",
                     G_CALLBACK(on_preview_row_selected), self);
    for (guint i = 0; i < self->files->len; i++) {
        PreviewFile *file = g_ptr_array_index(self->files, i);
        const char *base = file->path != NULL ? strrchr(file->path, '/') : NULL;
        base = base != NULL ? base + 1 : file->path;
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);
        gtk_widget_set_margin_start(box, 8);
        gtk_widget_set_margin_end(box, 8);
        GtkWidget *name = gtk_label_new(base);
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(name, "rh-dialog-title");
        char *detail_text = g_strdup_printf("+%d -%d · %s", file->added,
                                            file->removed, file->path);
        GtkWidget *detail = gtk_label_new(detail_text);
        g_free(detail_text);
        gtk_label_set_xalign(GTK_LABEL(detail), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_add_css_class(detail, "rh-dialog-detail");
        gtk_box_append(GTK_BOX(box), name);
        gtk_box_append(GTK_BOX(box), detail);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-preview-index",
                          GINT_TO_POINTER((gint)i + 1));
        gtk_list_box_append(self->list, row);
    }
    GtkWidget *list_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(list_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(list_scroll), list);
    gtk_paned_set_start_child(GTK_PANED(paned), list_scroll);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);

    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_NONE);
    self->diff_view = GTK_TEXT_VIEW(view);
    self->diff_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    gtk_text_buffer_create_tag(self->diff_buffer, "preview-del",
                               "foreground", "#e05a5a", NULL);
    gtk_text_buffer_create_tag(self->diff_buffer, "preview-add",
                               "foreground", "#3ddc84", NULL);
    gtk_text_buffer_create_tag(self->diff_buffer, "preview-meta",
                               "foreground", "#7b8794", NULL);
    GtkWidget *diff_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(diff_scroll), view);
    gtk_paned_set_end_child(GTK_PANED(paned), diff_scroll);
    gtk_paned_set_position(GTK_PANED(paned), 300);
    gtk_box_append(GTK_BOX(root), paned);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_preview_cancel), self);
    GtkWidget *apply = gtk_button_new_with_label("Apply Changes");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect(apply, "clicked", G_CALLBACK(on_preview_apply), self);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), apply);
    gtk_box_append(GTK_BOX(root), buttons);

    gtk_window_set_child(self->window, root);
    if (self->files->len > 0) {
        GtkListBoxRow *first = gtk_list_box_get_row_at_index(self->list, 0);
        if (first != NULL) {
            gtk_list_box_select_row(self->list, first);
        }
        preview_render_diff(self, 0);
    }
    gtk_window_present(self->window);
}
