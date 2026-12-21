/*
 * reichide/core/java_runs.c — persisted named Java application launches.
 */
#include "reichide/core/java_runs.h"

#include "reichide/core/util.h"

#include <gio/gio.h>
#include <string.h>

#define GROUP_META "meta"
#define GROUP_CONFIG_PREFIX "run"

typedef struct {
    char *name;
    char *main_class;
    char *args;
    char *vm_args;
    char *working_dir;
    char *env;
} JavaRun;

struct _RhJavaRuns {
    GPtrArray *items; /* JavaRun* */
};

static void java_run_free(gpointer data) {
    JavaRun *run = data;
    if (run == NULL) {
        return;
    }
    g_free(run->name);
    g_free(run->main_class);
    g_free(run->args);
    g_free(run->vm_args);
    g_free(run->working_dir);
    g_free(run->env);
    g_free(run);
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

static gboolean is_ident_start(gunichar ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_';
}

static gboolean is_ident_char(gunichar ch) {
    return is_ident_start(ch) || (ch >= '0' && ch <= '9');
}

static gboolean valid_env_name(const char *name) {
    if (name == NULL || name[0] == '\0') {
        return FALSE;
    }
    const char *p = name;
    gunichar first = g_utf8_get_char(p);
    if (!is_ident_start(first)) {
        return FALSE;
    }
    p = g_utf8_next_char(p);
    while (*p != '\0') {
        gunichar ch = g_utf8_get_char(p);
        if (!is_ident_char(ch)) {
            return FALSE;
        }
        p = g_utf8_next_char(p);
    }
    return TRUE;
}

static gboolean valid_java_segment(const char *part) {
    if (part == NULL || part[0] == '\0') {
        return FALSE;
    }
    const char *p = part;
    gunichar first = g_utf8_get_char(p);
    if (!(g_unichar_isalpha(first) || first == '_' || first == '$')) {
        return FALSE;
    }
    p = g_utf8_next_char(p);
    while (*p != '\0') {
        gunichar ch = g_utf8_get_char(p);
        if (!(g_unichar_isalnum(ch) || ch == '_' || ch == '$')) {
            return FALSE;
        }
        p = g_utf8_next_char(p);
    }
    return TRUE;
}

gboolean rh_java_runs_valid_main_class(const char *main_class) {
    if (main_class == NULL || main_class[0] == '\0') {
        return FALSE;
    }
    char *clean = rh_strdup_trim(main_class);
    if (clean == NULL || clean[0] == '\0') {
        g_free(clean);
        return FALSE;
    }
    char **parts = g_strsplit(clean, ".", -1);
    gboolean ok = TRUE;
    for (guint i = 0; parts[i] != NULL; i++) {
        if (!valid_java_segment(parts[i])) {
            ok = FALSE;
            break;
        }
    }
    g_strfreev(parts);
    g_free(clean);
    return ok;
}

gboolean rh_java_runs_parse_env(const char *env, char ***out_keys,
                                char ***out_values, GError **error) {
    if (out_keys != NULL) {
        *out_keys = NULL;
    }
    if (out_values != NULL) {
        *out_values = NULL;
    }
    GPtrArray *keys = g_ptr_array_new();
    GPtrArray *values = g_ptr_array_new();
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                             NULL);
    gboolean ok = TRUE;
    if (env != NULL && env[0] != '\0') {
        char **lines = g_strsplit(env, "\n", -1);
        for (guint i = 0; lines[i] != NULL && ok; i++) {
            char *line = g_strstrip(lines[i]);
            if (line[0] == '\0' || line[0] == '#') {
                continue;
            }
            char *eq = strchr(line, '=');
            if (eq == NULL) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Environment line %u must be KEY=VALUE", i + 1);
                ok = FALSE;
                break;
            }
            *eq = '\0';
            char *key = g_strstrip(line);
            char *value = g_strstrip(eq + 1);
            if (!valid_env_name(key)) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Invalid environment variable name '%s'", key);
                ok = FALSE;
                break;
            }
            if (g_hash_table_contains(seen, key)) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Duplicate environment variable '%s'", key);
                ok = FALSE;
                break;
            }
            g_hash_table_add(seen, g_strdup(key));
            g_ptr_array_add(keys, g_strdup(key));
            g_ptr_array_add(values, g_strdup(value));
        }
        g_strfreev(lines);
    }
    g_hash_table_destroy(seen);
    if (!ok) {
        g_ptr_array_set_free_func(keys, g_free);
        g_ptr_array_set_free_func(values, g_free);
        g_ptr_array_unref(keys);
        g_ptr_array_unref(values);
        return FALSE;
    }
    g_ptr_array_add(keys, NULL);
    g_ptr_array_add(values, NULL);
    if (out_keys != NULL) {
        *out_keys = (char **)g_ptr_array_free(keys, FALSE);
    } else {
        g_ptr_array_set_free_func(keys, g_free);
        g_ptr_array_unref(keys);
    }
    if (out_values != NULL) {
        *out_values = (char **)g_ptr_array_free(values, FALSE);
    } else {
        g_ptr_array_set_free_func(values, g_free);
        g_ptr_array_unref(values);
    }
    return TRUE;
}

