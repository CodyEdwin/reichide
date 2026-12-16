/*
 * reichide/core/textpos.c — UTF-8/UTF-16 LSP position math.
 */
#include "reichide/core/textpos.h"

#include <string.h>

gsize rh_utf16_units_for_utf8_prefix(const char *utf8, gsize byte_len) {
    if (utf8 == NULL || byte_len == 0) {
        return 0;
    }
    gsize units = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    const unsigned char *limit = p + byte_len;
    while (p < limit) {
        gunichar cp = g_utf8_get_char_validated((const char *)p, limit - p);
        if (cp == (gunichar)-1 || cp == (gunichar)-2) {
            p++;
            units++;
            continue;
        }
        gsize step = (gsize)(g_utf8_next_char((const char *)p) - (const char *)p);
        if (step == 0 || p + step > limit) {
            break;
        }
        units += cp > 0xffff ? 2 : 1;
        p += step;
    }
    return units;
}

gsize rh_utf8_bytes_for_utf16_prefix(const char *utf8, gsize byte_len,
                                     gsize units) {
    if (utf8 == NULL || byte_len == 0 || units == 0) {
        return 0;
    }
    gsize seen = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    const unsigned char *limit = p + byte_len;
    while (p < limit) {
        const char *start = (const char *)p;
        gunichar cp = g_utf8_get_char_validated(start, limit - p);
        gsize step;
        gsize width;
        if (cp == (gunichar)-1 || cp == (gunichar)-2) {
            step = 1;
            width = 1;
        } else {
            step = (gsize)(g_utf8_next_char(start) - start);
            if (step == 0 || p + step > limit) {
                break;
            }
            width = cp > 0xffff ? 2 : 1;
        }
        seen += width;
        p += step;
        if (seen >= units) {
            return (gsize)(p - (const unsigned char *)utf8);
        }
    }
    return (gsize)(p - (const unsigned char *)utf8);
}
