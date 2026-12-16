/*
 * reichide/core/fileops.h — small safe filesystem mutations for the tree.
 *
 * Responsibility: validate single path components, check lexical workspace
 * containment and perform create-file/create-directory/rename/recursive-delete
 * with explicit GError outcomes. Symlinks are never followed during deletion:
 * unlinking a symlink removes only the link. No GTK or engine dependencies.
 *
 * Threading: single-threaded use; operations touch only explicit paths.
 * Ownership: paths/names are borrowed for each call.
 */
#ifndef REICHIDE_CORE_FILEOPS_H
#define REICHIDE_CORE_FILEOPS_H

#include <glib.h>

/* Validate a single new file/folder name: non-empty, not "."/"..", valid
 * UTF-8, no '/', '\\' or ASCII control characters. Returns FALSE and fills
 * @error (G_IO_ERROR_INVALID_ARGUMENT) when invalid. */
gboolean rh_fileops_validate_name(const char *name, GError **error);

/* TRUE when @path equals @root or lies inside it after lexical
 * canonicalization (does not resolve symlinks). NULL/empty returns FALSE. */
gboolean rh_fileops_path_within(const char *root, const char *path);

/* Create a new empty file (fails if it already exists). */
gboolean rh_fileops_create_file(const char *path, GError **error);

/* Create a single new directory (parent must exist; fails if it exists). */
gboolean rh_fileops_create_dir(const char *path, GError **error);

/* Rename @old_path to @new_path without overwriting an existing destination.
 * Returns TRUE as a no-op when both paths are identical strings. */
gboolean rh_fileops_rename(const char *old_path, const char *new_path,
                           GError **error);

/* Recursively delete a file, symlink or directory tree (does not follow
 * symlinks). Missing top-level path returns G_IO_ERROR_NOT_FOUND. */
gboolean rh_fileops_delete(const char *path, GError **error);

#endif /* REICHIDE_CORE_FILEOPS_H */
