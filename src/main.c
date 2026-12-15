/*
 * reichide/main.c — process entry point.
 *
 * Responsibility: parse the tiny set of startup flags (`--version`, `--help`,
 * `--smoke`) and run the GTK application. Business logic lives in ui/app.c;
 * this file stays deliberately small so the UI can be smoke-tested without
 * argument parsing side effects.
 */
#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>

#include "reichide/core/util.h"
#include "reichide/ui/app.h"

static void print_usage(const char *argv0) {
    printf("Usage: %s [--smoke] [--version] [--help]\n", argv0);
    printf("  --smoke     open the window and exit automatically (test mode)\n");
    printf("  --version   print version and exit\n");
}

int main(int argc, char **argv) {
    gboolean smoke = FALSE;
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 1; i < argc; i++) {
        if (g_strcmp0(argv[i], "--version") == 0 ||
            g_strcmp0(argv[i], "-v") == 0) {
            printf("%s %s\n", RH_APP_NAME, RH_VERSION);
            return 0;
        }
        if (g_strcmp0(argv[i], "--help") == 0 ||
            g_strcmp0(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        if (g_strcmp0(argv[i], "--smoke") == 0) {
            smoke = TRUE;
            continue;
        }
        if (argv[i][0] == '-') {
            fprintf(stderr, "reichide: unknown argument: %s\n", argv[i]);
            print_usage(argv[0]);
            g_ptr_array_unref(paths);
            return 2;
        }
        g_ptr_array_add(paths, g_strdup(argv[i]));
    }

    /* Pass only argv[0] to GTK so our flags never clash with GOptionContext. */
    char *gtk_argv[] = {argv[0], NULL};
    int gtk_argc = 1;
    GtkApplication *gtk_app = gtk_application_new(
        RH_APP_ID, G_APPLICATION_NON_UNIQUE);
    RhApp *app = rh_app_new(gtk_app, smoke);
    for (guint i = 0; i < paths->len; i++) {
        rh_app_add_initial_path(app, g_ptr_array_index(paths, i));
    }
    g_ptr_array_unref(paths);
    g_signal_connect(gtk_app, "startup", G_CALLBACK(rh_app_startup), app);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(rh_app_activate), app);
    g_signal_connect(gtk_app, "shutdown", G_CALLBACK(rh_app_shutdown), app);
    int status = g_application_run(G_APPLICATION(gtk_app), gtk_argc, gtk_argv);
    rh_app_free(app);
    g_object_unref(gtk_app);
    return status;
}
