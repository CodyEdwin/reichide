/*
 * reichide/core/history.h — local file history snapshots.
 *
 * Responsibility: before/while saving, store capped per-file snapshots under
 * $XDG_CACHE_HOME/reichide/history/<hash>/ so the Compare editor can diff
 * against previous versions. Snapshot file names are UTC timestamps with
 * microsecond precision; listing is newest-first.
 */
#ifndef REICHIDE_CORE_HISTORY_H
#define REICHIDE_CORE_HISTORY_H

#include <glib.h>

/* Directory holding snapshots for @path (caller frees). */
char *rh_history_directory(const char *path);

/* Save @content as a snapshot (prunes oldest beyond 30). @timestamp_us is used
 * for the file name (0 means current time). Returns TRUE and optionally writes
 * the snapshot path. */
gboolean rh_history_save(const char *path, const char *content,
                         gint64 timestamp_us, char **out_snapshot,
                         GError **error);

/* GPtrArray of newly allocated full snapshot paths, newest first. */
GPtrArray *rh_history_list(const char *path);

/* Read snapshot content (caller frees with g_free). */
char *rh_history_read(const char *snapshot_path, GError **error);

/* Delete all snapshots for @path. */
gboolean rh_history_clear(const char *path, GError **error);

#endif /* REICHIDE_CORE_HISTORY_H */
