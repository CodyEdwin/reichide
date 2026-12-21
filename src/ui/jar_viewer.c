/*
 * reichide/ui/jar_viewer.c — JAR/ZIP entry list and content preview.
 */
#include "reichide/ui/jar_viewer.h"

#include "reichide/core/zip.h"

#include <string.h>

typedef struct {
    GtkWindow *window;
    char *path;
    RhZip *zip;
    GtkWidget *search;
    GtkWidget *list;
    GtkWidget *preview;
    GtkWidget *status;
    GtkTextBuffer *preview_buffer;
} JarViewer;

static void jar_viewer_free(JarViewer *viewer) {
    if (viewer == NULL) {
        return;
    }
    rh_zip_free(viewer->zip);
    g_free(viewer->path);
    g_free(viewer);
}

static void on_viewer_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    jar_viewer_free(user_data);
}

static gboolean data_looks_text(const char *data, gsize len) {
    if (len == 0) {
        return TRUE;
    }
    if (!g_utf8_validate(data, (gssize)len, NULL)) {
        return FALSE;
    }
    gsize check = MIN(len, 8192u);
    for (gsize i = 0; i < check; i++) {
        unsigned char c = (unsigned char)data[i];
        if (c == 0 || (c < 0x20 && c != '\n' && c != '\r' && c != '\t')) {
            return FALSE;
        }
    }
    return TRUE;
}

static char *hex_dump(const guint8 *data, gsize len) {
    GString *out = g_string_new(NULL);
    gsize limit = MIN(len, 4096u);
    for (gsize off = 0; off < limit; off += 16) {
        g_string_append_printf(out, "%08zx  ", off);
        for (gsize i = 0; i < 16; i++) {
            if (off + i < limit) {
                g_string_append_printf(out, "%02x ", data[off + i]);
            } else {
                g_string_append(out, "   ");
            }
            if (i == 7) {
                g_string_append_c(out, ' ');
            }
        }
        g_string_append(out, " |");
        for (gsize i = 0; i < 16 && off + i < limit; i++) {
            unsigned char c = data[off + i];
            g_string_append_c(out, (c >= 0x20 && c < 0x7f) ? (char)c : '.');
        }
        g_string_append(out, "|\n");
    }
    if (len > limit) {
        g_string_append_printf(out, "\n… %zu more bytes", len - limit);
    }
    return g_string_free(out, FALSE);
}

static void jar_viewer_show_entry(JarViewer *viewer, int index, int line0) {
    if (viewer == NULL || viewer->zip == NULL) {
        return;
    }
    if (index < 0 || (guint)index >= rh_zip_entry_count(viewer->zip)) {
        return;
    }
    const RhZipEntry *entry = rh_zip_entry_get(viewer->zip, (guint)index);
    char *data = NULL;
    gsize len = 0;
    GError *error = NULL;
    if (!rh_zip_read_entry(viewer->zip, (guint)index, &data, &len, &error)) {
        char *msg = g_strdup_printf("Cannot read %s: %s",
                                    entry != NULL ? entry->name : "",
                                    error != NULL ? error->message
                                                  : "unknown error");
        g_clear_error(&error);
        gtk_text_buffer_set_text(viewer->preview_buffer, msg, -1);
        g_free(msg);
        return;
    }
    char *shown = NULL;
    if (data_looks_text(data, len)) {
        gsize copy_len = MIN(len, 256u * 1024u);
        shown = g_strndup(data, copy_len);
        if (len > copy_len) {
            char *more = g_strdup_printf("%s\n\n… preview truncated (%zu bytes total)",
                                         shown, len);
            g_free(shown);
            shown = more;
        }
    } else {
        shown = hex_dump((const guint8 *)data, len);
    }
    gtk_text_buffer_set_text(viewer->preview_buffer,
                             shown != NULL ? shown : "", -1);
    g_free(shown);
    g_free(data);
    if (entry != NULL && viewer->status != NULL) {
        const char *method = entry->method == 8 ? "deflate"
                            : entry->method == 0 ? "stored" : "other";
        char *text = g_strdup_printf("%s · %zu bytes (%s)", entry->name,
                                     len, method);
        gtk_label_set_text(GTK_LABEL(viewer->status), text);
        g_free(text);
    }
    if (line0 >= 0) {
        int lines = gtk_text_buffer_get_line_count(viewer->preview_buffer);
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_line(viewer->preview_buffer, &iter,
                                         MIN(line0, MAX(0, lines - 1)));
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(viewer->preview), &iter,
                                     0.1, FALSE, 0.0, 0.0);
    }
}

static void on_entry_activated(GtkListBox *list, GtkListBoxRow *row,
                               gpointer user_data) {
    (void)list;
    JarViewer *viewer = user_data;
    if (viewer == NULL || row == NULL) {
        return;
    }
    int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row),
                                                  "rh-zip-index")) - 1;
    jar_viewer_show_entry(viewer, index, -1);
}

