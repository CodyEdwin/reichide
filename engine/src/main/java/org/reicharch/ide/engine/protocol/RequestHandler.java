/*
 * reichide engine — functional contract for request handlers.
 *
 * Responsibility: one handler per RPC method name. A handler runs on a
 * dispatcher worker thread and must be thread-safe with respect to other
 * requests. Return a JSON value as the result, or throw RpcException for a
 * structured error.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

/** Handles one JSON-RPC method. */
@FunctionalInterface
public interface RequestHandler {
    JsonElement handle(JsonObject params) throws Exception;
}
