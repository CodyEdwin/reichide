/*
 * reichide/core/textpos.h — UTF-8 / UTF-16 position conversion helpers.
 *
 * Responsibility: LSP positions are (line, UTF-16 code unit offset); GTK
 * text buffers and our Java lexer use UTF-8 codepoint/byte positions. These
 * pure helpers convert between UTF-8 byte prefixes and UTF-16 code unit
 * counts without any GTK dependency, so they can be unit-tested on emoji and
 * accented text. Invalid UTF-8 bytes are counted as one unit each to stay
 * robust while a document is malformed.
 */
#ifndef REICHIDE_CORE_TEXTPOS_H
#define REICHIDE_CORE_TEXTPOS_H

#include <glib.h>

/* Number of UTF-16 code units represented by the first @byte_len bytes of
 * @utf8. Supplementary codepoints (U+10000..) count as two units. */
gsize rh_utf16_units_for_utf8_prefix(const char *utf8, gsize byte_len);

/* Byte offset of the prefix of @utf8 (bounded by @byte_len) containing the
 * first @units UTF-16 code units. If @units falls in the middle of a
 * surrogate pair the whole codepoint is included; result is clamped to
 * @byte_len. */
gsize rh_utf8_bytes_for_utf16_prefix(const char *utf8, gsize byte_len,
                                     gsize units);

#endif /* REICHIDE_CORE_TEXTPOS_H */
