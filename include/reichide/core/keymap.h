/*
 * reichide/core/keymap.h — editable keyboard shortcut map.
 *
 * Responsibility: own the ordered list of application action -> GTK
 * accelerator strings with ReichIDE's Eclipse-like defaults, overlay user
 * overrides from `~/.config/reichide/keybindings.ini`, and persist them
 * atomically. Empty accelerator disables an action. Pure GLib, no GTK.
 */
#ifndef REICHIDE_CORE_KEYMAP_H
#define REICHIDE_CORE_KEYMAP_H

#include <glib.h>

typedef struct _RhKeymap RhKeymap;

RhKeymap *rh_keymap_new(void);
RhKeymap *rh_keymap_clone(const RhKeymap *self);
void rh_keymap_free(RhKeymap *self);

char *rh_keymap_default_path(void);

/* Load @path over defaults; missing file is not an error. */
gboolean rh_keymap_load(RhKeymap *self, const char *path, GError **error);
gboolean rh_keymap_save(const RhKeymap *self, const char *path,
                        GError **error);

guint rh_keymap_count(const RhKeymap *self);
/* Borrowed strings valid until the keymap is mutated/freed. */
gboolean rh_keymap_get(const RhKeymap *self, guint index,
                       const char **action, const char **accel);
const char *rh_keymap_lookup(const RhKeymap *self, const char *action);
/* Add or update an action's accelerator (empty disables it). */
gboolean rh_keymap_set(RhKeymap *self, const char *action, const char *accel);
void rh_keymap_reset_defaults(RhKeymap *self);

#endif /* REICHIDE_CORE_KEYMAP_H */
