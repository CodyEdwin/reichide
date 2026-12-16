/*
 * reichide/engine/engine.c — GIOChannel-driven JSON-RPC client for the Java
 * engine.
 *
 * Design notes:
 *  - No threads: the child's stdout fd is watched by the GTK main loop, so
 *    callbacks, pending-table access and writes all happen on the main thread.
 *  - Reads may deliver partial lines; bytes accumulate in read_buf until '\n'.
 *  - On EOF/error the `engine.exited` event is synthesized so the UI can show
 *    a disconnected state without polling.
 *  - Engine stderr is silenced on purpose: stdout is reserved for protocol
 *    frames and the engine logs only diagnostics.
 */
#include "reichide/engine/engine.h"

#include <errno.h>
#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <json-glib/json-glib.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "reichide/core/util.h"

#define ENGINE_MAIN_CLASS "org.reicharch.ide.engine.EngineMain"
#define ENGINE_XMS "-Xms16m"
#define ENGINE_XMX "-Xmx256m"

typedef struct {
    RhEngineResponseFunc callback;
    gpointer user_data;
} PendingCall;

struct _RhEngine {
    RhEngineEventFunc event_cb;
    gpointer event_user_data;
    GSubprocess *process;
    GIOChannel *stdout_channel;
    guint watch_id;
    GString *read_buf;
    GHashTable *pending; /* GUINT_TO_POINTER(id) -> PendingCall* */
    guint64 next_id;
    gboolean running;
    gboolean exited_emitted;
};

/* ---- process environment helpers ------------------------------------- */

/* Return TRUE when @path is an executable file. */
static gboolean is_executable_file(const char *path) {
    return path != NULL && g_file_test(path, G_FILE_TEST_IS_EXECUTABLE) &&
           !g_file_test(path, G_FILE_TEST_IS_DIR);
}

char *rh_engine_find_java(void) {
    /* Explicit override wins (tests/power users). */
    const char *override = g_getenv("REICHIDE_JAVA");
    if (override != NULL && override[0] != '\0') {
        return g_strdup(override);
    }
    /* Respect JAVA_HOME only when it points at a Temurin JDK. */
    const char *java_home = g_getenv("JAVA_HOME");
    if (java_home != NULL && strstr(java_home, "temurin") != NULL) {
        char *candidate = g_build_filename(java_home, "bin", "java", NULL);
        if (is_executable_file(candidate)) {
            return candidate;
        }
        g_free(candidate);
    }
    /* Project rule: always use Eclipse Temurin JDK 21 for engine/Gradle
     * tooling. It is installed under /opt/temurin by packaging/install-temurin.sh
     * and is compatible with Gradle's Groovy build scripts (newer JREs such as
     * system Java 25 can break older Gradle releases). */
    static const char *const preferred[] = {
        "/opt/temurin/jdk-21/bin/java",
        "/usr/lib/jvm/java-21-openjdk-arm64/bin/java",
        "/usr/lib/jvm/java-21-openjdk/bin/java",
        "/usr/lib/jvm/java-17-openjdk-arm64/bin/java",
        "/usr/lib/jvm/java-17-openjdk/bin/java",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(preferred); i++) {
        if (is_executable_file(preferred[i])) {
            return g_strdup(preferred[i]);
        }
    }
    char *found = g_find_program_in_path("java");
    if (found != NULL) {
        return found;
    }
    return g_strdup("/usr/bin/java");
}

static gboolean regular_file_exists(const char *path) {
    return path != NULL && g_file_test(path, G_FILE_TEST_IS_REGULAR);
}

/* Build "<classes_dir>:<gson>" when both a compiled engine tree and gson
 * exist relative to @build_dir (the build/ directory beside the binary). */