static gboolean validate_fields(RhJavaRuns *self, gint skip_index,
                                const char *name, const char *main_class,
                                const char *args, const char *vm_args,
                                const char *working_dir, const char *env,
                                JavaRun **out_run, GError **error) {
    char *clean_name = rh_strdup_trim(name != NULL ? name : "");
    char *clean_main = rh_strdup_trim(main_class != NULL ? main_class : "");
    char *clean_args = rh_strdup_trim(args != NULL ? args : "");
    char *clean_vm = rh_strdup_trim(vm_args != NULL ? vm_args : "");
    char *clean_dir = rh_strdup_trim(working_dir != NULL ? working_dir : "");
    char *clean_env = rh_strdup_trim(env != NULL ? env : "");
    if (clean_name == NULL || clean_name[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Configuration name is required");
        goto fail;
    }
    if (clean_main == NULL || clean_main[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Main class is required");
        goto fail;
    }
    if (!rh_java_runs_valid_main_class(clean_main)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Invalid main class '%s'", clean_main);
        goto fail;
    }
    if (!rh_java_runs_parse_env(clean_env, NULL, NULL, error)) {
        goto fail;
    }
    for (guint i = 0; self != NULL && i < self->items->len; i++) {
        if ((gint)i == skip_index) {
            continue;
        }
        JavaRun *existing = g_ptr_array_index(self->items, i);
        if (same_name(existing->name, clean_name)) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                        "A configuration named '%s' already exists",
                        clean_name);
            goto fail;
        }
    }
    JavaRun *run = g_new0(JavaRun, 1);
    run->name = clean_name;
    run->main_class = clean_main;
    run->args = clean_args;
    run->vm_args = clean_vm;
    run->working_dir = clean_dir;
    run->env = clean_env;
    if (out_run != NULL) {
        *out_run = run;
    } else {
        java_run_free(run);
    }
    return TRUE;

fail:
    g_free(clean_name);
    g_free(clean_main);
    g_free(clean_args);
    g_free(clean_vm);
    g_free(clean_dir);
    g_free(clean_env);
    return FALSE;
}

RhJavaRuns *rh_java_runs_new(void) {
    RhJavaRuns *self = g_new0(RhJavaRuns, 1);
    self->items = g_ptr_array_new_with_free_func(java_run_free);
    return self;
}

RhJavaRuns *rh_java_runs_clone(const RhJavaRuns *self) {
    RhJavaRuns *copy = rh_java_runs_new();
    if (self == NULL) {
        return copy;
    }
    for (guint i = 0; i < self->items->len; i++) {
        JavaRun *source = g_ptr_array_index(self->items, i);
        JavaRun *item = g_new0(JavaRun, 1);
        item->name = g_strdup(source->name);
        item->main_class = g_strdup(source->main_class);
        item->args = g_strdup(source->args);
        item->vm_args = g_strdup(source->vm_args);
        item->working_dir = g_strdup(source->working_dir);
        item->env = g_strdup(source->env);
        g_ptr_array_add(copy->items, item);
    }
    return copy;
}

void rh_java_runs_free(RhJavaRuns *self) {
    if (self == NULL) {
        return;
    }
    if (self->items != NULL) {
        g_ptr_array_unref(self->items);
    }
    g_free(self);
}

char *rh_java_runs_default_path(void) {
    char *dir = rh_config_dir();
    char *path = g_build_filename(dir, "java-run-configs.ini", NULL);
    g_free(dir);
    return path;
}

