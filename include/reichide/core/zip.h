/*
 * reichide/core/zip.h — minimal read-only ZIP/JAR archive reader.
 *
 * Responsibility: parse the central directory of a ZIP/JAR archive and
 * extract entries stored (method 0) or deflated (method 8) using zlib. Used
 * by the JAR viewer and archive inspection features; no writing, encryption
 * or ZIP64 support. Pure C, no GTK.
 */
#ifndef REICHIDE_CORE_ZIP_H
#define REICHIDE_CORE_ZIP_H

#include <glib.h>

typedef struct {
    char *name;
    gsize compressed_size;
    gsize uncompressed_size;
    guint16 method;
    gboolean is_dir;
} RhZipEntry;

typedef struct _RhZip RhZip;

RhZip *rh_zip_open(const char *path, GError **error);
void rh_zip_free(RhZip *self);
guint rh_zip_entry_count(const RhZip *self);
const RhZipEntry *rh_zip_entry_get(const RhZip *self, guint index);
gboolean rh_zip_read_entry(const RhZip *self, guint index, char **out_data,
                           gsize *out_len, GError **error);

#endif /* REICHIDE_CORE_ZIP_H */
