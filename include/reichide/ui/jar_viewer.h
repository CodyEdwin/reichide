/*
 * reichide/ui/jar_viewer.h — read-only JAR/ZIP archive browser dialog.
 */
#ifndef REICHIDE_UI_JAR_VIEWER_H
#define REICHIDE_UI_JAR_VIEWER_H

#include <gtk/gtk.h>

void rh_jar_viewer_present(GtkWindow *parent, const char *path);

#endif /* REICHIDE_UI_JAR_VIEWER_H */
