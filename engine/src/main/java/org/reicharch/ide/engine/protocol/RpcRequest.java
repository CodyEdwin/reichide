/*
 * reichide engine — parsed request envelope.
 *
 * Responsibility: validate and carry one JSON-RPC request. All protocol
 * shape validation happens in JsonRpcCodec; handlers only see a method name,
 * an object of params (never null) and the original id for correlation.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

/** One decoded request: id + method + params object. */
public record RpcRequest(JsonElement id, String method, JsonObject params) {
}
