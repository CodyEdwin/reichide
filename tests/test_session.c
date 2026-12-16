#include "reichide/core/session.h"
#include "rh_test.h"

static void test_session_roundtrip(void) {
    char *dir = g_dir_make_tmp("rh-session-XXXXXX", NULL);
    RH_CHECK(dir != NULL);
    char *path = g_build_filename(dir, "session.ini", NULL);
    RhSession *s = rh_session_new();
    GError *error = NULL;
    RH_CHECK(rh_session_load(s, path, &error));
    RH_CHECK_INT_EQ(rh_session_tab_count(s), 0);
    rh_session_set_workspace(s, "/tmp/ws");
    rh_session_add_tab(s, "/tmp/ws/A.java", 10, 4);
    rh_session_add_tab(s, "/tmp/ws/B.java", 0, -1);
    rh_session_set_active(s, 5);
    RH_CHECK(rh_session_save(s, path, &error));
    rh_session_free(s);

    RhSession *loaded = rh_session_new();
    RH_CHECK(rh_session_load(loaded, path, &error));
    RH_CHECK_STR_EQ(rh_session_get_workspace(loaded), "/tmp/ws");
    RH_CHECK_INT_EQ(rh_session_tab_count(loaded), 2);
    const char *tab_path = NULL;
    int line = 0, col = 0;
    RH_CHECK(rh_session_get_tab(loaded, 0, &tab_path, &line, &col));
    RH_CHECK_STR_EQ(tab_path, "/tmp/ws/A.java");
    RH_CHECK_INT_EQ(line, 10);
    RH_CHECK_INT_EQ(col, 4);
    RH_CHECK(rh_session_get_tab(loaded, 1, &tab_path, &line, &col));
    RH_CHECK_INT_EQ(line, 1);
    RH_CHECK_INT_EQ(col, 1);
    RH_CHECK_INT_EQ(rh_session_get_active(loaded), 1);
    rh_session_clear(loaded);
    RH_CHECK_INT_EQ(rh_session_tab_count(loaded), 0);
    rh_session_free(loaded);

    rh_test_remove_tree(dir);
    g_free(path);
    g_free(dir);
}

RH_TEST_MAIN("session", {
    RH_RUN(test_session_roundtrip);
})
