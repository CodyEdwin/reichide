/*
 * reichide/ui/new_java_dialog.h — New Java Type/Package/JUnit/Source Folder
 * wizards.
 */
#ifndef REICHIDE_UI_NEW_JAVA_DIALOG_H
#define REICHIDE_UI_NEW_JAVA_DIALOG_H

#include <gtk/gtk.h>

typedef void (*RhJavaWizardDoneFunc)(const char *path, gboolean is_dir,
                                     gpointer user_data);

void rh_java_type_wizard_present(GtkWindow *parent, const char *project_root,
                                 RhJavaWizardDoneFunc done, gpointer user_data);
void rh_java_package_wizard_present(GtkWindow *parent,
                                    const char *project_root,
                                    RhJavaWizardDoneFunc done,
                                    gpointer user_data);
void rh_java_junit_wizard_present(GtkWindow *parent, const char *project_root,
                                  RhJavaWizardDoneFunc done, gpointer user_data);
void rh_java_source_folder_wizard_present(GtkWindow *parent,
                                          const char *project_root,
                                          RhJavaWizardDoneFunc done,
                                          gpointer user_data);

#endif /* REICHIDE_UI_NEW_JAVA_DIALOG_H */
