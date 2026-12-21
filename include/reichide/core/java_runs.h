/*
 * reichide/core/java_runs.h — persisted Java application run configurations.
 *
 * Responsibility: own an ordered list of named Java launches (main class,
 * program arguments, VM arguments, working directory and environment
 * variables) and load/save them atomically in an INI file under
 * ~/.config/reichide/java-run-configs.ini. Validation trims fields, requires
 * non-empty name and main class, validates environment lines (`KEY=VALUE`,
 * one per line, `#` comments allowed), and rejects duplicate names
 * case-insensitively. No GTK or engine dependencies.
 *
 * Ownership: RhJavaRuns is opaque; free with rh_java_runs_free().
 * RhJavaRunView strings are borrowed from the list and valid until the list
 * is mutated or freed. All functions are single-threaded (UI thread).
 */
#ifndef REICHIDE_CORE_JAVA_RUNS_H
#define REICHIDE_CORE_JAVA_RUNS_H

#include <glib.h>

typedef struct _RhJavaRuns RhJavaRuns;

typedef struct {
    const char *name;
    const char *main_class;
    const char *args;
    const char *vm_args;
    const char *working_dir;
    const char *env;
} RhJavaRunView;

RhJavaRuns *rh_java_runs_new(void);
RhJavaRuns *rh_java_runs_clone(const RhJavaRuns *self);
void rh_java_runs_free(RhJavaRuns *self);

/* $XDG_CONFIG_HOME/reichide/java-run-configs.ini (caller frees). */
char *rh_java_runs_default_path(void);

/* Load @path into @self, replacing its contents. A missing file is not an
 * error (the list becomes empty). Returns FALSE and fills @error on read or
 * validation errors; @self is left empty on failure. */
gboolean rh_java_runs_load(RhJavaRuns *self, const char *path, GError **error);

/* Atomically save @self to @path (creates parent directories). */
gboolean rh_java_runs_save(const RhJavaRuns *self, const char *path,
                           GError **error);

guint rh_java_runs_count(const RhJavaRuns *self);
/* Copy borrowed view at @index; returns FALSE when out of range. */
gboolean rh_java_runs_get(const RhJavaRuns *self, guint index,
                          RhJavaRunView *out);
/* Find by name (case-insensitive); stores the index when found. */
gboolean rh_java_runs_find(const RhJavaRuns *self, const char *name,
                           guint *out_index);

/* Add/update validate inputs and reject duplicate names (except updating the
 * same entry). Remove returns FALSE when out of range. */
gboolean rh_java_runs_add(RhJavaRuns *self, const char *name,
                          const char *main_class, const char *args,
                          const char *vm_args, const char *working_dir,
                          const char *env, GError **error);
gboolean rh_java_runs_update(RhJavaRuns *self, guint index, const char *name,
                             const char *main_class, const char *args,
                             const char *vm_args, const char *working_dir,
                             const char *env, GError **error);
gboolean rh_java_runs_remove(RhJavaRuns *self, guint index);

/* Parse newline-separated `KEY=VALUE` environment text into two NULL-
 * terminated string arrays (free with g_strfreev). Blank lines and lines
 * whose first non-space character is '#' are ignored. Rejects malformed
 * lines, invalid variable names and duplicate keys. When @out_keys is NULL
 * only validation is performed. */
gboolean rh_java_runs_parse_env(const char *env, char ***out_keys,
                                char ***out_values, GError **error);

/* Return a validated Java identifier for a dotted binary class name. */
gboolean rh_java_runs_valid_main_class(const char *main_class);

#endif /* REICHIDE_CORE_JAVA_RUNS_H */
