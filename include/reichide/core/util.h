/*
 * reichide/core/util.h — small, dependency-free filesystem and string helpers.
 *
 * Responsibility: path discovery, atomic file I/O, trimming and home/XDG
 * directory resolution. Nothing in this module knows about GTK, the editor or
 * the engine; every function is pure or touches only the filesystem, which
 * keeps it unit-testable without a display.
 *
 * Ownership: functions returning char* return newly allocated memory unless
 * stated otherwise; callers free with g_free().
 */
#ifndef REICHIDE_CORE_UTIL_H
#define REICHIDE_CORE_UTIL_H

#include <glib.h>

/* Application identity shared by the UI, settings and packaging. */
#define RH_APP_ID "org.reicharch.ReichIDE"
#define RH_APP_NAME "ReichIDE"
/* Single source of truth is VERSION in the Makefile, passed as -DRH_VERSION.
 * The fallback only applies to ad-hoc compiles outside the build system. */
#ifndef RH_VERSION
#define RH_VERSION "0.0.0-unknown"
#endif

/* Return a newly allocated copy of @s with leading/trailing ASCII whitespace
 * removed. Returns NULL when @s is NULL. */
char *rh_strdup_trim(const char *s);

/* Resolve the per-user directory for a given XDG base variable.
 * @env_var is e.g. "XDG_CONFIG_HOME", @fallback is e.g. ".config" relative to
 * $HOME, and @subdir is the application directory ("reichide"). Always returns
 * an absolute new path; never returns NULL. */
char *rh_xdg_dir(const char *env_var, const char *fallback,
                 const char *subdir);
char *rh_config_dir(void); /* $XDG_CONFIG_HOME/reichide */
char *rh_data_dir(void);   /* $XDG_DATA_HOME/reichide */
char *rh_cache_dir(void);  /* $XDG_CACHE_HOME/reichide */

/* Canonical default workspace folder: $HOME/reichide-workspace. Always
 * absolute; caller frees with g_free(). Does not create the directory. */
char *rh_default_workspace_dir(void);

/* Create the default workspace folder if missing (mkdir -p, 0755). Returns
 * TRUE and stores a newly allocated canonical path in *@out_path when
 * @out_path is non-NULL; on failure returns FALSE, fills @error and sets
 * *@out_path to NULL. */
gboolean rh_ensure_default_workspace_dir(char **out_path, GError **error);

/* Join two path components with a single '/'. If @name is absolute it is
 * returned as a copy; @base NULL/empty yields a copy of @name. */
char *rh_path_join(const char *base, const char *name);

/* Return the directory part of @path (no trailing slash except "/").
 * Caller frees. */
char *rh_path_dirname(const char *path);

/* Return a pointer inside @path to its final component (no allocation). */
const char *rh_path_basename(const char *path);

/* Read an entire file into a newly allocated, NUL-terminated buffer.
 * On success *out_data and *out_len (if non-NULL) are set. On failure returns
 * FALSE and fills @error (G_IO_ERROR domain). */
gboolean rh_read_file(const char *path, char **out_data, gsize *out_len,
                      GError **error);

/* Create missing parent directories of @path and write @data (len bytes)
 * atomically via a sibling temporary file + fsync + rename. Returns FALSE
 * and fills @error on failure; never leaves a partial destination file. */
gboolean rh_write_file_atomic(const char *path, const char *data, gsize len,
                              GError **error);

/* Create all parent directories required for @path (mode 0700). Returns TRUE
 * when the directory exists or was created. */
gboolean rh_ensure_parent_dir(const char *path, GError **error);

/* Heuristic used before opening a file in the text editor: a NUL byte in the
 * first @len bytes marks binary data. */
gboolean rh_file_looks_binary(const char *data, gsize len);

#endif /* REICHIDE_CORE_UTIL_H */
