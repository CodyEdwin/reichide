/*
 * reichide/core/keymap.c — keyboard shortcut defaults and persistence.
 */
#include "reichide/core/keymap.h"

#include <gio/gio.h>
#include <string.h>

#include "reichide/core/util.h"

typedef struct {
    char *action;
    char *accel;
} KeyEntry;

struct _RhKeymap {
    GPtrArray *entries; /* KeyEntry* */
};

static const char *const DEFAULT_KEYS[][2] = {
    {"app.open-workspace", "<Control>o"},
    {"app.new-project", "<Control><Shift>n"},
    {"app.import-project", "<Control><Alt>i"},
    {"app.open-project", "<Control><Alt>o"},
    {"app.switch-workspace", "<Control><Alt>w"},
    {"app.open-file", "<Control><Shift>o"},
    {"app.quick-open", "<Control>p"},
    {"app.command-palette", "<Control><Shift>p"},
    {"app.new-file", "<Control>n"},
    {"app.save", "<Control>s"},
    {"app.save-as", "<Control><Shift>s"},
    {"app.close-tab", "<Control>w"},
    {"app.undo", "<Control>z"},
    {"app.redo", "<Control><Shift>z"},
    {"app.find", "<Control>f"},
    {"app.replace", "<Control>h"},
    {"app.goto-line", "<Control>g"},
    {"app.editor-comment", "<Control>slash"},
    {"app.editor-duplicate", "<Control>d"},
    {"app.editor-move-up", "<Alt>Up"},
    {"app.editor-move-down", "<Alt>Down"},
    {"app.editor-cursor-above", "<Control><Alt>Up"},
    {"app.editor-cursor-below", "<Control><Alt>Down"},
    {"app.settings", "<Control>comma"},
    {"app.gradle-sync", "<Control><Alt>s"},
    {"app.gradle-rerun", "F9"},
    {"app.java-hover", "F1"},
    {"app.java-definition", "F12"},
    {"app.java-references", "<Shift>F12"},
    {"app.java-format", "<Alt><Shift>f"},
    {"app.find-in-files", "<Control><Shift>f"},
    {"app.terminal", "<Control>grave"},
    {"app.java-complete", "<Control>space"},
    {"app.java-rename", "F2"},
    {"app.java-signature", "<Control><Shift>space"},
    {"app.java-code-actions", "<Control>period"},
    {"app.java-organize-imports", "<Shift><Alt>o"},
    {"app.java-document-symbols", "<Control><Shift>l"},
    {"app.java-workspace-symbols", "<Control>t"},
    {"app.java-declaration", "F3"},
    {"app.java-implementation", "<Control>F12"},
    {"app.java-type-definition", "<Shift>F3"},
    {"app.java-smart-select", "<Shift><Alt>Right"},
    {"app.java-matching-bracket", "<Control><Shift>backslash"},
    {"app.java-peek-definition", "<Alt>F12"},
    {"app.java-peek-references", "<Shift><Alt>F12"},
    {"app.java-format-range", "<Control><Alt>f"},
    {"app.java-fold-toggle", "<Control><Shift>bracketleft"},
    {"app.nav-back", "<Alt>Left"},
    {"app.nav-forward", "<Alt>Right"},
    {"app.last-edit", "<Control>q"},
    {"app.open-type", "<Control><Shift>t"},
    {"app.open-resource", "<Control><Shift>r"},
    {"app.debug-toggle-breakpoint", "F9"},
    {"app.debug-java", "F5"},
    {"app.run-java", "F6"},
    {"app.editor-zoom-in", "<Control>plus"},
    {"app.editor-zoom-out", "<Control>minus"},
    {"app.editor-zoom-reset", "<Control>0"},
};

static void key_entry_free(gpointer data) {
    KeyEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->action);
    g_free(entry->accel);
    g_free(entry);
}

static void keymap_reset(RhKeymap *self) {
    g_ptr_array_set_size(self->entries, 0);
    for (gsize i = 0; i < G_N_ELEMENTS(DEFAULT_KEYS); i++) {
        KeyEntry *entry = g_new0(KeyEntry, 1);
        entry->action = g_strdup(DEFAULT_KEYS[i][0]);
        entry->accel = g_strdup(DEFAULT_KEYS[i][1]);
        g_ptr_array_add(self->entries, entry);
    }
}