static char *dev_classpath_from_build_dir(const char *build_dir) {
    if (build_dir == NULL || build_dir[0] == '\0') {
        return NULL;
    }
    char *classes = g_build_filename(build_dir, "engine-classes", NULL);
    char *main_class = g_build_filename(
        classes, "org", "reicharch", "ide", "engine", "EngineMain.class", NULL);
    char *gson_parent = g_build_filename(build_dir, "..", "engine", "lib",
                                         "gson-2.10.jar", NULL);
    char *gson_beside = g_build_filename(build_dir, "engine", "lib",
                                         "gson-2.10.jar", NULL);
    const char *gson = regular_file_exists(gson_parent) ? gson_parent
                        : regular_file_exists(gson_beside) ? gson_beside
                                                           : NULL;
    char *result = NULL;
    if (regular_file_exists(main_class) && gson != NULL) {
        result = g_strdup_printf("%s:%s", classes, gson);
    }
    g_free(classes);
    g_free(main_class);
    g_free(gson_parent);
    g_free(gson_beside);
    return result;
}

char *rh_engine_default_classpath(void) {
    const char *env = g_getenv("REICHIDE_ENGINE_CLASSPATH");
    if (env != NULL && env[0] != '\0') {
        return g_strdup(env);
    }
    /* Development layout relative to the executable, so launching from a
     * .desktop entry or any working directory still finds the build tree. */
    char exe_path[PATH_MAX];
    ssize_t exe_len = readlink("/proc/self/exe", exe_path,
                               sizeof(exe_path) - 1);
    if (exe_len > 0) {
        exe_path[exe_len] = '\0';
        char *exe_dir = g_path_get_dirname(exe_path);
        char *cp = dev_classpath_from_build_dir(exe_dir);
        if (cp == NULL) {
            /* Also support a binary placed at the repository root. */
            char *build_dir = g_build_filename(exe_dir, "build", NULL);
            cp = dev_classpath_from_build_dir(build_dir);
            g_free(build_dir);
        }
        g_free(exe_dir);
        if (cp != NULL) {
            return cp;
        }
    }
    /* Development layout relative to the current directory (tests/smoke). */
    char *cwd = g_get_current_dir();
    char *cwd_build = g_build_filename(cwd, "build", NULL);
    char *cwd_cp = dev_classpath_from_build_dir(cwd_build);
    g_free(cwd_build);
    g_free(cwd);
    if (cwd_cp != NULL) {
        return cwd_cp;
    }
    /* Installed layout (make install). */
    return g_strdup("/usr/local/lib/reichide/reichide-engine.jar:"
                    "/usr/local/lib/reichide/gson-2.10.jar");
}

/* ---- pending callback table ------------------------------------------ */

static void pending_free(gpointer data) {
    g_free(data);
}

/* Complete every in-flight request with an error so UI state machines never
 * wait forever after the engine exits. Callbacks run from a snapshot so they
 * may freely start a new engine or issue requests. */
static void fail_pending(RhEngine *self, const char *message) {
    if (self->pending == NULL || g_hash_table_size(self->pending) == 0) {
        return;
    }
    GPtrArray *calls = g_ptr_array_new_with_free_func(pending_free);
    GHashTableIter iter;
    gpointer key = NULL;
    gpointer value = NULL;
    g_hash_table_iter_init(&iter, self->pending);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        g_hash_table_iter_steal(&iter);
        g_ptr_array_add(calls, value);
    }
    for (guint i = 0; i < calls->len; i++) {
        PendingCall *call = g_ptr_array_index(calls, i);
        if (call->callback != NULL) {
            call->callback(self, FALSE, NULL, message, call->user_data);
        }
    }
    g_ptr_array_unref(calls);
}

/* ---- line parsing / dispatch ----------------------------------------- */

static void emit_exited(RhEngine *self, const char *reason) {
    if (self->exited_emitted || self->event_cb == NULL) {
        return;
    }
    self->exited_emitted = TRUE;
    JsonObject *data = json_object_new();
    json_object_set_string_member(data, "reason", reason);
    JsonNode *node = json_node_alloc();
    json_node_init_object(node, data);
    json_object_unref(data);
    self->event_cb(self, "engine.exited", node, self->event_user_data);
    json_node_free(node);
}

