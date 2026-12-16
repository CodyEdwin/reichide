/*
 * reichide/core/zip.c — read-only ZIP/JAR parsing and extraction.
 */
#include "reichide/core/zip.h"

#include <gio/gio.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    RhZipEntry info;
    gsize local_header_offset;
} ZipEntry;

struct _RhZip {
    char *path;
    guint8 *data;
    gsize len;
    GPtrArray *entries; /* ZipEntry* */
};

static guint16 rd16(const guint8 *p) {
    return (guint16)(p[0] | (p[1] << 8));
}

static guint32 rd32(const guint8 *p) {
    return (guint32)p[0] | ((guint32)p[1] << 8) |
           ((guint32)p[2] << 16) | ((guint32)p[3] << 24);
}

static void zip_entry_free(gpointer data) {
    ZipEntry *entry = data;
    if (entry == NULL) {
        return;
    }
    g_free(entry->info.name);
    g_free(entry);
}

void rh_zip_free(RhZip *self) {
    if (self == NULL) {
        return;
    }
    g_ptr_array_unref(self->entries);
    g_free(self->data);
    g_free(self->path);
    g_free(self);
}

RhZip *rh_zip_open(const char *path, GError **error) {
    if (path == NULL || path[0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Archive path is required");
        return NULL;
    }
    char *content = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &content, &len, error)) {
        return NULL;
    }
    if (len < 22) {
        g_free(content);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Not a ZIP archive (too small)");
        return NULL;
    }
    const guint8 *bytes = (const guint8 *)content;
    gsize search_start = len > 65557 ? len - 65557 : 0;
    gssize eocd = -1;
    for (gssize i = (gssize)len - 22; i >= (gssize)search_start; i--) {
        if (rd32(bytes + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) {
        g_free(content);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "ZIP end-of-central-directory record not found");
        return NULL;
    }
    guint16 total = rd16(bytes + eocd + 10);
    guint32 cd_size = rd32(bytes + eocd + 12);
    guint32 cd_offset = rd32(bytes + eocd + 16);
    if ((gsize)cd_offset > len || (gsize)cd_size > len - cd_offset) {
        g_free(content);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "ZIP central directory is out of range");
        return NULL;
    }
    RhZip *zip = g_new0(RhZip, 1);
    zip->path = g_strdup(path);
    zip->data = (guint8 *)content;
    zip->len = len;
    zip->entries = g_ptr_array_new_with_free_func(zip_entry_free);
    gsize pos = cd_offset;
    gsize cd_end = cd_offset + cd_size;
    for (guint i = 0; i < total && pos + 46 <= cd_end; i++) {
        if (rd32(bytes + pos) != 0x02014b50u) {
            break;
        }
        guint16 flags = rd16(bytes + pos + 8);
        guint16 method = rd16(bytes + pos + 10);
        guint32 comp_size = rd32(bytes + pos + 20);
        guint32 uncomp_size = rd32(bytes + pos + 24);
        guint16 name_len = rd16(bytes + pos + 28);
        guint16 extra_len = rd16(bytes + pos + 30);
        guint16 comment_len = rd16(bytes + pos + 32);
        guint32 local_offset = rd32(bytes + pos + 42);
        if (pos + 46 + name_len + extra_len + comment_len > cd_end) {
            break;
        }
        if ((flags & 1) != 0 || comp_size == 0xffffffffu ||
            uncomp_size == 0xffffffffu || local_offset == 0xffffffffu) {
            pos += 46 + name_len + extra_len + comment_len;
            continue; /* encrypted or ZIP64 entries are not supported */
        }
        ZipEntry *entry = g_new0(ZipEntry, 1);
        entry->info.name = g_strndup((const char *)bytes + pos + 46, name_len);
        entry->info.method = method;
        entry->info.compressed_size = comp_size;
        entry->info.uncompressed_size = uncomp_size;
        entry->info.is_dir = name_len > 0 &&
                             entry->info.name[name_len - 1] == '/';
        entry->local_header_offset = local_offset;
        g_ptr_array_add(zip->entries, entry);
        pos += 46 + name_len + extra_len + comment_len;
    }
    return zip;
}

guint rh_zip_entry_count(const RhZip *self) {
    return self != NULL ? self->entries->len : 0;
}

const RhZipEntry *rh_zip_entry_get(const RhZip *self, guint index) {
    if (self == NULL || index >= self->entries->len) {
        return NULL;
    }
    ZipEntry *entry = g_ptr_array_index(self->entries, index);
    return &entry->info;
}

gboolean rh_zip_read_entry(const RhZip *self, guint index, char **out_data,
                           gsize *out_len, GError **error) {
    if (out_data != NULL) {
        *out_data = NULL;
    }
    if (self == NULL || index >= self->entries->len) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Archive entry index is out of range");
        return FALSE;
    }
    ZipEntry *entry = g_ptr_array_index(self->entries, index);
    gsize off = entry->local_header_offset;
    if (off + 30 > self->len || rd32(self->data + off) != 0x04034b50u) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Invalid local ZIP header for %s", entry->info.name);
        return FALSE;
    }
    guint16 name_len = rd16(self->data + off + 26);
    guint16 extra_len = rd16(self->data + off + 28);
    gsize data_off = off + 30 + name_len + extra_len;
    if (data_off > self->len ||
        entry->info.compressed_size > self->len - data_off) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Compressed data out of range for %s", entry->info.name);
        return FALSE;
    }
    if (entry->info.uncompressed_size > 64u * 1024u * 1024u) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Archive entry too large to extract: %s",
                    entry->info.name);
        return FALSE;
    }
    if (entry->info.method == 0) {
        gsize size = entry->info.uncompressed_size;
        if (size > entry->info.compressed_size) {
            size = entry->info.compressed_size;
        }
        char *copy = g_malloc(size + 1);
        memcpy(copy, self->data + data_off, size);
        copy[size] = '\0';
        if (out_data != NULL) {
            *out_data = copy;
        } else {
            g_free(copy);
        }
        if (out_len != NULL) {
            *out_len = size;
        }
        return TRUE;
    }
    if (entry->info.method != 8) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                    "Unsupported ZIP compression method %u for %s",
                    entry->info.method, entry->info.name);
        return FALSE;
    }
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot initialize inflate for %s", entry->info.name);
        return FALSE;
    }
    gsize cap = entry->info.uncompressed_size > 0
                    ? entry->info.uncompressed_size : 4096;
    if (cap > 64u * 1024u * 1024u) {
        inflateEnd(&zs);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Archive entry too large: %s", entry->info.name);
        return FALSE;
    }
    guint8 *out = g_malloc(cap + 1);
    zs.next_in = self->data + data_off;
    zs.avail_in = (uInt)entry->info.compressed_size;
    zs.next_out = out;
    zs.avail_out = (uInt)cap;
    int rc = inflate(&zs, Z_FINISH);
    if (rc != Z_STREAM_END && rc != Z_OK) {
        inflateEnd(&zs);
        g_free(out);
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Cannot inflate %s (zlib error %d)", entry->info.name, rc);
        return FALSE;
    }
    gsize produced = zs.total_out;
    inflateEnd(&zs);
    out[produced] = '\0';
    if (out_data != NULL) {
        *out_data = (char *)out;
    } else {
        g_free(out);
    }
    if (out_len != NULL) {
        *out_len = produced;
    }
    return TRUE;
}
