/*
 * reichide/tests/test_engine_client.c — integration test for the C engine
 * client against the real Java engine.
 *
 * Requires REICHIDE_ENGINE_CLASSPATH to point at the compiled engine classes
 * and gson jar (the Makefile test target sets it). Verifies:
 *   - request before start fails cleanly
 *   - rh_engine_start spawns the Java process
 *   - async ping call receives a correlated response with pong=true
 *   - stop/free are idempotent and safe
 */
#include "reichide/engine/engine.h"

#include "rh_test.h"

#include <glib.h>
#include <glib/gstdio.h>

typedef struct {
    GMainLoop *loop;
    gboolean got_response;
    gboolean ok;
    gboolean pong;
    gboolean timed_out;
    char *engine_version;
    char *error_message;
} PingState;

static void on_ping_response(RhEngine *engine, gboolean ok, JsonNode *result,
                             const char *error_message, gpointer user_data) {
    (void)engine;
    PingState *state = user_data;
    state->got_response = TRUE;
    state->ok = ok;
    if (ok && result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        JsonObject *obj = json_node_get_object(result);
        if (json_object_has_member(obj, "pong")) {
            state->pong = json_object_get_boolean_member_with_default(
                obj, "pong", FALSE);
        }
        state->engine_version = g_strdup(
            json_object_get_string_member_with_default(obj, "engine_version", ""));
    } else {
        state->error_message = g_strdup(error_message != NULL ? error_message
                                                              : "unknown");
    }
    g_main_loop_quit(state->loop);
}

static gboolean on_timeout(gpointer user_data) {
    PingState *state = user_data;
    state->timed_out = TRUE;
    g_main_loop_quit(state->loop);
    return G_SOURCE_REMOVE;
}

static void test_not_started(void) {
    RhEngine *engine = rh_engine_new(NULL, NULL);
    GError *error = NULL;
    JsonNode *params = json_node_alloc();
    json_node_init_object(params, json_object_new());
    RH_CHECK(rh_engine_call(engine, "ping", params, NULL, NULL, &error) == 0);
    RH_CHECK(error != NULL);
    RH_CHECK(!rh_engine_is_running(engine));
    g_clear_error(&error);
    json_node_free(params);
    rh_engine_stop(engine);
    rh_engine_free(engine);
}

static void test_ping(void) {
    char *java = rh_engine_find_java();
    RH_CHECK(java != NULL && java[0] != '\0');
    g_free(java);

    RhEngine *engine = rh_engine_new(NULL, NULL);
    GError *error = NULL;
    RH_CHECK(rh_engine_start(engine, &error));
    RH_CHECK(rh_engine_is_running(engine));

    PingState state = {.loop = g_main_loop_new(NULL, FALSE)};
    guint timeout_id = g_timeout_add(6000, on_timeout, &state);
    JsonObject *params_obj = json_object_new();
    JsonNode *params = json_node_alloc();
    json_node_init_object(params, params_obj);
    json_object_unref(params_obj);
    guint64 id = rh_engine_call(engine, "ping", params, on_ping_response,
                                &state, &error);
    RH_CHECK(id > 0);
    json_node_free(params);
    g_main_loop_run(state.loop);
    if (!state.timed_out) {
        g_source_remove(timeout_id);
    }
    RH_CHECK(state.got_response);
    RH_CHECK(state.ok);
    RH_CHECK(state.pong);
    RH_CHECK_STR_EQ(state.engine_version, "0.1.0");
    g_free(state.engine_version);
    g_free(state.error_message);
    g_main_loop_unref(state.loop);

    rh_engine_stop(engine);
    RH_CHECK(!rh_engine_is_running(engine));
    rh_engine_stop(engine); /* idempotent */
    rh_engine_free(engine);
}

static void test_classpath_from_executable(void) {
    const char *saved_cp = g_getenv("REICHIDE_ENGINE_CLASSPATH");
    char *saved_cp_copy = saved_cp != NULL ? g_strdup(saved_cp) : NULL;
    char *saved_cwd = g_get_current_dir();
    g_unsetenv("REICHIDE_ENGINE_CLASSPATH");
    RH_CHECK(g_chdir("/tmp") == 0);
    char *cp = rh_engine_default_classpath();
    RH_CHECK(cp != NULL && cp[0] != '\0');
    RH_CHECK(strstr(cp, "engine-classes") != NULL);
    RH_CHECK(strstr(cp, "gson") != NULL);
    char **entries = g_strsplit(cp, G_SEARCHPATH_SEPARATOR_S, -1);
    for (guint i = 0; entries[i] != NULL; i++) {
        if (entries[i][0] != '\0') {
            RH_CHECK(g_file_test(entries[i], G_FILE_TEST_EXISTS));
        }
    }
    g_strfreev(entries);
    g_free(cp);
    RH_CHECK(g_chdir(saved_cwd) == 0);
    if (saved_cp_copy != NULL) {
        g_setenv("REICHIDE_ENGINE_CLASSPATH", saved_cp_copy, TRUE);
    }
    g_free(saved_cp_copy);
    g_free(saved_cwd);
}

