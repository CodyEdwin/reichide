#include "reichide/core/history.h"
#include "rh_test.h"

static void test_history_roundtrip_and_prune(void) {
    char *cache = g_dir_make_tmp("rh-history-cache-XXXXXX", NULL);
    RH_CHECK(cache != NULL);
    g_setenv("XDG_CACHE_HOME", cache, TRUE);
    char *file = g_build_filename(cache, "src", "Main.java", NULL);
    GError *error = NULL;
    char *snap1 = NULL;
    RH_CHECK(rh_history_save(file, "v1\n", 1000, &snap1, &error));
    RH_CHECK(snap1 != NULL && g_file_test(snap1, G_FILE_TEST_EXISTS));
    char *snap2 = NULL;
    RH_CHECK(rh_history_save(file, "v2\n", 2000, &snap2, &error));
    GPtrArray *list = rh_history_list(file);
    RH_CHECK_INT_EQ(list->len, 2);
    RH_CHECK_STR_EQ(g_ptr_array_index(list, 0), snap2);
    RH_CHECK_STR_EQ(g_ptr_array_index(list, 1), snap1);
    char *content = rh_history_read(snap2, &error);
    RH_CHECK_STR_EQ(content, "v2\n");
    g_free(content);
    char *dir = rh_history_directory(file);
    RH_CHECK(strstr(dir, cache) != NULL);
    g_free(dir);
    g_ptr_array_unref(list);

    for (int i = 0; i < 35; i++) {
        char *snap = NULL;
        RH_CHECK(rh_history_save(file, "v", 3000 + i, &snap, &error));
        g_free(snap);
    }
    list = rh_history_list(file);
    RH_CHECK_INT_EQ(list->len, 30);
    g_ptr_array_unref(list);

    RH_CHECK(rh_history_clear(file, &error));
    list = rh_history_list(file);
    RH_CHECK_INT_EQ(list->len, 0);
    g_ptr_array_unref(list);
    g_free(snap1);
    g_free(snap2);
    g_free(file);
    rh_test_remove_tree(cache);
    g_free(cache);
    g_unsetenv("XDG_CACHE_HOME");
}

RH_TEST_MAIN("history", {
    RH_RUN(test_history_roundtrip_and_prune);
})
