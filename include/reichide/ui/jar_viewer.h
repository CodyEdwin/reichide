/*
 * reichide/ui/jar_viewer.h — read-only JAR/ZIP archive browser dialog.
 */
#ifndef REICHIDE_UI_JAR_VIEWER_H
#define REICHIDE_UI_JAR_VIEWER_H

#include <gtk/gtk.h>

void rh_jar_viewer_present(GtkWindow *parent, const char *path);
/* Open @path and immediately preview @entry_name (e.g. from a search result);
 * @line is a 0-based line to scroll to, or negative for the top. */
void rh_jar_viewer_present_entry_at(GtkWindow *parent, const char *path,
                                    const char *entry_name, int line);

#endif /* REICHIDE_UI_JAR_VIEWER_H */
