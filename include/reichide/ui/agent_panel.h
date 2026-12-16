/*
 * reichide/ui/agent_panel.h — OpenCode ACP chat panel widget.
 *
 * Responsibility: render the agent conversation (user/assistant/thought
 * messages, tool-call cards, plans, permission prompts, model/mode selectors,
 * input box, cancel/new-chat buttons) and report user intents through narrow
 * callbacks. It knows nothing about JSON-RPC or process lifecycle: app.c owns
 * engine calls and feeds ACP session/update payloads in via
 * rh_agent_panel_handle_update().
 *
 * Threading/ownership: single-threaded GTK main loop. The panel owns its
 * widget tree but not the container it returns; the app destroys the window
 * (and thus widgets) and must call rh_agent_panel_free() afterwards. All
 * string/JSON arguments are borrowed for the duration of the call.
 */
#ifndef REICHIDE_UI_AGENT_PANEL_H
#define REICHIDE_UI_AGENT_PANEL_H

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef struct _RhAgentPanel RhAgentPanel;

typedef struct {
    /* User submitted a prompt; @attach_file reflects the checkbox state.
     * Ownership of @text stays with the caller. */
    void (*send)(const char *text, gboolean attach_file, gpointer user_data);
    /* User clicked Stop while a prompt was running. */
    void (*cancel)(gpointer user_data);
    /* User requested a fresh ACP session (New Chat). */
    void (*new_session)(gpointer user_data);
    /* User requested the saved-session picker (Sessions button). */
    void (*sessions)(gpointer user_data);
    /* User picked a new value for a select config option (model/mode/effort). */
    void (*config_changed)(const char *config_id, const char *value,
                           gpointer user_data);
    /* User answered a permission prompt; @option_id is NULL when
     * @cancelled is TRUE. */
    void (*permission)(const char *request_id, const char *option_id,
                       gboolean cancelled, gpointer user_data);
} RhAgentPanelCallbacks;

RhAgentPanel *rh_agent_panel_new(const RhAgentPanelCallbacks *callbacks,
                                 gpointer user_data);
void rh_agent_panel_free(RhAgentPanel *self);
GtkWidget *rh_agent_panel_get_widget(RhAgentPanel *self);

/* Reset the transcript, tool cards, permissions and session title. */
void rh_agent_panel_clear(RhAgentPanel *self);
/* While TRUE, user_message_chunk updates (replayed by ACP session/load) are
 * rendered as user bubbles; live prompts already show a local bubble so those
 * chunks are ignored unless explicitly in history replay mode. */
void rh_agent_panel_set_history_replay(RhAgentPanel *self, gboolean replaying);
/* Set the header session title (NULL/empty resets to "Agent"). */
void rh_agent_panel_set_session_title(RhAgentPanel *self, const char *title);
/* Update header connection status (e.g. "starting…", "ready", error). */
void rh_agent_panel_set_status(RhAgentPanel *self, const char *status,
                               gboolean ready);
/* Replace the config-option dropdowns from ACP configOptions array. */
void rh_agent_panel_set_config_options(RhAgentPanel *self, JsonNode *options);
/* Append a local user bubble; resets the streaming assistant target. */
void rh_agent_panel_add_user_message(RhAgentPanel *self, const char *text,
                                     gboolean attached_file);
/* Append a local system note (dim) or error line. */
void rh_agent_panel_add_note(RhAgentPanel *self, const char *text,
                             gboolean error);
/* Toggle input/cancel availability while a prompt turn is running. */
void rh_agent_panel_set_prompt_running(RhAgentPanel *self, gboolean running);
/* Show a permission card for an agent session/request_permission. */
void rh_agent_panel_show_permission(RhAgentPanel *self, const char *request_id,
                                    JsonObject *tool_call, JsonArray *options);
/* Consume an agent.prompt.finished payload (displays errors/cancellation). */
void rh_agent_panel_prompt_finished(RhAgentPanel *self, JsonObject *data);
/* Apply one raw ACP session/update object. */
void rh_agent_panel_handle_update(RhAgentPanel *self, JsonObject *update);

#endif /* REICHIDE_UI_AGENT_PANEL_H */