RhKeymap *rh_keymap_new(void) {
    RhKeymap *self = g_new0(RhKeymap, 1);
    self->entries = g_ptr_array_new_with_free_func(key_entry_free);
    keymap_reset(self);
    return self;
}

RhKeymap *rh_keymap_clone(const RhKeymap *self) {
    if (self == NULL) {
        return NULL;
    }
    RhKeymap *copy = g_new0(RhKeymap, 1);
    copy->entries = g_ptr_array_new_with_free_func(key_entry_free);
    for (guint i = 0; i < self->entries->len; i++) {
        KeyEntry *src = g_ptr_array_index(self->entries, i);
        KeyEntry *entry = g_new0(KeyEntry, 1);
        entry->action = g_strdup(src->action);
        entry->accel = g_strdup(src->accel);
        g_ptr_array_add(copy->entries, entry);
    }
    return copy;
}

void rh_keymap_free(RhKeymap *self) {
    if (self == NULL) {
        return;
    }
    g_ptr_array_unref(self->entries);
    g_free(self);
}

char *rh_keymap_default_path(void) {
    return g_build_filename(g_get_user_config_dir(), "reichide",
                            "keybindings.ini", NULL);
}

gboolean rh_keymap_load(RhKeymap *self, const char *path, GError **error) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Keymap path is required");
        return FALSE;
    }
    keymap_reset(self);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        return TRUE;
    }
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, error)) {
        g_key_file_free(kf);
        return FALSE;
    }
    gsize count = 0;
    char **keys = g_key_file_get_keys(kf, "keybindings", &count, NULL);
    for (gsize i = 0; keys != NULL && i < count; i++) {
        char *value = g_key_file_get_string(kf, "keybindings", keys[i], NULL);
        if (value != NULL) {
            rh_keymap_set(self, keys[i], value);
            g_free(value);
        }
    }
    g_strfreev(keys);
    g_key_file_free(kf);
    return TRUE;
}

gboolean rh_keymap_save(const RhKeymap *self, const char *path,
                        GError **error) {
    if (self == NULL || path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Keymap path is required");
        return FALSE;
    }
    GKeyFile *kf = g_key_file_new();
    for (guint i = 0; i < self->entries->len; i++) {
        KeyEntry *entry = g_ptr_array_index(self->entries, i);
        g_key_file_set_string(kf, "keybindings", entry->action,
                              entry->accel != NULL ? entry->accel : "");
    }
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    g_key_file_free(kf);
    if (data == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot serialize keymap");
        return FALSE;
    }
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    gboolean ok = rh_write_file_atomic(path, data, len, error);
    g_free(data);
    return ok;
}

guint rh_keymap_count(const RhKeymap *self) {
    return self != NULL ? self->entries->len : 0;
}

gboolean rh_keymap_get(const RhKeymap *self, guint index,
                       const char **action, const char **accel) {
    if (self == NULL || index >= self->entries->len) {
        return FALSE;
    }
    KeyEntry *entry = g_ptr_array_index(self->entries, index);
    if (action != NULL) {
        *action = entry->action;
    }
    if (accel != NULL) {
        *accel = entry->accel;
    }
    return TRUE;
}

const char *rh_keymap_lookup(const RhKeymap *self, const char *action) {
    if (self == NULL || action == NULL) {
        return NULL;
    }
    for (guint i = 0; i < self->entries->len; i++) {
        KeyEntry *entry = g_ptr_array_index(self->entries, i);
        if (strcmp(entry->action, action) == 0) {
            return entry->accel;
        }
    }
    return NULL;
}

gboolean rh_keymap_set(RhKeymap *self, const char *action, const char *accel) {
    if (self == NULL || action == NULL || action[0] == '\0') {
        return FALSE;
    }
    char *clean = rh_strdup_trim(accel != NULL ? accel : "");
    for (guint i = 0; i < self->entries->len; i++) {
        KeyEntry *entry = g_ptr_array_index(self->entries, i);
        if (strcmp(entry->action, action) == 0) {
            g_free(entry->accel);
            entry->accel = clean;
            return TRUE;
        }
    }
    KeyEntry *entry = g_new0(KeyEntry, 1);
    entry->action = g_strdup(action);
    entry->accel = clean;
    g_ptr_array_add(self->entries, entry);
    return TRUE;
}

void rh_keymap_reset_defaults(RhKeymap *self) {
    if (self != NULL) {
        keymap_reset(self);
    }
}