static void on_filter_changed(GtkEditable *editable, gpointer user_data) {
    JarViewer *viewer = user_data;
    const char *raw = gtk_editable_get_text(editable);
    char *folded = g_utf8_casefold(raw != NULL ? raw : "", -1);
    for (GtkWidget *row = gtk_widget_get_first_child(viewer->list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
        const char *name = g_object_get_data(G_OBJECT(row), "rh-search");
        gboolean visible = folded[0] == '\0' ||
                           (name != NULL && strstr(name, folded) != NULL);
        gtk_widget_set_visible(row, visible);
    }
    g_free(folded);
}

static void jar_viewer_present_internal(GtkWindow *parent, const char *path,
                                        const char *entry_name, int line0) {
    if (path == NULL || path[0] == '\0') {
        return;
    }
    GError *error = NULL;
    RhZip *zip = rh_zip_open(path, &error);
    if (zip == NULL) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new(
            "Cannot open archive");
        gtk_alert_dialog_set_detail(dialog,
                                    error != NULL ? error->message
                                                  : "Unknown error");
        gtk_alert_dialog_show(dialog, parent);
        g_object_unref(dialog);
        g_clear_error(&error);
        return;
    }
    JarViewer *viewer = g_new0(JarViewer, 1);
    viewer->path = g_strdup(path);
    viewer->zip = zip;
    viewer->window = GTK_WINDOW(gtk_window_new());
    char *base = g_path_get_basename(path);
    char *title = g_strdup_printf("JAR Viewer — %s", base);
    g_free(base);
    gtk_window_set_title(viewer->window, title);
    g_free(title);
    if (parent != NULL) {
        gtk_window_set_transient_for(viewer->window, parent);
    }
    gtk_window_set_modal(viewer->window, TRUE);
    gtk_window_set_default_size(viewer->window, 900, 620);
    g_signal_connect(viewer->window, "destroy",
                     G_CALLBACK(on_viewer_destroy), viewer);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    viewer->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(viewer->search),
                                          "Filter entries");
    gtk_widget_set_hexpand(viewer->search, TRUE);
    g_signal_connect(viewer->search, "changed",
                     G_CALLBACK(on_filter_changed), viewer);
    gtk_box_append(GTK_BOX(top), viewer->search);
    gtk_box_append(GTK_BOX(root), top);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    viewer->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(viewer->list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(viewer->list, "row-activated",
                     G_CALLBACK(on_entry_activated), viewer);
    guint entries = rh_zip_entry_count(zip);
    for (guint i = 0; i < entries; i++) {
        const RhZipEntry *entry = rh_zip_entry_get(zip, i);
        if (entry == NULL || entry->is_dir) {
            continue;
        }
        char *detail = g_strdup_printf("%zu B", entry->uncompressed_size);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_margin_start(box, 4);
        gtk_widget_set_margin_end(box, 4);
        gtk_widget_set_margin_top(box, 2);
        gtk_widget_set_margin_bottom(box, 2);
        GtkWidget *name = gtk_label_new(entry->name);
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_widget_set_hexpand(name, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
        gtk_box_append(GTK_BOX(box), name);
        GtkWidget *size = gtk_label_new(detail);
        gtk_widget_add_css_class(size, "dim-label");
        gtk_box_append(GTK_BOX(box), size);
        g_free(detail);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        g_object_set_data(G_OBJECT(row), "rh-zip-index",
                          GINT_TO_POINTER((int)i + 1));
        g_object_set_data_full(G_OBJECT(row), "rh-search",
                               g_utf8_casefold(entry->name, -1), g_free);
        gtk_list_box_append(GTK_LIST_BOX(viewer->list), row);
    }
    if (entry_name != NULL && entry_name[0] != '\0') {
        GtkListBoxRow *target = NULL;
        int target_index = -1;
        for (GtkWidget *child = gtk_widget_get_first_child(viewer->list);
             child != NULL; child = gtk_widget_get_next_sibling(child)) {
            int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child),
                                                        "rh-zip-index")) - 1;
            const RhZipEntry *entry = idx >= 0
                ? rh_zip_entry_get(zip, (guint)idx) : NULL;
            if (entry != NULL && g_strcmp0(entry->name, entry_name) == 0) {
                target = GTK_LIST_BOX_ROW(child);
                target_index = idx;
                break;
            }
        }
        if (target != NULL) {
            gtk_list_box_select_row(GTK_LIST_BOX(viewer->list), target);
            jar_viewer_show_entry(viewer, target_index, line0);
        }
    }
    GtkWidget *list_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(list_scroll),
                                  viewer->list);
    gtk_paned_set_start_child(GTK_PANED(paned), list_scroll);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);

    viewer->preview = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(viewer->preview), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(viewer->preview), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(viewer->preview),
                                GTK_WRAP_NONE);
    viewer->preview_buffer = gtk_text_view_get_buffer(
        GTK_TEXT_VIEW(viewer->preview));
    gtk_text_buffer_set_text(viewer->preview_buffer,
                             "Select an entry to view its contents.", -1);
    GtkWidget *preview_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(preview_scroll),
                                  viewer->preview);
    gtk_paned_set_end_child(GTK_PANED(paned), preview_scroll);
    gtk_paned_set_position(GTK_PANED(paned), 340);
    gtk_box_append(GTK_BOX(root), paned);

    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    viewer->status = gtk_label_new("JAR entry preview");
    gtk_label_set_xalign(GTK_LABEL(viewer->status), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(viewer->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(viewer->status, TRUE);
    gtk_widget_add_css_class(viewer->status, "dim-label");
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                             viewer->window);
    gtk_box_append(GTK_BOX(bottom), viewer->status);
    gtk_box_append(GTK_BOX(bottom), close);
    gtk_box_append(GTK_BOX(root), bottom);
    gtk_window_set_child(viewer->window, root);
    gtk_window_present(viewer->window);
}


void rh_jar_viewer_present(GtkWindow *parent, const char *path) {
    jar_viewer_present_internal(parent, path, NULL, -1);
}

void rh_jar_viewer_present_entry_at(GtkWindow *parent, const char *path,
                                    const char *entry_name, int line) {
    jar_viewer_present_internal(parent, path, entry_name, line);
}
