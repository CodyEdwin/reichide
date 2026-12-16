/*
 * reichide/ui/new_java_dialog.c — Java creation wizards.
 */
#include "reichide/ui/new_java_dialog.h"

#include "reichide/core/fileops.h"
#include "reichide/core/javagen.h"
#include "reichide/core/project.h"
#include "reichide/core/util.h"

#include <glib/gstdio.h>
#include <string.h>

typedef enum {
    WIZARD_TYPE = 0,
    WIZARD_PACKAGE,
    WIZARD_JUNIT,
    WIZARD_SOURCE_FOLDER,
} WizardMode;

typedef struct {
    GtkWindow *window;
    GtkEntry *type_entry;
    GtkEntry *package_entry;
    GtkDropDown *kind_dropdown;
    GtkEntry *super_entry;
    GtkEntry *interfaces_entry;
    GtkCheckButton *main_check;
    GtkCheckButton *ctor_check;
    GtkEntry *method_entry;
    GtkDropDown *framework_dropdown;
    GtkEntry *folder_entry;
    GtkLabel *error_label;
    GtkLabel *hint_label;
    WizardMode mode;
    char *project_root;
    RhJavaWizardDoneFunc done;
    gpointer user_data;
} JavaWizard;

static GtkWidget *wizard_row(GtkGrid *grid, int row, const char *label_text,
                             GtkWidget *widget) {
    GtkWidget *label = gtk_label_new(label_text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_hexpand(widget, TRUE);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
    return widget;
}

static void wizard_set_error(JavaWizard *wiz, const char *message) {
    gtk_label_set_text(wiz->error_label, message != NULL ? message : "");
}

static char *package_to_relative(const char *package_name) {
    if (package_name == NULL || package_name[0] == '\0') {
        return g_strdup("");
    }
    char *copy = g_strdup(package_name);
    for (char *p = copy; *p != '\0'; p++) {
        if (*p == '.') {
            *p = G_DIR_SEPARATOR;
        }
    }
    return copy;
}

static char *join_java_path(const char *root, const char *package_name,
                            const char *file_name) {
    char *rel = package_to_relative(package_name);
    char *path = rel[0] != '\0' ? g_build_filename(root, rel, file_name, NULL)
                                : g_build_filename(root, file_name, NULL);
    g_free(rel);
    return path;
}

static gboolean ensure_parent_dir(const char *path, GError **error) {
    char *dir = g_path_get_dirname(path);
    int rc = g_mkdir_with_parents(dir, 0755);
    if (rc != 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot create folder %s", dir);
        g_free(dir);
        return FALSE;
    }
    g_free(dir);
    return TRUE;
}

static void on_submit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    JavaWizard *wiz = user_data;
    GError *error = NULL;
    if (wiz->mode == WIZARD_SOURCE_FOLDER) {
        char *rel = rh_strdup_trim(gtk_editable_get_text(
            GTK_EDITABLE(wiz->folder_entry)));
        if (rel == NULL || rel[0] == '\0' || g_path_is_absolute(rel) ||
            strstr(rel, "..") != NULL) {
            wizard_set_error(wiz, "Enter a relative folder path without '..'");
            g_free(rel);
            return;
        }
        char *target = g_build_filename(wiz->project_root, rel, NULL);
        g_free(rel);
        if (!rh_fileops_path_within(wiz->project_root, target)) {
            wizard_set_error(wiz, "Folder must stay inside the project");
            g_free(target);
            return;
        }
        if (g_file_test(target, G_FILE_TEST_EXISTS)) {
            wizard_set_error(wiz, "That folder already exists");
            g_free(target);
            return;
        }
        if (g_mkdir_with_parents(target, 0755) != 0) {
            wizard_set_error(wiz, "Cannot create source folder");
            g_free(target);
            return;
        }
        char *result = g_canonicalize_filename(target, NULL);
        g_free(target);
        RhJavaWizardDoneFunc done = wiz->done;
        gpointer done_data = wiz->user_data;
        gtk_window_destroy(wiz->window);
        if (done != NULL) {
            done(result, TRUE, done_data);
        }
        g_free(result);
        return;
    }
    char *package_name = rh_strdup_trim(gtk_editable_get_text(
        GTK_EDITABLE(wiz->package_entry)));
    if (!rh_project_validate_package(package_name, TRUE, &error)) {
        wizard_set_error(wiz, error != NULL ? error->message : "Invalid package");
        g_clear_error(&error);
        g_free(package_name);
        return;
    }
    if (wiz->mode == WIZARD_PACKAGE) {
        char *root = rh_javagen_source_root(wiz->project_root, FALSE);
        char *rel = package_to_relative(package_name);
        char *target = rel[0] != '\0' ? g_build_filename(root, rel, NULL)
                                      : g_strdup(root);
        g_free(rel);
        g_free(root);
        if (g_file_test(target, G_FILE_TEST_EXISTS)) {
            wizard_set_error(wiz, "Package already exists");
            g_free(target);
            g_free(package_name);
            return;
        }
        if (g_mkdir_with_parents(target, 0755) != 0) {
            wizard_set_error(wiz, "Cannot create package directory");
            g_free(target);
            g_free(package_name);
            return;
        }
        char *canonical = g_canonicalize_filename(target, NULL);
        g_free(target);
        RhJavaWizardDoneFunc done = wiz->done;
        gpointer done_data = wiz->user_data;
        gtk_window_destroy(wiz->window);
        if (done != NULL) {
            done(canonical, TRUE, done_data);
        }
        g_free(canonical);
        g_free(package_name);
        return;
    }
    char *type_name = rh_strdup_trim(gtk_editable_get_text(
        GTK_EDITABLE(wiz->type_entry)));
    if (!rh_project_validate_class_name(type_name, &error)) {
        wizard_set_error(wiz, error != NULL ? error->message
                                            : "Invalid type name");
        g_clear_error(&error);
        g_free(type_name);
        g_free(package_name);
        return;
    }
    char *content = NULL;
    char *file_name = g_strdup_printf("%s.java", type_name);
    if (wiz->mode == WIZARD_JUNIT) {
        char *method = rh_strdup_trim(gtk_editable_get_text(
            GTK_EDITABLE(wiz->method_entry)));
        if (!rh_project_validate_class_name(method, &error)) {
            wizard_set_error(wiz, error != NULL ? error->message
                                                : "Invalid test method name");
            g_clear_error(&error);
            g_free(method);
            g_free(type_name);
            g_free(package_name);
            g_free(file_name);
            return;
        }
        guint selected = wiz->framework_dropdown != NULL
            ? gtk_drop_down_get_selected(wiz->framework_dropdown) : 0;
        content = rh_javagen_junit_test(package_name, type_name, method,
                                        selected == 0);
        g_free(method);
    } else {
        guint kind_index = wiz->kind_dropdown != NULL
            ? gtk_drop_down_get_selected(wiz->kind_dropdown) : 0;
        RhJavaTypeKind kind = (RhJavaTypeKind)MIN(kind_index, 4u);
        char *super_name = rh_strdup_trim(gtk_editable_get_text(
            GTK_EDITABLE(wiz->super_entry)));
        char *interfaces = rh_strdup_trim(gtk_editable_get_text(
            GTK_EDITABLE(wiz->interfaces_entry)));
        gboolean add_main = wiz->main_check != NULL &&
            gtk_check_button_get_active(wiz->main_check);
        gboolean add_ctor = wiz->ctor_check != NULL &&
            gtk_check_button_get_active(wiz->ctor_check);
        content = rh_javagen_type(package_name, type_name, kind,
                                  super_name, interfaces, add_main, add_ctor);
        g_free(super_name);
        g_free(interfaces);
    }
    char *source_root = rh_javagen_source_root(
        wiz->project_root, wiz->mode == WIZARD_JUNIT);
    char *path = join_java_path(source_root, package_name, file_name);
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
        wizard_set_error(wiz, "A file with that name already exists");
        g_free(path);
        g_free(source_root);
        g_free(file_name);
        g_free(content);
        g_free(type_name);
        g_free(package_name);
        return;
    }
    if (!ensure_parent_dir(path, &error) ||
        !g_file_set_contents(path, content, -1, &error)) {
        wizard_set_error(wiz, error != NULL ? error->message
                                            : "Cannot write source file");
        g_clear_error(&error);
        g_free(path);
        g_free(source_root);
        g_free(file_name);
        g_free(content);
        g_free(type_name);
        g_free(package_name);
        return;
    }
    char *canonical = g_canonicalize_filename(path, NULL);
    g_free(path);
    g_free(source_root);
    g_free(file_name);
    g_free(content);
    g_free(type_name);
    g_free(package_name);
    RhJavaWizardDoneFunc done = wiz->done;
    gpointer done_data = wiz->user_data;
    gtk_window_destroy(wiz->window);
    if (done != NULL) {
        done(canonical, FALSE, done_data);
    }
    g_free(canonical);
}

