/*
 * reichide/core/projects.c — workspace project registry and discovery.
 */
#include "reichide/core/projects.h"

#include "reichide/core/fileops.h"
#include "reichide/core/project.h"
#include "reichide/core/util.h"
#include "reichide/core/workspace.h"

#include <errno.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#define PROJECTS_DIR ".reichide"
#define PROJECTS_FILE "projects.ini"
#define REGISTRY_VERSION 1
#define MAX_REGISTRY_PROJECTS 10000

struct _RhProjectList {
    GPtrArray *paths; /* canonical absolute char* */
    char *active;     /* canonical absolute path or NULL */
};

static char *canonical_workspace(const char *workspace) {
    if (workspace == NULL || workspace[0] == '\0') {
        return NULL;
    }
    return g_canonicalize_filename(workspace, NULL);
}

static char *registry_path(const char *workspace) {
    return g_build_filename(workspace, PROJECTS_DIR, PROJECTS_FILE, NULL);
}

/* Resolve @raw against @workspace (relative paths are workspace-relative)
 * and canonicalize lexically. Returns NULL for NULL/empty input. */
static char *resolve_path(const char *workspace, const char *raw) {
    if (raw == NULL || raw[0] == '\0') {
        return NULL;
    }
    if (g_path_is_absolute(raw)) {
        return g_canonicalize_filename(raw, NULL);
    }
    if (workspace == NULL) {
        return NULL;
    }
    char *joined = g_build_filename(workspace, raw, NULL);
    char *canonical = g_canonicalize_filename(joined, NULL);
    g_free(joined);
    return canonical;
}

/* Return a relative representation when @canonical is inside @workspace
 * (or equal, ".", otherwise the absolute path unchanged). */
static char *storage_path(const char *workspace, const char *canonical) {
    if (canonical == NULL) {
        return g_strdup("");
    }
    if (workspace == NULL) {
        return g_strdup(canonical);
    }
    if (g_strcmp0(canonical, workspace) == 0) {
        return g_strdup(".");
    }
    size_t wlen = strlen(workspace);
    if (workspace[wlen - 1] == '/') {
        if (strncmp(canonical, workspace, wlen) == 0 &&
            canonical[wlen] != '\0') {
            return g_strdup(canonical + wlen);
        }
    } else if (strncmp(canonical, workspace, wlen) == 0 &&
               canonical[wlen] == '/' && canonical[wlen + 1] != '\0') {
        return g_strdup(canonical + wlen + 1);
    }
    return g_strdup(canonical);
}

