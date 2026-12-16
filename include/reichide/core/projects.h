/*
 * reichide/core/projects.h — Eclipse-style workspace project registry.
 *
 * Responsibility: own the list of project folders in a workspace, persist it
 * to <workspace>/.reichide/projects.ini atomically, track the active project
 * and discover project directories (Gradle, Eclipse .project/.classpath or
 * Maven pom.xml) directly inside the workspace. Project paths may live inside
 * the workspace (stored relative) or be linked external directories (stored
 * absolute). No GTK or engine dependencies; every operation is filesystem
 * only so it is unit-testable headlessly.
 *
 * Ownership: RhProjectList is opaque; create with rh_projects_new() and free
 * with rh_projects_free(). Strings returned by getters are borrowed and stay
 * valid until the next mutation/free. All functions are single-threaded.
 */
#ifndef REICHIDE_CORE_PROJECTS_H
#define REICHIDE_CORE_PROJECTS_H

#include <glib.h>

typedef struct _RhProjectList RhProjectList;

/* Create an empty registry with no active project. */
RhProjectList *rh_projects_new(void);
void rh_projects_free(RhProjectList *self);

/* TRUE when @folder looks like a project root: Gradle build/settings files,
 * Eclipse .project/.classpath metadata, or a Maven pom.xml. Any existing
 * folder can still be added explicitly via rh_projects_add(). */
gboolean rh_projects_is_project_dir(const char *folder);

/* Clear @self and load <workspace>/.reichide/projects.ini. A missing file is
 * not an error (empty list). Malformed files return FALSE with @error and
 * leave the list empty. Missing / non-directory entries are skipped and
 * duplicate paths are ignored; an active path not present is cleared. */
gboolean rh_projects_load(RhProjectList *self, const char *workspace,
                          GError **error);

/* Atomically save @self to <workspace>/.reichide/projects.ini. Paths inside
 * the workspace are stored relative to it; external project paths absolute. */
gboolean rh_projects_save(const RhProjectList *self, const char *workspace,
                          GError **error);

/* Add an existing project directory (absolute or relative to @workspace).
 * Already-registered paths are a successful no-op. */
gboolean rh_projects_add(RhProjectList *self, const char *workspace,
                         const char *path, GError **error);

/* Remove a project by canonical path. Returns TRUE when an entry was removed;
 * removing the active project clears the active selection. */
gboolean rh_projects_remove(RhProjectList *self, const char *workspace,
                            const char *path);

/* Discover projects: if @workspace itself is a project root it is added;
 * otherwise direct child directories (skipping hidden/ignored names and
 * symlinks) that pass rh_projects_is_project_dir() are added. Existing
 * entries are kept; returns the number of newly added projects. */
guint rh_projects_discover(RhProjectList *self, const char *workspace);

guint rh_projects_count(const RhProjectList *self);
/* Borrowed canonical project path / basename for @index; NULL out of range. */
const char *rh_projects_get_path(const RhProjectList *self, guint index);
const char *rh_projects_get_name(const RhProjectList *self, guint index);

/* Canonical active project path, or NULL when none is selected. */
const char *rh_projects_get_active(const RhProjectList *self);
/* Set the active project by path (absolute or relative to @workspace); NULL
 * clears it. Returns FALSE when @path is not a registered project. */
gboolean rh_projects_set_active(RhProjectList *self, const char *workspace,
                                const char *path);

/* First registered project path (convenience for app selection), or NULL. */
const char *rh_projects_get_first(const RhProjectList *self);

#endif /* REICHIDE_CORE_PROJECTS_H */