/* Dispatch one complete protocol line (called on the main thread). */
static void dispatch_line(RhEngine *self, const char *line) {
    JsonParser *parser = json_parser_new();
    GError *error = NULL;
    if (!json_parser_load_from_data(parser, line, -1, &error)) {
        g_clear_error(&error);
        g_object_unref(parser);
        return;
    }
    JsonNode *root = json_parser_get_root(parser);
    if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root)) {
        g_object_unref(parser);
        return;
    }
    JsonObject *obj = json_node_get_object(root);
    if (json_object_has_member(obj, "event")) {
        const char *name = json_object_get_string_member_with_default(
            obj, "event", "");
        JsonNode *data = json_object_has_member(obj, "data")
                             ? json_object_get_member(obj, "data")
                             : NULL;
        if (self->event_cb != NULL) {
            self->event_cb(self, name, data, self->event_user_data);
        }
        g_object_unref(parser);
        return;
    }
    if (!json_object_has_member(obj, "id")) {
        g_object_unref(parser);
        return;
    }
    guint64 id = (guint64)json_object_get_int_member_with_default(obj, "id", 0);
    PendingCall *pending = g_hash_table_lookup(
        self->pending, GUINT_TO_POINTER((guint)id));
    if (pending == NULL) {
        g_object_unref(parser);
        return;
    }
    /* Remove before invoking so the callback may issue another request or
     * free the engine safely. */
    g_hash_table_steal(self->pending, GUINT_TO_POINTER((guint)id));
    gboolean ok = json_object_has_member(obj, "result");
    JsonNode *result = NULL;
    char *error_message = NULL;
    if (ok) {
        result = json_object_get_member(obj, "result");
    } else if (json_object_has_member(obj, "error")) {
        JsonNode *err_node = json_object_get_member(obj, "error");
        if (JSON_NODE_HOLDS_OBJECT(err_node)) {
            JsonObject *err_obj = json_node_get_object(err_node);
            error_message = g_strdup(json_object_get_string_member_with_default(
                err_obj, "message", "Engine error"));
        } else {
            error_message = g_strdup("Engine error");
        }
    } else {
        error_message = g_strdup("Malformed engine response");
    }
    RhEngineResponseFunc callback = pending->callback;
    gpointer user_data = pending->user_data;
    pending_free(pending);
    if (callback != NULL) {
        callback(self, ok, ok ? result : NULL, ok ? NULL : error_message,
                 user_data);
    }
    g_free(error_message);
    g_object_unref(parser);
}

/* Drain available bytes from stdout, splitting complete lines. Returns FALSE
 * on EOF/error so the watch is removed. */
static gboolean read_available(RhEngine *self) {
    char buffer[4096];
    for (;;) {
        gsize bytes_read = 0;
        GIOStatus status = g_io_channel_read_chars(
            self->stdout_channel, buffer, sizeof(buffer), &bytes_read, NULL);
        if (status == G_IO_STATUS_NORMAL && bytes_read > 0) {
            g_string_append_len(self->read_buf, buffer, (gssize)bytes_read);
            gsize start = 0;
            for (gsize i = 0; i < self->read_buf->len; i++) {
                if (self->read_buf->str[i] == '\n') {
                    gsize length = i - start;
                    if (length > 0 && self->read_buf->str[start + length - 1] == '\r') {
                        length--;
                    }
                    char *line = g_strndup(self->read_buf->str + start, length);
                    if (line[0] != '\0') {
                        dispatch_line(self, line);
                    }
                    g_free(line);
                    start = i + 1;
                }
            }
            if (start > 0) {
                g_string_erase(self->read_buf, 0, (gssize)start);
            }
            if (status == G_IO_STATUS_AGAIN) {
                break;
            }
            continue;
        }
        if (status == G_IO_STATUS_AGAIN) {
            return TRUE;
        }
        return FALSE;
    }
    return TRUE;
}

