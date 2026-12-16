/*
 * reichide/tests/test_pty.c — integration tests for core/pty.c.
 */
#include "reichide/core/pty.h"

#include "rh_test.h"

#include <errno.h>
#include <string.h>
#include <sys/wait.h>

static gboolean read_until(RhPty *pty, GString *out, const char *needle,
                           int timeout_ms) {
    char buffer[256];
    gint64 deadline = g_get_monotonic_time() + timeout_ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        gssize n = rh_pty_read(pty, buffer, sizeof(buffer));
        if (n > 0) {
            g_string_append_len(out, buffer, n);
            if (strstr(out->str, needle) != NULL) {
                return TRUE;
            }
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
                             errno == EINTR)) {
            g_usleep(10000);
        } else if (n == 0 || (n < 0 && errno == EIO)) {
            g_usleep(10000);
        } else {
            return FALSE;
        }
    }
    return FALSE;
}

static void test_echo_and_exit_status(void) {
    const char *argv[] = {
        "/bin/sh", "-c",
        "printf 'READY\\n'; read line; printf 'GOT:%s\\n' \"$line\"; exit 7",
        NULL,
    };
    GError *error = NULL;
    RhPty *pty = rh_pty_spawn(argv, "/tmp", 24, 80, &error);
    RH_CHECK(pty != NULL);
    RH_CHECK(error == NULL);
    RH_CHECK(rh_pty_get_fd(pty) >= 0);
    RH_CHECK(rh_pty_get_pid(pty) > 0);

    GString *out = g_string_new(NULL);
    RH_CHECK(read_until(pty, out, "READY", 3000));
    RH_CHECK(rh_pty_write(pty, "hello\n", 6, &error));
    RH_CHECK(read_until(pty, out, "GOT:hello", 3000));
    g_string_free(out, TRUE);

    int status = 0;
    gboolean exited = FALSE;
    for (int i = 0; i < 300; i++) {
        int polled = rh_pty_poll(pty, &status);
        RH_CHECK(polled >= 0);
        if (polled == 1) {
            exited = TRUE;
            break;
        }
        g_usleep(10000);
    }
    RH_CHECK(exited);
    RH_CHECK(WIFEXITED(status));
    RH_CHECK_INT_EQ(WEXITSTATUS(status), 7);
    RH_CHECK_INT_EQ(rh_pty_poll(pty, &status), -1);
    rh_pty_close(pty);
}

static void test_resize_and_initial_size(void) {
    const char *argv[] = {"/bin/sh", "-c", "stty size; sleep 0.2", NULL};
    GError *error = NULL;
    RhPty *pty = rh_pty_spawn(argv, NULL, 31, 104, &error);
    RH_CHECK(pty != NULL);
    RH_CHECK(error == NULL);
    GString *out = g_string_new(NULL);
    RH_CHECK(read_until(pty, out, "31 104", 3000));
    RH_CHECK(rh_pty_resize(pty, 40, 120, &error));
    RH_CHECK(error == NULL);
    g_string_free(out, TRUE);
    rh_pty_close(pty);

    RH_CHECK(!rh_pty_resize(NULL, 24, 80, &error));
    RH_CHECK(error != NULL);
    g_clear_error(&error);
    error = NULL;
    const char *empty[] = {NULL};
    RH_CHECK(rh_pty_spawn(empty, NULL, 24, 80, &error) == NULL);
    RH_CHECK(error != NULL);
    g_clear_error(&error);
}

RH_TEST_MAIN("pty", {
    RH_RUN(test_echo_and_exit_status);
    RH_RUN(test_resize_and_initial_size);
})
