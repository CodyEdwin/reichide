/*
 * reichide/engine/engine.h — client for the headless Java engine process.
 *
 * Responsibility: spawn `reichide-engine` (Java), exchange newline-delimited
 * JSON-RPC messages over its stdin/stdout, and surface responses/events on the
 * GTK main loop. No caller ever blocks on the engine: GIOChannel watches the
 * child's stdout, so all callbacks run on the main thread.
 *
 * Lifetime: one RhEngine belongs to the application window and is started
 * lazily. Callbacks are only invoked while the engine is alive; pending
 * callbacks are dropped on rh_engine_free() without being called.
 */
#ifndef REICHIDE_ENGINE_ENGINE_H
#define REICHIDE_ENGINE_ENGINE_H

#include <glib.h>
#include <json-glib/json-glib.h>

typedef struct _RhEngine RhEngine;

/* Response callback: @ok TRUE means @result is non-NULL; FALSE means
 * @error_message is non-NULL. @result is borrowed and valid only during the
 * callback. */
typedef void (*RhEngineResponseFunc)(RhEngine *engine, gboolean ok,
                                     JsonNode *result,
                                     const char *error_message,
                                     gpointer user_data);

/* Event callback for server events (`{"event":...,"data":{...}}`). @data is
 * borrowed and valid only during the callback. */
typedef void (*RhEngineEventFunc)(RhEngine *engine, const char *event,
                                  JsonNode *data, gpointer user_data);

/* Create a client bound to @event_cb (may be NULL). @event_user_data is passed
 * through unchanged. Does not spawn the child yet. */
RhEngine *rh_engine_new(RhEngineEventFunc event_cb, gpointer event_user_data);
void rh_engine_free(RhEngine *self);

/* Spawn the Java engine. Returns FALSE and fills @error on failure (missing
 * java binary, spawn error). Safe to call only once per engine object. */
gboolean rh_engine_start(RhEngine *self, GError **error);

/* Terminate the child (if running) and drop pending callbacks. Idempotent. */
void rh_engine_stop(RhEngine *self);

gboolean rh_engine_is_running(const RhEngine *self);

/* Send an async request. @params is an optional JSON object node (not
 * consumed). Returns the request id (>0) or 0 on write failure (with @error).
 * If the engine is not running, returns 0 and sets G_IO_ERROR_FAILED. */
guint64 rh_engine_call(RhEngine *self, const char *method,
                       const JsonNode *params, RhEngineResponseFunc callback,
                       gpointer user_data, GError **error);

/* Path/command resolution exposed for tests and diagnostics: returns the
 * classpath used for the child. Caller frees. */
char *rh_engine_default_classpath(void);
char *rh_engine_find_java(void);

#endif /* REICHIDE_ENGINE_ENGINE_H */
