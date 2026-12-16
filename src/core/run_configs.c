/*
 * reichide/core/run_configs.c — persisted named Gradle run configurations.
 */
#include "reichide/core/run_configs.h"

#include "reichide/core/util.h"

#include <gio/gio.h>
#include <string.h>

#define GROUP_META "meta"
#define GROUP_CONFIG_PREFIX "config"

typedef struct {
    char *name;
    char *tasks;
    char *args;
} RunConfig;

struct _RhRunConfigs {
    GPtrArray *items; /* RunConfig* */
};

static void run_config_free(gpointer data) {
    RunConfig *config = data;
    if (config == NULL) {
        return;
    }
    g_free(config->name);
    g_free(config->tasks);
    g_free(config->args);
    g_free(config);
}

static gboolean same_name(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return FALSE;
    }
    char *fa = g_utf8_casefold(a, -1);
    char *fb = g_utf8_casefold(b, -1);
    gboolean equal = g_strcmp0(fa, fb) == 0;
    g_free(fa);
    g_free(fb);
    return equal;
}

static gboolean validate_fields(RhRunConfigs *self, gint skip_index,
                                const char *name, const char *tasks,
                                const char *args, char **out_name,
                                char **out_tasks, char **out_args,
                                GError **error) {
    char *clean_name = rh_strdup_trim(name != NULL ? name : "");
    char *clean_tasks = rh_strdup_trim(tasks != NULL ? tasks : "");
    char *clean_args = rh_strdup_trim(args != NULL ? args : "");
    if (clean_name == NULL || clean_name[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Configuration name is required");
        g_free(clean_name);
        g_free(clean_tasks);
        g_free(clean_args);
        return FALSE;
    }
    if (clean_tasks == NULL || clean_tasks[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "At least one Gradle task is required");
        g_free(clean_name);
        g_free(clean_tasks);
        g_free(clean_args);
        return FALSE;
    }
    for (guint i = 0; self != NULL && i < self->items->len; i++) {
        if ((gint)i == skip_index) {
            continue;
        }
        RunConfig *existing = g_ptr_array_index(self->items, i);
        if (same_name(existing->name, clean_name)) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "A configuration named '%s' already exists",
                        clean_name);
            g_free(clean_name);
            g_free(clean_tasks);
            g_free(clean_args);
            return FALSE;
        }
    }
    *out_name = clean_name;
    *out_tasks = clean_tasks;
    *out_args = clean_args;
    return TRUE;
}

RhRunConfigs *rh_run_configs_new(void) {
    RhRunConfigs *self = g_new0(RhRunConfigs, 1);
    self->items = g_ptr_array_new_with_free_func(run_config_free);
    return self;
}

RhRunConfigs *rh_run_configs_clone(const RhRunConfigs *self) {
    RhRunConfigs *copy = rh_run_configs_new();
    if (self == NULL) {
        return copy;
    }
    for (guint i = 0; i < self->items->len; i++) {
        RunConfig *source = g_ptr_array_index(self->items, i);
        RunConfig *item = g_new0(RunConfig, 1);
        item->name = g_strdup(source->name);
        item->tasks = g_strdup(source->tasks);
        item->args = g_strdup(source->args);
        g_ptr_array_add(copy->items, item);
    }
    return copy;
}

void rh_run_configs_free(RhRunConfigs *self) {
    if (self == NULL) {
        return;
    }
    if (self->items != NULL) {
        g_ptr_array_unref(self->items);
    }
    g_free(self);
}

char *rh_run_configs_default_path(void) {
    char *dir = rh_config_dir();
    char *path = g_build_filename(dir, "run-configs.ini", NULL);
    g_free(dir);
    return path;
}

gboolean rh_run_configs_load(RhRunConfigs *self, const char *path,
                             GError **error) {
    if (self == NULL || path == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing run-configs path");
        return FALSE;
    }
    g_ptr_array_set_size(self->items, 0);
    GKeyFile *kf = g_key_file_new();
    GError *local_error = NULL;
    gboolean loaded = g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE,
                                                &local_error);
    if (!loaded) {
        if (local_error != NULL &&
            local_error->domain == G_FILE_ERROR &&
            local_error->code == G_FILE_ERROR_NOENT) {
            g_clear_error(&local_error);
            g_key_file_free(kf);
            return TRUE;
        }
        g_propagate_error(error, local_error);
        g_key_file_free(kf);
        return FALSE;
    }
    gboolean have_count = g_key_file_has_key(kf, GROUP_META, "count", NULL);
    gint count = have_count
                     ? g_key_file_get_integer(kf, GROUP_META, "count", NULL)
                     : 0;
    if (count < 0 || count > 10000) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Invalid run-configs count");
        g_key_file_free(kf);
        return FALSE;
    }
    for (gint i = 0; i < count; i++) {
        char *group = g_strdup_printf(GROUP_CONFIG_PREFIX "%d", i);
        char *name = g_key_file_get_string(kf, group, "name", NULL);
        char *tasks = g_key_file_get_string(kf, group, "tasks", NULL);
        char *args = g_key_file_get_string(kf, group, "args", NULL);
        RunConfig *item = g_new0(RunConfig, 1);
        char *clean_name = rh_strdup_trim(name != NULL ? name : "");
        char *clean_tasks = rh_strdup_trim(tasks != NULL ? tasks : "");
        char *clean_args = rh_strdup_trim(args != NULL ? args : "");
        g_free(name);
        g_free(tasks);
        g_free(args);
        g_free(group);
        if (clean_name == NULL || clean_name[0] == '\0' ||
            clean_tasks == NULL || clean_tasks[0] == '\0') {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Invalid run configuration entry %d", i);
            g_free(clean_name);
            g_free(clean_tasks);
            g_free(clean_args);
            run_config_free(item);
            g_ptr_array_set_size(self->items, 0);
            g_key_file_free(kf);
            return FALSE;
        }
        item->name = clean_name;
        item->tasks = clean_tasks;
        item->args = clean_args;
        g_ptr_array_add(self->items, item);
    }
    g_key_file_free(kf);
    return TRUE;
}

