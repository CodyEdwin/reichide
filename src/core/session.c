/*
 * reichide/core/session.c — workspace tab/cursor session persistence.
 */
#include "reichide/core/session.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
    char *path;
    int line;
    int column;
} TabEntry;

struct _RhSession {
    char *workspace;
    GPtrArray *tabs; /* TabEntry* */
    guint active;
};

static void tab_entry_free(gpointer data) {
    TabEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->path);
    g_free(entry);
}

RhSession *rh_session_new(void) {
    RhSession *self = g_new0(RhSession, 1);
    self->tabs = g_ptr_array_new_with_free_func(tab_entry_free);
    return self;
}

void rh_session_free(RhSession *self) {
    if (self == NULL) {
        return;
    }
    g_free(self->workspace);
    g_ptr_array_unref(self->tabs);
    g_free(self);
}

char *rh_session_default_path(void) {
    return g_build_filename(g_get_user_config_dir(), "reichide", "session.ini",
                            NULL);
}

void rh_session_set_workspace(RhSession *self, const char *workspace) {
    if (self == NULL) {
        return;
    }
    g_free(self->workspace);
    self->workspace = workspace != NULL && workspace[0] != '\0'
                          ? g_canonicalize_filename(workspace, NULL)
                          : NULL;
}

const char *rh_session_get_workspace(const RhSession *self) {
    return self != NULL ? self->workspace : NULL;
}

void rh_session_add_tab(RhSession *self, const char *path, int line,
                        int column) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        return;
    }
    TabEntry *entry = g_new0(TabEntry, 1);
    entry->path = g_canonicalize_filename(path, NULL);
    entry->line = line < 1 ? 1 : line;
    entry->column = column < 1 ? 1 : column;
    g_ptr_array_add(self->tabs, entry);
}

guint rh_session_tab_count(const RhSession *self) {
    return self != NULL ? self->tabs->len : 0;
}

gboolean rh_session_get_tab(const RhSession *self, guint index,
                            const char **path, int *line, int *column) {
    if (self == NULL || index >= self->tabs->len) {
        return FALSE;
    }
    TabEntry *entry = g_ptr_array_index(self->tabs, index);
    if (path != NULL) {
        *path = entry->path;
    }
    if (line != NULL) {
        *line = entry->line;
    }
    if (column != NULL) {
        *column = entry->column;
    }
    return TRUE;
}

void rh_session_set_active(RhSession *self, guint index) {
    if (self == NULL) {
        return;
    }
    self->active = self->tabs->len == 0
                       ? 0
                       : MIN(index, self->tabs->len - 1);
}

guint rh_session_get_active(const RhSession *self) {
    return self != NULL ? self->active : 0;
}

void rh_session_clear(RhSession *self) {
    if (self == NULL) {
        return;
    }
    g_free(self->workspace);
    self->workspace = NULL;
    g_ptr_array_set_size(self->tabs, 0);
    self->active = 0;
}

gboolean rh_session_load(RhSession *self, const char *path, GError **error) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Session path is required");
        return FALSE;
    }
    rh_session_clear(self);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        return TRUE;
    }
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, error)) {
        g_key_file_free(kf);
        return FALSE;
    }
    char *workspace = g_key_file_get_string(kf, "session", "workspace", NULL);
    if (workspace != NULL && workspace[0] != '\0') {
        rh_session_set_workspace(self, workspace);
    }
    g_free(workspace);
    int active = g_key_file_get_integer(kf, "session", "active", NULL);
    int count = g_key_file_get_integer(kf, "session", "count", NULL);
    for (int i = 0; i < count && i < 256; i++) {
        char *group = g_strdup_printf("tab-%d", i);
        char *tab_path = g_key_file_get_string(kf, group, "path", NULL);
        int line = g_key_file_get_integer(kf, group, "line", NULL);
        int column = g_key_file_get_integer(kf, group, "column", NULL);
        if (tab_path != NULL && tab_path[0] != '\0') {
            rh_session_add_tab(self, tab_path, line, column);
        }
        g_free(tab_path);
        g_free(group);
    }
    rh_session_set_active(self, active < 0 ? 0 : (guint)active);
    g_key_file_free(kf);
    return TRUE;
}

gboolean rh_session_save(const RhSession *self, const char *path,
                         GError **error) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Session path is required");
        return FALSE;
    }
    GKeyFile *kf = g_key_file_new();
    if (self->workspace != NULL) {
        g_key_file_set_string(kf, "session", "workspace", self->workspace);
    }
    g_key_file_set_integer(kf, "session", "active", (int)self->active);
    g_key_file_set_integer(kf, "session", "count", (int)self->tabs->len);
    for (guint i = 0; i < self->tabs->len; i++) {
        TabEntry *entry = g_ptr_array_index(self->tabs, i);
        char *group = g_strdup_printf("tab-%u", i);
        g_key_file_set_string(kf, group, "path", entry->path);
        g_key_file_set_integer(kf, group, "line", entry->line);
        g_key_file_set_integer(kf, group, "column", entry->column);
        g_free(group);
    }
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    g_key_file_free(kf);
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    gboolean ok = g_file_set_contents(path, data != NULL ? data : "", (gssize)len,
                                      error);
    g_free(data);
    return ok;
}