static gboolean on_stdout_ready(GIOChannel *channel, GIOCondition condition,
                                gpointer user_data) {
    (void)channel;
    RhEngine *self = user_data;
    if (condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
        /* Drain any final buffered lines before reporting exit. */
        read_available(self);
        self->watch_id = 0;
        self->running = FALSE;
        emit_exited(self, "eof");
        fail_pending(self, "Engine process exited");
        return G_SOURCE_REMOVE;
    }
    if (!read_available(self)) {
        self->watch_id = 0;
        self->running = FALSE;
        emit_exited(self, "eof");
        fail_pending(self, "Engine process exited");
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* ---- public API ------------------------------------------------------- */

RhEngine *rh_engine_new(RhEngineEventFunc event_cb, gpointer event_user_data) {
    RhEngine *self = g_new0(RhEngine, 1);
    self->event_cb = event_cb;
    self->event_user_data = event_user_data;
    self->read_buf = g_string_new(NULL);
    self->pending = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL,
                                          pending_free);
    self->next_id = 1;
    return self;
}

gboolean rh_engine_start(RhEngine *self, GError **error) {
    g_return_val_if_fail(self != NULL, FALSE);
    if (self->process != NULL) {
        gboolean exited = g_subprocess_get_if_exited(self->process) ||
                          g_subprocess_get_if_signaled(self->process);
        if (self->running && !exited) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                        "Engine already started");
            return FALSE;
        }
        /* Previous engine exited (or its stdout closed): tear down the stale
         * GSubprocess/channel so a later request can restart it. */
        if (self->watch_id != 0) {
            g_source_remove(self->watch_id);
            self->watch_id = 0;
        }
        if (self->stdout_channel != NULL) {
            g_io_channel_unref(self->stdout_channel);
            self->stdout_channel = NULL;
        }
        if (!exited && g_subprocess_get_identifier(self->process) != NULL) {
            g_subprocess_force_exit(self->process);
        }
        g_subprocess_wait(self->process, NULL, NULL);
        g_clear_object(&self->process);
        self->running = FALSE;
        g_string_truncate(self->read_buf, 0);
    }
    char *java = rh_engine_find_java();
    char *classpath = rh_engine_default_classpath();
    char **entries = g_strsplit(classpath, G_SEARCHPATH_SEPARATOR_S, -1);
    for (guint i = 0; entries[i] != NULL; i++) {
        if (entries[i][0] == '\0') {
            continue;
        }
        if (!g_file_test(entries[i], G_FILE_TEST_EXISTS)) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                        "Engine classpath entry missing: %s", entries[i]);
            g_strfreev(entries);
            g_free(java);
            g_free(classpath);
            return FALSE;
        }
    }
    g_strfreev(entries);
    const char *argv[] = {
        java, ENGINE_XMS, ENGINE_XMX, "-cp", classpath, ENGINE_MAIN_CLASS, NULL,
    };
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
        G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    GSubprocess *process = g_subprocess_launcher_spawnv(launcher, argv, error);
    g_object_unref(launcher);
    g_free(java);
    g_free(classpath);
    if (process == NULL) {
        return FALSE;
    }
    self->process = process;
    GInputStream *stdout_pipe = g_subprocess_get_stdout_pipe(process);
    int fd = g_unix_input_stream_get_fd(G_UNIX_INPUT_STREAM(stdout_pipe));
    self->stdout_channel = g_io_channel_unix_new(fd);
    g_io_channel_set_encoding(self->stdout_channel, NULL, NULL);
    g_io_channel_set_buffered(self->stdout_channel, FALSE);
    g_io_channel_set_flags(self->stdout_channel, G_IO_FLAG_NONBLOCK, NULL);
    /* The channel does not own the fd; GSubprocess closes its pipe on unref. */
    g_io_channel_set_close_on_unref(self->stdout_channel, FALSE);
    self->watch_id = g_io_add_watch(
        self->stdout_channel, G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
        on_stdout_ready, self);
    self->running = TRUE;
    self->exited_emitted = FALSE;
    return TRUE;
}

typedef struct {
    GMainLoop *loop;
    GSubprocess *process;
    guint timeout_id;
    gboolean done;
    gboolean timed_out;
} WaitState;

static void wait_until_cb(GObject *source, GAsyncResult *result,
                          gpointer user_data) {
    WaitState *state = user_data;
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL);
    state->done = TRUE;
    g_main_loop_quit(state->loop);
}

static gboolean wait_timeout_cb(gpointer user_data) {
    WaitState *state = user_data;
    state->timeout_id = 0;
    state->timed_out = TRUE;
    /* Escalate to forced exit; the wait_async callback still fires and is
     * what allows us to free the stack state safely. */
    g_subprocess_force_exit(state->process);
    return G_SOURCE_REMOVE;
}

