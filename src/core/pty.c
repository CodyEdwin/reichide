/*
 * reichide/core/pty.c — forkpty child process and non-blocking master I/O.
 */
#include "reichide/core/pty.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

struct _RhPty {
    int fd;
    pid_t pid;
};

static void pty_error_errno(GError **error, const char *what) {
    int saved = errno;
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                "%s: %s", what, g_strerror(saved));
}

RhPty *rh_pty_spawn(const char *const *argv, const char *cwd, int rows,
                    int cols, GError **error) {
    if (argv == NULL || argv[0] == NULL || argv[0][0] == '\0') {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                    "Terminal command is required");
        return NULL;
    }
    if (rows < 1) {
        rows = 1;
    }
    if (cols < 1) {
        cols = 1;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        pty_error_errno(error, "Cannot start terminal");
        return NULL;
    }
    if (pid == 0) {
        if (cwd != NULL && cwd[0] != '\0' && chdir(cwd) != 0) {
            _exit(126);
        }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(master, F_SETFL, flags | O_NONBLOCK);
    }
    int fd_flags = fcntl(master, F_GETFD, 0);
    if (fd_flags >= 0) {
        fcntl(master, F_SETFD, fd_flags | FD_CLOEXEC);
    }
    RhPty *self = g_new0(RhPty, 1);
    self->fd = master;
    self->pid = pid;
    return self;
}

int rh_pty_get_fd(const RhPty *self) {
    return self != NULL ? self->fd : -1;
}

pid_t rh_pty_get_pid(const RhPty *self) {
    return self != NULL ? self->pid : (pid_t)-1;
}

gssize rh_pty_read(RhPty *self, void *buffer, gsize length) {
    if (self == NULL || self->fd < 0 || buffer == NULL || length == 0) {
        return -1;
    }
    ssize_t result;
    do {
        result = read(self->fd, buffer, length);
    } while (result < 0 && errno == EINTR);
    return (gssize)result;
}

gboolean rh_pty_write(RhPty *self, const void *data, gsize length,
                      GError **error) {
    if (self == NULL || self->fd < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED,
                    "Terminal is not running");
        return FALSE;
    }
    const char *cursor = data;
    gsize remaining = length;
    while (remaining > 0) {
        ssize_t written = write(self->fd, cursor, remaining);
        if (written > 0) {
            cursor += written;
            remaining -= (gsize)written;
            continue;
        }
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = {.fd = self->fd, .events = POLLOUT};
            int polled = poll(&pfd, 1, 1000);
            if (polled > 0) {
                continue;
            }
            if (polled < 0 && errno == EINTR) {
                continue;
            }
            errno = ETIMEDOUT;
        }
        pty_error_errno(error, "Cannot write to terminal");
        return FALSE;
    }
    return TRUE;
}

gboolean rh_pty_resize(RhPty *self, int rows, int cols, GError **error) {
    if (self == NULL || self->fd < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED,
                    "Terminal is not running");
        return FALSE;
    }
    if (rows < 1) {
        rows = 1;
    }
    if (cols < 1) {
        cols = 1;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    if (ioctl(self->fd, TIOCSWINSZ, &ws) != 0) {
        pty_error_errno(error, "Cannot resize terminal");
        return FALSE;
    }
    return TRUE;
}

int rh_pty_poll(RhPty *self, int *status) {
    if (self == NULL || self->pid <= 0) {
        return -1;
    }
    int local_status = 0;
    pid_t result;
    do {
        result = waitpid(self->pid, &local_status, WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (result == 0) {
        return 0;
    }
    if (result == self->pid) {
        self->pid = -1;
        if (status != NULL) {
            *status = local_status;
        }
        return 1;
    }
    return -1;
}

void rh_pty_close(RhPty *self) {
    if (self == NULL) {
        return;
    }
    if (self->fd >= 0) {
        close(self->fd);
        self->fd = -1;
    }
    if (self->pid > 0) {
        kill(self->pid, SIGHUP);
        self->pid = -1;
    }
    g_free(self);
}
