/*
 * reichide/core/tasks.h — TODO/FIXME task marker scanning.
 *
 * Responsibility: find task tags (TODO, FIXME, XXX, HACK, NOTE) in source
 * text and workspace files, returning file/line/column and message for the
 * Tasks view. Pure C, no GTK.
 */
#ifndef REICHIDE_CORE_TASKS_H
#define REICHIDE_CORE_TASKS_H

#include <glib.h>

typedef struct {
    char *path;     /* absolute path, or "" for in-memory text scans */
    char *tag;      /* "TODO", "FIXME", ... */
    char *message;  /* trimmed message after the tag (may be "") */
    int line;       /* 1-based */
    int column;     /* 1-based codepoint column of the tag */
} RhTaskMarker;

void rh_task_marker_free(gpointer data);

/* Scan @text. @path is recorded on each marker (copied; may be NULL/""). */
GPtrArray *rh_tasks_scan_text(const char *text, const char *path);

/* Recursively scan @root for text files up to 1 MiB (hidden and ignored
 * directories skipped). @max_results == 0 defaults to 2000. Returns
 * RhTaskMarker* sorted by path/line/column; on invalid root returns NULL and
 * sets @error. */
GPtrArray *rh_tasks_scan_root(const char *root, gboolean include_hidden,
                              guint max_results, GError **error);

/* Allow callers to configure extra tags (e.g. "OPTIMIZE"). Owned copy. */
GPtrArray *rh_tasks_default_tags(void);

#endif /* REICHIDE_CORE_TASKS_H */
