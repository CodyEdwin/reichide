/*
 * reichide/ui/debug_panel.h — JDWP debugger bottom panel.
 */
#ifndef REICHIDE_UI_DEBUG_PANEL_H
#define REICHIDE_UI_DEBUG_PANEL_H

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef struct _RhDebugPanel RhDebugPanel;

typedef void (*RhDebugCommandFunc)(const char *command, gpointer user_data);
typedef void (*RhDebugEvalFunc)(const char *expression, int frame,
                                gpointer user_data);
typedef void (*RhDebugFrameFunc)(int frame, gpointer user_data);
typedef void (*RhDebugBreakpointFunc)(long id, gpointer user_data);

RhDebugPanel *rh_debug_panel_new(RhDebugCommandFunc command_cb,
                                 RhDebugEvalFunc eval_cb,
                                 RhDebugFrameFunc frame_cb,
                                 RhDebugBreakpointFunc remove_bp_cb,
                                 gpointer user_data);
void rh_debug_panel_free(RhDebugPanel *self);
GtkWidget *rh_debug_panel_get_widget(RhDebugPanel *self);
void rh_debug_panel_set_status(RhDebugPanel *self, const char *text);
void rh_debug_panel_append_output(RhDebugPanel *self, const char *line);
void rh_debug_panel_set_suspended(RhDebugPanel *self, const char *summary,
                                  JsonNode *stack, JsonNode *variables);
void rh_debug_panel_set_variables(RhDebugPanel *self, JsonNode *variables);
void rh_debug_panel_set_breakpoints(RhDebugPanel *self, JsonNode *breakpoints);
void rh_debug_panel_set_evaluation(RhDebugPanel *self, const char *text);
void rh_debug_panel_clear_session(RhDebugPanel *self, const char *status);

#endif /* REICHIDE_UI_DEBUG_PANEL_H */
