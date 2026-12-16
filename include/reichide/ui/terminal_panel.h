/*
 * reichide/ui/terminal_panel.h — embedded PTY terminal panel.
 *
 * Responsibility: a lazily started interactive shell rendered with libvterm
 * (colors, bold/italic/underline/reverse, alternate screen, scrollback),
 * keyboard encoding, resize propagation and child-exit reporting. The panel
 * owns the shell child and terminal emulator; no code runs until
 * rh_terminal_panel_start() is called.
 *
 * Ownership: rh_terminal_panel_new() returns an owned panel; free with
 * rh_terminal_panel_free(). The widget returned by get_widget is owned by the
 * panel's root widget tree; the panel must be freed after its window is
 * destroyed (or the widget destroyed first).
 */
#ifndef REICHIDE_UI_TERMINAL_PANEL_H
#define REICHIDE_UI_TERMINAL_PANEL_H

#include <gtk/gtk.h>

#include "reichide/core/settings.h"

typedef struct _RhTerminalPanel RhTerminalPanel;
typedef void (*RhTerminalPanelFocusFunc)(gboolean focused, gpointer user_data);

RhTerminalPanel *rh_terminal_panel_new(const RhSettings *settings);
/* Optional focus notification (used by the app to suppress conflicting
 * global accelerators while the terminal owns the keyboard). */
void rh_terminal_panel_set_focus_callback(RhTerminalPanel *self,
                                          RhTerminalPanelFocusFunc callback,
                                          gpointer user_data);
GtkWidget *rh_terminal_panel_get_widget(RhTerminalPanel *self);

/* Set the working directory for the next shell start/restart. Ignored when
 * @cwd is NULL/empty or not a directory. */
void rh_terminal_panel_set_cwd(RhTerminalPanel *self, const char *cwd);

/* Start the shell if it is not already running. */
void rh_terminal_panel_start(RhTerminalPanel *self);
/* Close any current shell and start a fresh one in the stored cwd. */
void rh_terminal_panel_restart(RhTerminalPanel *self);
void rh_terminal_panel_focus(RhTerminalPanel *self);
gboolean rh_terminal_panel_is_running(const RhTerminalPanel *self);
void rh_terminal_panel_free(RhTerminalPanel *self);

#endif /* REICHIDE_UI_TERMINAL_PANEL_H */