static gboolean directory_exists(const char *path) {
    GStatBuf st;
    return path != NULL && g_stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static gint find_index(const RhProjectList *self, const char *canonical) {
    if (self == NULL || canonical == NULL) {
        return -1;
    }
    for (guint i = 0; i < self->paths->len; i++) {
        const char *entry = g_ptr_array_index(self->paths, i);
        if (g_strcmp0(entry, canonical) == 0) {
            return (gint)i;
        }
    }
    return -1;
}

static gboolean add_canonical(RhProjectList *self, const char *canonical) {
    if (find_index(self, canonical) >= 0) {
        return FALSE;
    }
    g_ptr_array_add(self->paths, g_strdup(canonical));
    return TRUE;
}

RhProjectList *rh_projects_new(void) {
    RhProjectList *self = g_new0(RhProjectList, 1);
    self->paths = g_ptr_array_new_with_free_func(g_free);
    return self;
}

void rh_projects_free(RhProjectList *self) {
    if (self == NULL) {
        return;
    }
    g_ptr_array_unref(self->paths);
    g_free(self->active);
    g_free(self);
}

gboolean rh_projects_is_project_dir(const char *folder) {
    if (folder == NULL || folder[0] == '\0' ||
        !g_file_test(folder, G_FILE_TEST_IS_DIR)) {
        return FALSE;
    }
    if (rh_project_is_gradle(folder)) {
        return TRUE;
    }
    static const char *const markers[] = {".project", ".classpath",
                                           "pom.xml"};
    for (size_t i = 0; i < G_N_ELEMENTS(markers); i++) {
        char *path = g_build_filename(folder, markers[i], NULL);
        gboolean found = g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_free(path);
        if (found) {
            return TRUE;
        }
    }
    return FALSE;
}

gboolean rh_projects_load(RhProjectList *self, const char *workspace,
                          GError **error) {
    if (self == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "No project registry");
        return FALSE;
    }
    g_ptr_array_set_size(self->paths, 0);
    g_clear_pointer(&self->active, g_free);
    char *ws = canonical_workspace(workspace);
    if (ws == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Workspace path is required");
        return FALSE;
    }
    char *path = registry_path(ws);
    GKeyFile *kf = g_key_file_new();
    GError *local = NULL;
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, &local)) {
        gboolean missing = g_error_matches(local, G_FILE_ERROR,
                                           G_FILE_ERROR_NOENT);
        g_clear_error(&local);
        g_key_file_free(kf);
        if (missing) {
            g_free(path);
            g_free(ws);
            return TRUE;
        }
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot read workspace registry %s", path);
        g_free(path);
        g_free(ws);
        return FALSE;
    }
    GError *count_error = NULL;
    gint count = g_key_file_get_integer(kf, "projects", "count",
                                        &count_error);
    if (count_error != NULL) {
        g_clear_error(&count_error);
        count = 0;
    }
    if (count < 0 || count > MAX_REGISTRY_PROJECTS) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Invalid project count in workspace registry");
        g_key_file_free(kf);
        g_free(path);
        g_free(ws);
        return FALSE;
    }
    for (gint i = 0; i < count; i++) {
        char *key = g_strdup_printf("path%d", i);
        char *raw = g_key_file_get_string(kf, "projects", key, NULL);
        g_free(key);
        if (raw == NULL || raw[0] == '\0') {
            g_free(raw);
            continue;
        }
        char *canonical = resolve_path(ws, raw);
        g_free(raw);
        if (canonical == NULL) {
            continue;
        }
        if (directory_exists(canonical)) {
            add_canonical(self, canonical);
        }
        g_free(canonical);
    }
    char *active_raw = g_key_file_get_string(kf, "meta", "active", NULL);
    if (active_raw != NULL && active_raw[0] != '\0') {
        char *canonical = resolve_path(ws, active_raw);
        if (canonical != NULL && find_index(self, canonical) >= 0) {
            self->active = g_strdup(canonical);
        }
        g_free(canonical);
    }
    g_free(active_raw);
    g_key_file_free(kf);
    g_free(path);
    g_free(ws);
    return TRUE;
}

gboolean rh_projects_save(const RhProjectList *self, const char *workspace,
                          GError **error) {
    if (self == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "No project registry");
        return FALSE;
    }
    char *ws = canonical_workspace(workspace);
    if (ws == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Workspace path is required");
        return FALSE;
    }
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_integer(kf, "meta", "version", REGISTRY_VERSION);
    if (self->active != NULL && find_index(self, self->active) >= 0) {
        char *stored_active = storage_path(ws, self->active);
        g_key_file_set_string(kf, "meta", "active", stored_active);
        g_free(stored_active);
    }
    g_key_file_set_integer(kf, "projects", "count",
                           (gint)self->paths->len);
    for (guint i = 0; i < self->paths->len; i++) {
        const char *entry = g_ptr_array_index(self->paths, i);
        char *stored = storage_path(ws, entry);
        char *key = g_strdup_printf("path%u", i);
        g_key_file_set_string(kf, "projects", key, stored);
        g_free(key);
        g_free(stored);
    }
    gsize length = 0;
    char *data = g_key_file_to_data(kf, &length, NULL);
    g_key_file_free(kf);
    if (data == NULL) {
        g_free(ws);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot serialize workspace registry");
        return FALSE;
    }
    char *path = registry_path(ws);
    gboolean ok = rh_write_file_atomic(path, data, length, error);
    g_free(data);
    g_free(path);
    g_free(ws);
    return ok;
}

gboolean rh_projects_add(RhProjectList *self, const char *workspace,
                         const char *path, GError **error) {
    if (self == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "No project registry");
        return FALSE;
    }
    char *ws = canonical_workspace(workspace);
    char *canonical = resolve_path(ws, path);
    g_free(ws);
    if (canonical == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Project path is required");
        return FALSE;
    }
    if (!directory_exists(canonical)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "Project folder does not exist: %s", canonical);
        g_free(canonical);
        return FALSE;
    }
    add_canonical(self, canonical);
    g_free(canonical);
    return TRUE;
}

