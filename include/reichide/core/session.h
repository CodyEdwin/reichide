/*
 * reichide/core/session.h — persisted workspace tab session.
 *
 * Responsibility: remember open editor tab paths and cursor positions (plus
 * the last active tab) in $XDG_CONFIG_HOME/reichide/session.ini so startup
 * with session restore reopens the same files. Pure GLib key-file code.
 */
#ifndef REICHIDE_CORE_SESSION_H
#define REICHIDE_CORE_SESSION_H

#include <glib.h>

typedef struct {
    char *path;
    int line;   /* 1-based */
    int column; /* 1-based */
} RhSessionTab;

typedef struct _RhSession RhSession;

RhSession *rh_session_new(void);
void rh_session_free(RhSession *self);

char *rh_session_default_path(void);

void rh_session_set_workspace(RhSession *self, const char *workspace);
const char *rh_session_get_workspace(const RhSession *self);
void rh_session_add_tab(RhSession *self, const char *path, int line,
                        int column);
guint rh_session_tab_count(const RhSession *self);
gboolean rh_session_get_tab(const RhSession *self, guint index,
                            const char **path, int *line, int *column);
void rh_session_set_active(RhSession *self, guint index);
guint rh_session_get_active(const RhSession *self);

/* Missing file is not an error (empty session). */
gboolean rh_session_load(RhSession *self, const char *path, GError **error);
gboolean rh_session_save(const RhSession *self, const char *path,
                         GError **error);
void rh_session_clear(RhSession *self);

#endif /* REICHIDE_CORE_SESSION_H */
