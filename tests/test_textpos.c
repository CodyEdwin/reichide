/*
 * reichide/tests/test_textpos.c — UTF-8/UTF-16 position conversion tests.
 */
#include "reichide/core/textpos.h"

#include "rh_test.h"

static void test_ascii(void) {
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix("abc", 3), 3);
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix("abc", 1), 1);
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix("", 0), 0);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix("abc", 3, 0), 0);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix("abc", 3, 2), 2);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix("abc", 3, 99), 3);
}

static void test_multibyte_and_surrogates(void) {
    /* "é" is 2 UTF-8 bytes / 1 UTF-16 unit */
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix("\xC3\xA9", 2), 1);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix("\xC3\xA9x", 3, 1), 2);
    /* "😀" U+1F600 is 4 UTF-8 bytes / 2 UTF-16 units */
    const char *emoji = "\xF0\x9F\x98\x80x";
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix(emoji, 5), 3);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix(emoji, 5, 1), 4);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix(emoji, 5, 2), 4);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix(emoji, 5, 3), 5);
    /* Invalid byte counts as one unit/byte and never loops. */
    const char bad[] = {'a', (char)0xff, 'b'};
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix(bad, 3), 3);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix(bad, 3, 2), 2);
    RH_CHECK_INT_EQ(rh_utf16_units_for_utf8_prefix(NULL, 5), 0);
    RH_CHECK_INT_EQ(rh_utf8_bytes_for_utf16_prefix(NULL, 5, 2), 0);
}

RH_TEST_MAIN("textpos", {
    RH_RUN(test_ascii);
    RH_RUN(test_multibyte_and_surrogates);
})
