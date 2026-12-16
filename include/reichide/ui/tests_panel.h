/*
 * reichide/ui/tests_panel.h — JUnit test explorer sidebar view.
 */
#ifndef REICHIDE_UI_TESTS_PANEL_H
#define REICHIDE_UI_TESTS_PANEL_H

#include <gtk/gtk.h>

typedef struct {
    char *path;
    char *class_name;
    char *method_name; /* NULL for class-level run */
    char *framework;
    int line;          /* 1-based */
} RhTestEntry;

void rh_test_entry_free(gpointer data);
void rh_test_entries_free(GPtrArray *entries);

typedef struct _RhTestsPanel RhTestsPanel;
typedef void (*RhTestsRunFunc)(const char *path, const char *class_name,
                               const char *method, gboolean debug,
                               gpointer user_data);
typedef void (*RhTestsRefreshFunc)(gpointer user_data);

RhTestsPanel *rh_tests_panel_new(RhTestsRunFunc run_cb,
                                 RhTestsRefreshFunc refresh_cb,
                                 gpointer user_data);
void rh_tests_panel_free(RhTestsPanel *self);
GtkWidget *rh_tests_panel_get_widget(RhTestsPanel *self);
void rh_tests_panel_set_tests(RhTestsPanel *self, GPtrArray *entries);
void rh_tests_panel_set_root(RhTestsPanel *self, const char *root);

#endif /* REICHIDE_UI_TESTS_PANEL_H */