typedef struct {
    GMainLoop *loop;
    gboolean got_response;
    gboolean ok;
    gboolean pong;
    gboolean timed_out;
    char *error_message;
} RestartState;

static void on_restart_response(RhEngine *engine, gboolean ok, JsonNode *result,
                                const char *error_message, gpointer user_data) {
    (void)engine;
    RestartState *state = user_data;
    state->got_response = TRUE;
    state->ok = ok;
    if (ok && result != NULL && JSON_NODE_HOLDS_OBJECT(result)) {
        state->pong = json_object_get_boolean_member_with_default(
            json_node_get_object(result), "pong", FALSE);
    } else {
        state->error_message = g_strdup(error_message != NULL ? error_message
                                                              : "unknown");
    }
    g_main_loop_quit(state->loop);
}

static void test_restart_after_exit(void) {
    char *real_java = rh_engine_find_java();
    RH_CHECK(real_java != NULL && real_java[0] != '\0');
    const char *saved_java = g_getenv("REICHIDE_JAVA");
    char *saved_java_copy = saved_java != NULL ? g_strdup(saved_java) : NULL;

    char *tmpdir = g_dir_make_tmp("rh-engine-restart-XXXXXX", NULL);
    RH_CHECK(tmpdir != NULL);
    char *fake_java = g_build_filename(tmpdir, "fake-java", NULL);
    RH_CHECK(g_file_set_contents(fake_java,
        "#!/bin/sh\nsleep 0.15\nexit 0\n", -1, NULL));
    RH_CHECK(g_chmod(fake_java, 0755) == 0);
    g_setenv("REICHIDE_JAVA", fake_java, TRUE);

    RhEngine *engine = rh_engine_new(NULL, NULL);
    GError *error = NULL;
    RH_CHECK(rh_engine_start(engine, &error));
    RestartState state = {.loop = g_main_loop_new(NULL, FALSE)};
    guint timeout_id = g_timeout_add(6000, on_timeout, &state);
    JsonObject *params_obj = json_object_new();
    JsonNode *params = json_node_alloc();
    json_node_init_object(params, params_obj);
    json_object_unref(params_obj);
    RH_CHECK(rh_engine_call(engine, "ping", params, on_restart_response,
                            &state, &error) > 0);
    json_node_free(params);
    g_main_loop_run(state.loop);
    if (!state.timed_out) {
        g_source_remove(timeout_id);
    }
    RH_CHECK(state.got_response);
    RH_CHECK(!state.ok);
    RH_CHECK(state.error_message != NULL &&
             strstr(state.error_message, "exited") != NULL);
    RH_CHECK(!rh_engine_is_running(engine));
    g_free(state.error_message);
    g_main_loop_unref(state.loop);

    /* Simulate the user retrying after the engine died: the stale child must
     * be cleared and the replacement engine must start and answer pings. */
    g_setenv("REICHIDE_JAVA", real_java, TRUE);
    RH_CHECK(rh_engine_start(engine, &error));
    RH_CHECK(rh_engine_is_running(engine));
    RestartState second = {.loop = g_main_loop_new(NULL, FALSE)};
    timeout_id = g_timeout_add(6000, on_timeout, &second);
    params_obj = json_object_new();
    params = json_node_alloc();
    json_node_init_object(params, params_obj);
    json_object_unref(params_obj);
    RH_CHECK(rh_engine_call(engine, "ping", params, on_restart_response,
                            &second, &error) > 0);
    json_node_free(params);
    g_main_loop_run(second.loop);
    if (!second.timed_out) {
        g_source_remove(timeout_id);
    }
    RH_CHECK(second.got_response);
    RH_CHECK(second.ok);
    RH_CHECK(second.pong);
    g_free(second.error_message);
    g_main_loop_unref(second.loop);

    rh_engine_stop(engine);
    rh_engine_free(engine);
    if (saved_java_copy != NULL) {
        g_setenv("REICHIDE_JAVA", saved_java_copy, TRUE);
    } else {
        g_unsetenv("REICHIDE_JAVA");
    }
    g_free(saved_java_copy);
    g_remove(fake_java);
    g_rmdir(tmpdir);
    g_free(fake_java);
    g_free(tmpdir);
    g_free(real_java);
}

RH_TEST_MAIN("engine-client", {
    RH_RUN(test_not_started);
    RH_RUN(test_ping);
    RH_RUN(test_classpath_from_executable);
    RH_RUN(test_restart_after_exit);
})