/* Block until @process exits, sending SIGTERM first and SIGKILL once
 * @timeout_ms elapses. Driven by a private main loop so the async wait
 * callback never outlives this stack frame. */
static void process_stop_graceful(GSubprocess *process, guint timeout_ms) {
    WaitState state = {
        .loop = g_main_loop_new(NULL, FALSE),
        .process = process,
        .timeout_id = 0,
        .done = FALSE,
        .timed_out = FALSE,
    };
    g_subprocess_wait_async(process, NULL, wait_until_cb, &state);
    if (!state.done) {
        state.timeout_id = g_timeout_add(timeout_ms, wait_timeout_cb, &state);
        g_main_loop_run(state.loop);
        if (state.timeout_id != 0) {
            g_source_remove(state.timeout_id);
            state.timeout_id = 0;
        }
    }
    g_main_loop_unref(state.loop);
}

void rh_engine_stop(RhEngine *self) {
    if (self == NULL) {
        return;
    }
    if (self->watch_id != 0) {
        g_source_remove(self->watch_id);
        self->watch_id = 0;
    }
    if (self->stdout_channel != NULL) {
        g_io_channel_unref(self->stdout_channel);
        self->stdout_channel = NULL;
    }
    if (self->process != NULL) {
        if (g_subprocess_get_identifier(self->process) != NULL) {
            /* Ask the engine to exit cleanly first so its shutdown hook can
             * close jdtls and Gradle daemons; escalate to SIGKILL after a
             * short deadline. The wait runs a private main loop because the
             * public stop() may itself be called from app teardown. */
            g_subprocess_send_signal(self->process, SIGTERM);
            process_stop_graceful(self->process, 2500);
        } else {
            g_subprocess_wait(self->process, NULL, NULL);
        }
        g_clear_object(&self->process);
    }
    self->running = FALSE;
    g_hash_table_remove_all(self->pending);
}

void rh_engine_free(RhEngine *self) {
    if (self == NULL) {
        return;
    }
    rh_engine_stop(self);
    g_hash_table_unref(self->pending);
    g_string_free(self->read_buf, TRUE);
    g_free(self);
}

gboolean rh_engine_is_running(const RhEngine *self) {
    return self != NULL && self->running;
}

guint64 rh_engine_call(RhEngine *self, const char *method,
                       const JsonNode *params, RhEngineResponseFunc callback,
                       gpointer user_data, GError **error) {
    g_return_val_if_fail(self != NULL, 0);
    g_return_val_if_fail(method != NULL, 0);
    if (!self->running || self->process == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Engine is not running");
        return 0;
    }
    guint64 id = self->next_id++;
    JsonBuilder *builder = json_builder_new();
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "jsonrpc");
    json_builder_add_string_value(builder, "2.0");
    json_builder_set_member_name(builder, "id");
    json_builder_add_int_value(builder, (gint64)id);
    json_builder_set_member_name(builder, "method");
    json_builder_add_string_value(builder, method);
    if (params != NULL) {
        json_builder_set_member_name(builder, "params");
        json_builder_add_value(builder, json_node_copy((JsonNode *)params));
    }
    json_builder_end_object(builder);
    JsonNode *root = json_builder_get_root(builder);
    g_object_unref(builder);
    JsonGenerator *generator = json_generator_new();
    json_generator_set_root(generator, root);
    gchar *data = json_generator_to_data(generator, NULL);
    json_node_free(root);
    g_object_unref(generator);
    if (data == NULL) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Cannot serialize request");
        return 0;
    }
    GString *line = g_string_new(data);
    g_string_append_c(line, '\n');
    g_free(data);
    GOutputStream *stdin_pipe = g_subprocess_get_stdin_pipe(self->process);
    gsize bytes_written = 0;
    gboolean ok = g_output_stream_write_all(
        stdin_pipe, line->str, line->len, &bytes_written, NULL, error);
    g_string_free(line, TRUE);
    if (!ok) {
        return 0;
    }
    PendingCall *pending = g_new0(PendingCall, 1);
    pending->callback = callback;
    pending->user_data = user_data;
    g_hash_table_insert(self->pending, GUINT_TO_POINTER((guint)id), pending);
    return id;
}
