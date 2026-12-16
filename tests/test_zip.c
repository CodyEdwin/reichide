#include "reichide/core/zip.h"
#include "rh_test.h"

#include <zlib.h>

static void w16(GByteArray *out, guint16 v) {
    guint8 b[2] = {(guint8)(v & 0xff), (guint8)((v >> 8) & 0xff)};
    g_byte_array_append(out, b, 2);
}

static void w32(GByteArray *out, guint32 v) {
    guint8 b[4] = {(guint8)(v & 0xff), (guint8)((v >> 8) & 0xff),
                   (guint8)((v >> 16) & 0xff), (guint8)((v >> 24) & 0xff)};
    g_byte_array_append(out, b, 4);
}

typedef struct {
    const char *name;
    const char *data;
    guint16 method;
    guint32 comp_size;
    guint32 local_offset;
} Entry;

static guint32 raw_deflate(const char *data, GByteArray *out) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                 Z_DEFAULT_STRATEGY);
    guint8 buf[512];
    zs.next_in = (Bytef *)data;
    zs.avail_in = (uInt)strlen(data);
    int rc;
    do {
        zs.next_out = buf;
        zs.avail_out = sizeof(buf);
        rc = deflate(&zs, Z_FINISH);
        g_byte_array_append(out, buf, sizeof(buf) - zs.avail_out);
    } while (rc == Z_OK);
    deflateEnd(&zs);
    return (guint32)out->len;
}

static void build_zip(const char *path) {
    GByteArray *out = g_byte_array_new();
    Entry entries[] = {
        {"a.txt", "hello stored", 0, 0, 0},
        {"dir/", "", 0, 0, 0},
        {"dir/b.txt", "deflated hello deflated hello", 8, 0, 0},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(entries); i++) {
        Entry *e = &entries[i];
        e->local_offset = out->len;
        GByteArray *payload = g_byte_array_new();
        if (e->method == 8) {
            e->comp_size = raw_deflate(e->data, payload);
        } else {
            e->comp_size = (guint32)strlen(e->data);
            g_byte_array_append(payload, (const guint8 *)e->data,
                                (guint)strlen(e->data));
        }
        w32(out, 0x04034b50u);
        w16(out, 20);
        w16(out, 0);
        w16(out, e->method);
        w16(out, 0);
        w16(out, 0);
        w32(out, 0);
        w32(out, e->comp_size);
        w32(out, (guint32)strlen(e->data));
        w16(out, (guint16)strlen(e->name));
        w16(out, 0);
        g_byte_array_append(out, (const guint8 *)e->name,
                            (guint)strlen(e->name));
        g_byte_array_append(out, payload->data, payload->len);
        g_byte_array_free(payload, TRUE);
    }
    guint32 cd_offset = out->len;
    for (size_t i = 0; i < G_N_ELEMENTS(entries); i++) {
        Entry *e = &entries[i];
        w32(out, 0x02014b50u);
        w16(out, 20);
        w16(out, 20);
        w16(out, 0);
        w16(out, e->method);
        w16(out, 0);
        w16(out, 0);
        w32(out, 0);
        w32(out, e->comp_size);
        w32(out, (guint32)strlen(e->data));
        w16(out, (guint16)strlen(e->name));
        w16(out, 0);
        w16(out, 0);
        w16(out, 0);
        w16(out, 0);
        w32(out, 0);
        w32(out, e->local_offset);
        g_byte_array_append(out, (const guint8 *)e->name,
                            (guint)strlen(e->name));
    }
    guint32 cd_size = out->len - cd_offset;
    w32(out, 0x06054b50u);
    w16(out, 0);
    w16(out, 0);
    w16(out, G_N_ELEMENTS(entries));
    w16(out, G_N_ELEMENTS(entries));
    w32(out, cd_size);
    w32(out, cd_offset);
    w16(out, 0);
    g_file_set_contents(path, (const gchar *)out->data, out->len, NULL);
    g_byte_array_free(out, TRUE);
}

static void test_zip_read(void) {
    char *dir = g_dir_make_tmp("rh-zip-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "sample.jar", NULL);
    build_zip(path);
    GError *error = NULL;
    RhZip *zip = rh_zip_open(path, &error);
    RH_CHECK(zip != NULL);
    RH_CHECK(error == NULL);
    RH_CHECK_INT_EQ(rh_zip_entry_count(zip), 3);
    const RhZipEntry *e = rh_zip_entry_get(zip, 0);
    RH_CHECK_STR_EQ(e->name, "a.txt");
    RH_CHECK(!e->is_dir);
    char *data = NULL;
    gsize len = 0;
    RH_CHECK(rh_zip_read_entry(zip, 0, &data, &len, &error));
    RH_CHECK_INT_EQ(len, 12);
    RH_CHECK_STR_EQ(data, "hello stored");
    g_free(data);
    e = rh_zip_entry_get(zip, 1);
    RH_CHECK(e->is_dir);
    RH_CHECK(rh_zip_read_entry(zip, 1, &data, &len, &error));
    RH_CHECK_INT_EQ(len, 0);
    RH_CHECK_STR_EQ(data, "");
    g_free(data);
    data = NULL;
    e = rh_zip_entry_get(zip, 2);
    RH_CHECK_STR_EQ(e->name, "dir/b.txt");
    RH_CHECK_INT_EQ(e->method, 8);
    len = 0;
    RH_CHECK(rh_zip_read_entry(zip, 2, &data, &len, &error));
    RH_CHECK_STR_EQ(data, "deflated hello deflated hello");
    RH_CHECK_INT_EQ(len, 29);
    g_free(data);
    rh_zip_free(zip);

    RhZip *bad = rh_zip_open("/nonexistent-rh-zip.jar", &error);
    RH_CHECK(bad == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    rh_test_remove_tree(dir);
    g_free(path);
    g_free(dir);
}

RH_TEST_MAIN("zip", {
    RH_RUN(test_zip_read);
})