gboolean rh_java_runs_load(RhJavaRuns *self, const char *path,
                           GError **error) {
    if (self == NULL || path == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing java-run-configs path");
        return FALSE;
    }
    g_ptr_array_set_size(self->items, 0);
    GKeyFile *kf = g_key_file_new();
    GError *local_error = NULL;
    gboolean loaded = g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE,
                                                &local_error);
    if (!loaded) {
        if (local_error != NULL && local_error->domain == G_FILE_ERROR &&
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
                    "Invalid java-run-configs count");
        g_key_file_free(kf);
        return FALSE;
    }
    for (gint i = 0; i < count; i++) {
        char *group = g_strdup_printf(GROUP_CONFIG_PREFIX "%d", i);
        char *name = g_key_file_get_string(kf, group, "name", NULL);
        char *main_class = g_key_file_get_string(kf, group, "main_class", NULL);
        char *args = g_key_file_get_string(kf, group, "args", NULL);
        char *vm_args = g_key_file_get_string(kf, group, "vm_args", NULL);
        char *working_dir = g_key_file_get_string(kf, group, "working_dir",
                                                  NULL);
        char *env = g_key_file_get_string(kf, group, "env", NULL);
        g_free(group);
        JavaRun *item = NULL;
        GError *field_error = NULL;
        if (!validate_fields(self, -1, name, main_class, args, vm_args,
                             working_dir, env, &item, &field_error)) {
            g_free(name);
            g_free(main_class);
            g_free(args);
            g_free(vm_args);
            g_free(working_dir);
            g_free(env);
            g_clear_error(&field_error);
            char *message = g_strdup_printf("Invalid java run configuration "
                                            "entry %d", i);
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s",
                        message);
            g_free(message);
            g_ptr_array_set_size(self->items, 0);
            g_key_file_free(kf);
            return FALSE;
        }
        g_free(name);
        g_free(main_class);
        g_free(args);
        g_free(vm_args);
        g_free(working_dir);
        g_free(env);
        g_ptr_array_add(self->items, item);
    }
    g_key_file_free(kf);
    return TRUE;
}

gboolean rh_java_runs_save(const RhJavaRuns *self, const char *path,
                           GError **error) {
    if (self == NULL || path == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing java-run-configs path");
        return FALSE;
    }
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, GROUP_META, "count", (gint)self->items->len);
    for (guint i = 0; i < self->items->len; i++) {
        JavaRun *item = g_ptr_array_index(self->items, i);
        char *group = g_strdup_printf(GROUP_CONFIG_PREFIX "%u", i);
        g_key_file_set_string(kf, group, "name", item->name);
        g_key_file_set_string(kf, group, "main_class", item->main_class);
        g_key_file_set_string(kf, group, "args", item->args);
        g_key_file_set_string(kf, group, "vm_args", item->vm_args);
        g_key_file_set_string(kf, group, "working_dir", item->working_dir);
        g_key_file_set_string(kf, group, "env", item->env);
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

guint rh_java_runs_count(const RhJavaRuns *self) {
    return self != NULL ? self->items->len : 0;
}

gboolean rh_java_runs_get(const RhJavaRuns *self, guint index,
                          RhJavaRunView *out) {
    if (self == NULL || index >= self->items->len) {
        return FALSE;
    }
    JavaRun *item = g_ptr_array_index(self->items, index);
    if (out != NULL) {
        out->name = item->name;
        out->main_class = item->main_class;
        out->args = item->args;
        out->vm_args = item->vm_args;
        out->working_dir = item->working_dir;
        out->env = item->env;
    }
    return TRUE;
}

gboolean rh_java_runs_find(const RhJavaRuns *self, const char *name,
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
        JavaRun *item = g_ptr_array_index(self->items, i);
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

gboolean rh_java_runs_add(RhJavaRuns *self, const char *name,
                          const char *main_class, const char *args,
                          const char *vm_args, const char *working_dir,
                          const char *env, GError **error) {
    if (self == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Missing java run configuration list");
        return FALSE;
    }
    JavaRun *run = NULL;
    if (!validate_fields(self, -1, name, main_class, args, vm_args,
                         working_dir, env, &run, error)) {
        return FALSE;
    }
    g_ptr_array_add(self->items, run);
    return TRUE;
}

gboolean rh_java_runs_update(RhJavaRuns *self, guint index, const char *name,
                             const char *main_class, const char *args,
                             const char *vm_args, const char *working_dir,
                             const char *env, GError **error) {
    if (self == NULL || index >= self->items->len) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Invalid java run configuration index");
        return FALSE;
    }
    JavaRun *run = NULL;
    if (!validate_fields(self, (gint)index, name, main_class, args, vm_args,
                         working_dir, env, &run, error)) {
        return FALSE;
    }
    g_ptr_array_remove_index(self->items, index);
    g_ptr_array_insert(self->items, (gint)index, run);
    return TRUE;
}

gboolean rh_java_runs_remove(RhJavaRuns *self, guint index) {
    if (self == NULL || index >= self->items->len) {
        return FALSE;
    }
    g_ptr_array_remove_index(self->items, index);
    return TRUE;
}