static void on_destroy(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    JavaWizard *wiz = user_data;
    g_free(wiz->project_root);
    g_free(wiz);
}

static JavaWizard *wizard_new(GtkWindow *parent, const char *title,
                              const char *project_root, WizardMode mode,
                              RhJavaWizardDoneFunc done, gpointer user_data) {
    JavaWizard *wiz = g_new0(JavaWizard, 1);
    wiz->mode = mode;
    wiz->project_root = g_strdup(project_root);
    wiz->done = done;
    wiz->user_data = user_data;
    wiz->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(wiz->window, title);
    if (parent != NULL) {
        gtk_window_set_transient_for(wiz->window, parent);
    }
    gtk_window_set_modal(wiz->window, TRUE);
    gtk_window_set_default_size(wiz->window, 500, 360);
    g_signal_connect(wiz->window, "destroy", G_CALLBACK(on_destroy), wiz);
    return wiz;
}

static void wizard_finish(JavaWizard *wiz, GtkWidget *box) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_widget_set_hexpand(grid, TRUE);
    gtk_box_append(GTK_BOX(box), grid);
    int row = 0;
    if (wiz->mode == WIZARD_TYPE || wiz->mode == WIZARD_JUNIT) {
        wiz->type_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->type_entry,
            wiz->mode == WIZARD_JUNIT ? "CalculatorTest" : "MyClass");
        wizard_row(GTK_GRID(grid), row++, wiz->mode == WIZARD_JUNIT
            ? "Test class name" : "Type name", GTK_WIDGET(wiz->type_entry));
        wiz->package_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->package_entry, "com.example");
        wizard_row(GTK_GRID(grid), row++, "Package",
                   GTK_WIDGET(wiz->package_entry));
    } else if (wiz->mode == WIZARD_PACKAGE) {
        wiz->package_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->package_entry, "com.example.newpkg");
        wizard_row(GTK_GRID(grid), row++, "New package",
                   GTK_WIDGET(wiz->package_entry));
    } else {
        wiz->folder_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->folder_entry,
                                       "src/integration-test/java");
        wizard_row(GTK_GRID(grid), row++, "Folder path",
                   GTK_WIDGET(wiz->folder_entry));
    }
    if (wiz->mode == WIZARD_TYPE) {
        GtkStringList *kinds = gtk_string_list_new(NULL);
        gtk_string_list_append(kinds, "Class");
        gtk_string_list_append(kinds, "Interface");
        gtk_string_list_append(kinds, "Enum");
        gtk_string_list_append(kinds, "Record");
        gtk_string_list_append(kinds, "Annotation");
        wiz->kind_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(
            G_LIST_MODEL(kinds), NULL));
        g_object_unref(kinds);
        wizard_row(GTK_GRID(grid), row++, "Kind", GTK_WIDGET(wiz->kind_dropdown));
        wiz->super_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->super_entry, "optional superclass");
        wizard_row(GTK_GRID(grid), row++, "Superclass", GTK_WIDGET(wiz->super_entry));
        wiz->interfaces_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->interfaces_entry,
                                       "optional, comma separated");
        wizard_row(GTK_GRID(grid), row++, "Interfaces",
                   GTK_WIDGET(wiz->interfaces_entry));
        wiz->main_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(
            "Add public static void main(String[] args)"));
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(wiz->main_check), 0, row++, 2, 1);
        wiz->ctor_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(
            "Add default constructor"));
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(wiz->ctor_check), 0, row++, 2, 1);
        gtk_check_button_set_active(wiz->main_check, TRUE);
    } else if (wiz->mode == WIZARD_JUNIT) {
        wiz->method_entry = GTK_ENTRY(gtk_entry_new());
        gtk_entry_set_placeholder_text(wiz->method_entry, "testSomething");
        wizard_row(GTK_GRID(grid), row++, "Test method",
                   GTK_WIDGET(wiz->method_entry));
        GtkStringList *frameworks = gtk_string_list_new(NULL);
        gtk_string_list_append(frameworks, "JUnit 5 (Jupiter)");
        gtk_string_list_append(frameworks, "JUnit 4");
        wiz->framework_dropdown = GTK_DROP_DOWN(gtk_drop_down_new(
            G_LIST_MODEL(frameworks), NULL));
        g_object_unref(frameworks);
        wizard_row(GTK_GRID(grid), row++, "Framework",
                   GTK_WIDGET(wiz->framework_dropdown));
    }
    wiz->hint_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(wiz->hint_label, 0.0f);
    gtk_label_set_wrap(wiz->hint_label, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(wiz->hint_label), "dim-label");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(wiz->hint_label));
    wiz->error_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(wiz->error_label, 0.0f);
    gtk_label_set_wrap(wiz->error_label, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(wiz->error_label), "rh-dialog-error");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(wiz->error_label));
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                             wiz->window);
    GtkWidget *create = gtk_button_new_with_label("Create");
    gtk_widget_add_css_class(create, "suggested-action");
    g_signal_connect(create, "clicked", G_CALLBACK(on_submit), wiz);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), create);
    gtk_box_append(GTK_BOX(box), buttons);
    if (wiz->type_entry != NULL) {
        g_signal_connect(wiz->type_entry, "activate", G_CALLBACK(on_submit), wiz);
    }
    if (wiz->folder_entry != NULL) {
        g_signal_connect(wiz->folder_entry, "activate", G_CALLBACK(on_submit), wiz);
    }
    if (wiz->package_entry != NULL) {
        g_signal_connect(wiz->package_entry, "activate", G_CALLBACK(on_submit), wiz);
    }
    gtk_window_present(wiz->window);
    if (wiz->type_entry != NULL) {
        gtk_widget_grab_focus(GTK_WIDGET(wiz->type_entry));
    } else if (wiz->package_entry != NULL) {
        gtk_widget_grab_focus(GTK_WIDGET(wiz->package_entry));
    } else if (wiz->folder_entry != NULL) {
        gtk_widget_grab_focus(GTK_WIDGET(wiz->folder_entry));
    }
}

