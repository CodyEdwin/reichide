/*
 * reichide/core/pty.h — POSIX pseudo-terminal process wrapper.
 *
 * Responsibility: spawn a child attached to a new PTY with an initial window
 * size, expose non-blocking master reads, queued writes, window-size changes
 * and non-blocking child-exit polling. This is the process/transport layer;
 * terminal emulation lives in ui/terminal_panel (libvterm).
 *
 * Ownership: RhPty owns the master fd and tracks the child pid until reaped
 * by rh_pty_poll(). Call rh_pty_close() to close the fd and send SIGHUP to a
 * still-running child; callers must reap exited children (rh_pty_poll) before
 * closing to avoid zombies. Threading: single-threaded use.
 */
#ifndef REICHIDE_CORE_PTY_H
#define REICHIDE_CORE_PTY_H

#include <glib.h>
#include <sys/types.h>

typedef struct _RhPty RhPty;

/* Spawn @argv (NULL-terminated, argv[0] required) in @cwd (optional; empty
 * inherits the parent's cwd) with @rows x @cols window size. Returns NULL and
 * fills @error on validation/fork failure. Child exec failure exits 127. */
RhPty *rh_pty_spawn(const char *const *argv, const char *cwd, int rows,
                    int cols, GError **error);

int rh_pty_get_fd(const RhPty *self);
pid_t rh_pty_get_pid(const RhPty *self);

/* Non-blocking master read: returns >0 bytes, 0 on EOF, -1 on error/EAGAIN
 * (inspect errno). */
gssize rh_pty_read(RhPty *self, void *buffer, gsize length);

/* Write all bytes, waiting for writability on EAGAIN. Returns FALSE + @error
 * on I/O failure. */
gboolean rh_pty_write(RhPty *self, const void *data, gsize length,
                      GError **error);

/* Set PTY window size (clamped to >=1) and notify the foreground process. */
gboolean rh_pty_resize(RhPty *self, int rows, int cols, GError **error);

/* Non-blocking child check: 1 = exited (status stored, child reaped),
 * 0 = still running, -1 = no child/wait failure. */
int rh_pty_poll(RhPty *self, int *status);

/* Close master fd and SIGHUP any still-unreaped child, then free @self. */
void rh_pty_close(RhPty *self);

#endif /* REICHIDE_CORE_PTY_H */
