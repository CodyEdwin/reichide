#include "reichide/core/keymap.h"
#include "rh_test.h"

static void test_keymap_defaults_and_set(void) {
    RhKeymap *km = rh_keymap_new();
    RH_CHECK(km != NULL);
    RH_CHECK(rh_keymap_count(km) > 20);
    RH_CHECK_STR_EQ(rh_keymap_lookup(km, "app.java-definition"), "F12");
    RH_CHECK(rh_keymap_set(km, "app.java-definition", "<Control>d"));
    RH_CHECK_STR_EQ(rh_keymap_lookup(km, "app.java-definition"), "<Control>d");
    RH_CHECK(rh_keymap_set(km, "app.custom", "  <Alt>x  "));
    RH_CHECK_STR_EQ(rh_keymap_lookup(km, "app.custom"), "<Alt>x");
    RH_CHECK(!rh_keymap_set(km, "", "x"));
    RhKeymap *copy = rh_keymap_clone(km);
    rh_keymap_reset_defaults(km);
    RH_CHECK_STR_EQ(rh_keymap_lookup(km, "app.java-definition"), "F12");
    RH_CHECK_STR_EQ(rh_keymap_lookup(copy, "app.java-definition"), "<Control>d");
    rh_keymap_free(copy);
    rh_keymap_free(km);
}

static void test_keymap_roundtrip(void) {
    char *dir = g_dir_make_tmp("rh-keymap-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "keybindings.ini", NULL);
    GError *error = NULL;
    RhKeymap *km = rh_keymap_new();
    RH_CHECK(rh_keymap_load(km, path, &error));
    RH_CHECK(rh_keymap_set(km, "app.save", "<Control><Alt>s"));
    RH_CHECK(rh_keymap_set(km, "app.undo", ""));
    RH_CHECK(rh_keymap_save(km, path, &error));
    RhKeymap *loaded = rh_keymap_new();
    RH_CHECK(rh_keymap_load(loaded, path, &error));
    RH_CHECK_STR_EQ(rh_keymap_lookup(loaded, "app.save"), "<Control><Alt>s");
    RH_CHECK_STR_EQ(rh_keymap_lookup(loaded, "app.undo"), "");
    RH_CHECK_STR_EQ(rh_keymap_lookup(loaded, "app.find"), "<Control>f");
    rh_keymap_free(loaded);
    rh_keymap_free(km);
    /* Corrupt file returns FALSE. */
    g_file_set_contents(path, "not a key file without group header", -1, NULL);
    RhKeymap *bad = rh_keymap_new();
    RH_CHECK(!rh_keymap_load(bad, path, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    /* Missing file is fine. */
    rh_keymap_free(bad);
    rh_test_remove_tree(dir);
    g_free(path);
    g_free(dir);
}

RH_TEST_MAIN("keymap", {
    RH_RUN(test_keymap_defaults_and_set);
    RH_RUN(test_keymap_roundtrip);
})