/* We split wizard_finish building into two paths because widgets must be
 * created before finish appends rows; the implementation below constructs
 * the box first, then calls wizard_finish. */

void rh_java_type_wizard_present(GtkWindow *parent, const char *project_root,
                                 RhJavaWizardDoneFunc done, gpointer user_data) {
    if (project_root == NULL) {
        return;
    }
    JavaWizard *wiz = wizard_new(parent, "New Java Type", project_root,
                                 WIZARD_TYPE, done, user_data);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(wiz->window, box);
    /* Build rows manually because wizard_finish creates its own grid? It
     * appends to box, so just call it after creating entries is wrong: move
     * entry construction to finish by passing box directly. */
    wizard_finish(wiz, box);
    gtk_label_set_text(wiz->hint_label,
        "Creates the source file under the project's main Java source root.");
}

void rh_java_package_wizard_present(GtkWindow *parent,
                                    const char *project_root,
                                    RhJavaWizardDoneFunc done,
                                    gpointer user_data) {
    if (project_root == NULL) {
        return;
    }
    JavaWizard *wiz = wizard_new(parent, "New Java Package", project_root,
                                 WIZARD_PACKAGE, done, user_data);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(wiz->window, box);
    wizard_finish(wiz, box);
    gtk_label_set_text(wiz->hint_label,
        "Creates the package directory under src/main/java (or the project root).");
}

void rh_java_junit_wizard_present(GtkWindow *parent, const char *project_root,
                                  RhJavaWizardDoneFunc done, gpointer user_data) {
    if (project_root == NULL) {
        return;
    }
    JavaWizard *wiz = wizard_new(parent, "New JUnit Test Case", project_root,
                                 WIZARD_JUNIT, done, user_data);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(wiz->window, box);
    wizard_finish(wiz, box);
    gtk_label_set_text(wiz->hint_label,
        "Creates the test class under src/test/java (or the project root).");
}

void rh_java_source_folder_wizard_present(GtkWindow *parent,
                                          const char *project_root,
                                          RhJavaWizardDoneFunc done,
                                          gpointer user_data) {
    if (project_root == NULL) {
        return;
    }
    JavaWizard *wiz = wizard_new(parent, "New Source Folder", project_root,
                                 WIZARD_SOURCE_FOLDER, done, user_data);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(wiz->window, box);
    wizard_finish(wiz, box);
    gtk_label_set_text(wiz->hint_label,
        "Creates a folder inside the project (for example a custom source folder).");
}
