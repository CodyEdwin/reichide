/*
 * reichide/core/run_configs.h — saved Gradle run configurations.
 *
 * Responsibility: own an ordered list of named Gradle invocations
 * (name + tasks text + extra Gradle arguments text) and load/save them
 * atomically in an INI file under ~/.config/reichide/run-configs.ini.
 * Validation trims fields, requires non-empty name/tasks and rejects
 * duplicate names case-insensitively. No GTK or engine dependencies.
 *
 * Ownership: RhRunConfigs is opaque; free with rh_run_configs_free().
 * RhRunConfigView strings are borrowed from the list and valid until the list
 * is mutated or freed. All functions are single-threaded (UI thread).
 */
#ifndef REICHIDE_CORE_RUN_CONFIGS_H
#define REICHIDE_CORE_RUN_CONFIGS_H

#include <glib.h>

typedef struct _RhRunConfigs RhRunConfigs;

typedef struct {
    const char *name;
    const char *tasks;
    const char *args;
} RhRunConfigView;

RhRunConfigs *rh_run_configs_new(void);
RhRunConfigs *rh_run_configs_clone(const RhRunConfigs *self);
void rh_run_configs_free(RhRunConfigs *self);

/* $XDG_CONFIG_HOME/reichide/run-configs.ini (caller frees). */
char *rh_run_configs_default_path(void);

/* Load @path into @self, replacing its contents. A missing file is not an
 * error (the list becomes empty). Returns FALSE and fills @error on read or
 * validation errors; @self is left empty on failure. */
gboolean rh_run_configs_load(RhRunConfigs *self, const char *path,
                             GError **error);

/* Atomically save @self to @path (creates parent directories). */
gboolean rh_run_configs_save(const RhRunConfigs *self, const char *path,
                             GError **error);

guint rh_run_configs_count(const RhRunConfigs *self);
/* Copy borrowed view at @index; returns FALSE when out of range. */
gboolean rh_run_configs_get(const RhRunConfigs *self, guint index,
                            RhRunConfigView *out);
/* Find by name (case-insensitive); stores the index when found. */
gboolean rh_run_configs_find(const RhRunConfigs *self, const char *name,
                             guint *out_index);

/* Add/update validate inputs and reject duplicate names (except updating the
 * same entry). Remove returns FALSE when out of range. */
gboolean rh_run_configs_add(RhRunConfigs *self, const char *name,
                            const char *tasks, const char *args,
                            GError **error);
gboolean rh_run_configs_update(RhRunConfigs *self, guint index,
                               const char *name, const char *tasks,
                               const char *args, GError **error);
gboolean rh_run_configs_remove(RhRunConfigs *self, guint index);

#endif /* REICHIDE_CORE_RUN_CONFIGS_H */
