/*
 * reichide/core/project.h — new Java project scaffolding.
 *
 * Responsibility: validate Java package/class names and create a new project
 * directory from a template (Gradle application, Gradle java-library, or a
 * plain Eclipse-style Java project) without overwriting anything. Files are
 * written atomically; any failure after creating the project directory
 * removes the partial directory so a failed wizard never leaves debris.
 *
 * Ownership: rh_project_create() stores a newly allocated canonical project
 * path in *@out_project_dir when non-NULL; caller frees with g_free().
 * Threading: single-threaded filesystem helper.
 */
#ifndef REICHIDE_CORE_PROJECT_H
#define REICHIDE_CORE_PROJECT_H

#include <glib.h>

typedef enum {
    RH_PROJECT_GRADLE_APP = 0,
    RH_PROJECT_GRADLE_LIBRARY,
    RH_PROJECT_PLAIN_JAVA
} RhProjectKind;

/* Human-readable label for project type selectors. */
const char *rh_project_kind_label(RhProjectKind kind);

/* TRUE when @folder contains a Gradle build/settings file. */
gboolean rh_project_is_gradle(const char *folder);

/* Validate a dotted Java package name; empty is allowed only when
 * @allow_empty is TRUE. Rejects invalid UTF-8, non-identifiers, empty
 * segments and Java keywords. */
gboolean rh_project_validate_package(const char *package_name,
                                     gboolean allow_empty, GError **error);

/* Validate a single Java class identifier (non-empty, not a keyword). */
gboolean rh_project_validate_class_name(const char *class_name,
                                        GError **error);

/* Kind labels used by the wizard (must match RhProjectKind order). */
const char *const *rh_project_kind_labels(guint *out_count);

/* Create <location>/<name>. @location must be an existing directory and the
 * target must not exist. @package_name may be empty. @main_class is validated
 * as a Java class identifier and used by the Gradle application plugin and
 * the sample source; when @create_sample is FALSE only the project structure
 * and build files are created. On failure any partial target is removed and
 * *@out_project_dir is set to NULL. */
gboolean rh_project_create(const char *location, const char *name,
                           RhProjectKind kind, const char *package_name,
                           const char *main_class, gboolean create_sample,
                           char **out_project_dir, GError **error);

/* Import/copy an existing project folder @source into <workspace>/<name>.
 * Copies directories and regular files recursively, recreates symlinks as
 * symlinks (never follows them), refuses to overwrite an existing target and
 * refuses a destination inside @source. Returns TRUE and stores the canonical
 * new project directory in *@out_project_dir (caller frees) on success; on
 * failure removes any partial destination directory. */
gboolean rh_project_import(const char *source, const char *workspace,
                           const char *name, char **out_project_dir,
                           GError **error);

/* Convert an existing non-Gradle Java folder into a Gradle project in place:
 * writes settings.gradle and build.gradle atomically (using src/main/java or
 * an existing legacy src/ folder via sourceSets), ensures test source folders,
 * and adds Eclipse .project/.classpath metadata when missing. Fails when the
 * folder is missing or is already a Gradle project. */
gboolean rh_project_convert_to_gradle(const char *folder, GError **error);

#endif /* REICHIDE_CORE_PROJECT_H */