gboolean rh_projects_remove(RhProjectList *self, const char *workspace,
                            const char *path) {
    if (self == NULL) {
        return FALSE;
    }
    char *ws = canonical_workspace(workspace);
    char *canonical = resolve_path(ws, path);
    g_free(ws);
    gint index = find_index(self, canonical);
    if (index < 0) {
        g_free(canonical);
        return FALSE;
    }
    if (self->active != NULL &&
        g_strcmp0(self->active, canonical) == 0) {
        g_clear_pointer(&self->active, g_free);
    }
    g_ptr_array_remove_index(self->paths, (guint)index);
    g_free(canonical);
    return TRUE;
}

static int compare_names(gconstpointer a, gconstpointer b) {
    const char *left = *(const char *const *)a;
    const char *right = *(const char *const *)b;
    char *fa = g_utf8_casefold(left, -1);
    char *fb = g_utf8_casefold(right, -1);
    int cmp = g_strcmp0(fa, fb);
    g_free(fa);
    g_free(fb);
    if (cmp != 0) {
        return cmp;
    }
    return g_strcmp0(left, right);
}

guint rh_projects_discover(RhProjectList *self, const char *workspace) {
    if (self == NULL) {
        return 0;
    }
    char *ws = canonical_workspace(workspace);
    if (ws == NULL || !directory_exists(ws)) {
        g_free(ws);
        return 0;
    }
    guint added = 0;
    if (rh_projects_is_project_dir(ws)) {
        if (add_canonical(self, ws)) {
            added++;
        }
    }
    GDir *dir = g_dir_open(ws, 0, NULL);
    if (dir == NULL) {
        g_free(ws);
        return added;
    }
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
        if (name[0] == '.' || rh_workspace_is_ignored_dir(name)) {
            continue;
        }
        g_ptr_array_add(names, g_strdup(name));
    }
    g_dir_close(dir);
    if (names->len > 1) {
        g_ptr_array_sort(names, compare_names);
    }
    for (guint i = 0; i < names->len; i++) {
        const char *child_name = g_ptr_array_index(names, i);
        char *child = g_build_filename(ws, child_name, NULL);
        GStatBuf st;
        if (g_lstat(child, &st) == 0 && S_ISDIR(st.st_mode) &&
            rh_projects_is_project_dir(child)) {
            if (add_canonical(self, child)) {
                added++;
            }
        }
        g_free(child);
    }
    g_ptr_array_unref(names);
    g_free(ws);
    return added;
}

guint rh_projects_count(const RhProjectList *self) {
    return self != NULL ? self->paths->len : 0;
}

const char *rh_projects_get_path(const RhProjectList *self, guint index) {
    if (self == NULL || index >= self->paths->len) {
        return NULL;
    }
    return g_ptr_array_index(self->paths, index);
}

const char *rh_projects_get_name(const RhProjectList *self, guint index) {
    const char *path = rh_projects_get_path(self, index);
    if (path == NULL) {
        return NULL;
    }
    const char *base = rh_path_basename(path);
    return base != NULL && base[0] != '\0' ? base : path;
}

const char *rh_projects_get_active(const RhProjectList *self) {
    return self != NULL ? self->active : NULL;
}

gboolean rh_projects_set_active(RhProjectList *self, const char *workspace,
                                const char *path) {
    if (self == NULL) {
        return FALSE;
    }
    if (path == NULL) {
        g_clear_pointer(&self->active, g_free);
        return TRUE;
    }
    char *ws = canonical_workspace(workspace);
    char *canonical = resolve_path(ws, path);
    g_free(ws);
    if (canonical == NULL || find_index(self, canonical) < 0) {
        g_free(canonical);
        return FALSE;
    }
    if (g_strcmp0(self->active, canonical) != 0) {
        g_free(self->active);
        self->active = g_strdup(canonical);
    }
    g_free(canonical);
    return TRUE;
}

const char *rh_projects_get_first(const RhProjectList *self) {
    if (self == NULL || self->paths->len == 0) {
        return NULL;
    }
    return g_ptr_array_index(self->paths, 0);
}