gboolean rh_run_configs_save(const RhRunConfigs *self, const char *path,
                             GError **error) {
    if (self == NULL || path == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing run-configs path");
        return FALSE;
    }
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, GROUP_META, "count",
                           (gint)self->items->len);
    for (guint i = 0; i < self->items->len; i++) {
        RunConfig *item = g_ptr_array_index(self->items, i);
        char *group = g_strdup_printf(GROUP_CONFIG_PREFIX "%u", i);
        g_key_file_set_string(kf, group, "name", item->name);
        g_key_file_set_string(kf, group, "tasks", item->tasks);
        g_key_file_set_string(kf, group, "args", item->args);
        g_free(group);
    }
    gsize length = 0;
    char *data = g_key_file_to_data(kf, &length, error);
    g_key_file_free(kf);
    if (data == NULL) {
        return FALSE;
    }
    gboolean ok = rh_write_file_atomic(path, data, length, error);
    g_free(data);
    return ok;
}

guint rh_run_configs_count(const RhRunConfigs *self) {
    return self != NULL ? self->items->len : 0;
}

gboolean rh_run_configs_get(const RhRunConfigs *self, guint index,
                            RhRunConfigView *out) {
    if (self == NULL || index >= self->items->len) {
        return FALSE;
    }
    RunConfig *item = g_ptr_array_index(self->items, index);
    if (out != NULL) {
        out->name = item->name;
        out->tasks = item->tasks;
        out->args = item->args;
    }
    return TRUE;
}

gboolean rh_run_configs_find(const RhRunConfigs *self, const char *name,
                             guint *out_index) {
    if (self == NULL || name == NULL) {
        return FALSE;
    }
    char *clean = rh_strdup_trim(name);
    if (clean == NULL || clean[0] == '\0') {
        g_free(clean);
        return FALSE;
    }
    for (guint i = 0; i < self->items->len; i++) {
        RunConfig *item = g_ptr_array_index(self->items, i);
        if (same_name(item->name, clean)) {
            if (out_index != NULL) {
                *out_index = i;
            }
            g_free(clean);
            return TRUE;
        }
    }
    g_free(clean);
    return FALSE;
}

gboolean rh_run_configs_add(RhRunConfigs *self, const char *name,
                            const char *tasks, const char *args,
                            GError **error) {
    if (self == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Configuration list is missing");
        return FALSE;
    }
    char *clean_name = NULL;
    char *clean_tasks = NULL;
    char *clean_args = NULL;
    if (!validate_fields(self, -1, name, tasks, args, &clean_name,
                         &clean_tasks, &clean_args, error)) {
        return FALSE;
    }
    RunConfig *item = g_new0(RunConfig, 1);
    item->name = clean_name;
    item->tasks = clean_tasks;
    item->args = clean_args;
    g_ptr_array_add(self->items, item);
    return TRUE;
}

gboolean rh_run_configs_update(RhRunConfigs *self, guint index,
                               const char *name, const char *tasks,
                               const char *args, GError **error) {
    if (self == NULL || index >= self->items->len) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Unknown run configuration");
        return FALSE;
    }
    char *clean_name = NULL;
    char *clean_tasks = NULL;
    char *clean_args = NULL;
    if (!validate_fields(self, (gint)index, name, tasks, args, &clean_name,
                         &clean_tasks, &clean_args, error)) {
        return FALSE;
    }
    RunConfig *item = g_ptr_array_index(self->items, index);
    g_free(item->name);
    g_free(item->tasks);
    g_free(item->args);
    item->name = clean_name;
    item->tasks = clean_tasks;
    item->args = clean_args;
    return TRUE;
}

gboolean rh_run_configs_remove(RhRunConfigs *self, guint index) {
    if (self == NULL || index >= self->items->len) {
        return FALSE;
    }
    g_ptr_array_remove_index(self->items, index);
    return TRUE;
}
