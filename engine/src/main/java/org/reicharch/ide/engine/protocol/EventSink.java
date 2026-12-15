/*
 * reichide engine — output sink for responses and events.
 *
 * Responsibility: abstract the transport so Dispatcher/tests do not depend on
 * stdout. Implementations must be thread-safe; calls can come from RPC worker
 * threads and Gradle build threads concurrently.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

/** Destination for JSON-RPC responses and server-initiated events. */
public interface EventSink {
    /** Send a successful response for request @id. */
    void result(JsonElement id, JsonElement result);

    /** Send a JSON-RPC error response for request @id. */
    void error(JsonElement id, RpcError error);

    /** Send a server event (no id). @data must be a JSON object. */
    void event(String name, JsonObject data);
}
