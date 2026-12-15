/*
 * reichide engine — JSON-RPC 2.0 line codec.
 *
 * Wire format (one JSON object per line, UTF-8):
 *   request   {"id":N,"method":"name","params":{...}}
 *   response  {"id":N,"result":{...}} or {"id":N,"error":{"code":C,"message":"..."}}
 *   event     {"event":"name","data":{...}}
 *
 * Responsibility: build and validate these envelopes. Transport framing (lines
 * on stdin/stdout) lives in EngineMain/StdioEventSink so the codec stays pure
 * and unit-testable.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;
import com.google.gson.JsonPrimitive;

import org.reicharch.ide.engine.util.Json;

/** Pure JSON-RPC envelope encoder/decoder. */
public final class JsonRpcCodec {
    private JsonRpcCodec() {
    }

    /** Parse @line into a JsonObject, or throw a PARSE_ERROR RpcException. */
    public static JsonObject parseObject(String line) throws RpcException {
        try {
            JsonElement element = Json.parse(line);
            if (element == null || !element.isJsonObject()) {
                throw new RpcException(RpcError.INVALID_REQUEST,
                        "JSON-RPC message must be an object");
            }
            return element.getAsJsonObject();
        } catch (JsonParseException e) {
            throw new RpcException(RpcError.PARSE_ERROR,
                    "Invalid JSON: " + e.getMessage());
        }
    }

    /**
     * Validate a request object. Notifications (no id) are rejected: this
     * engine protocol is request/response plus server events only.
     */
    public static RpcRequest decodeRequest(JsonObject object) throws RpcException {
        if (object == null) {
            throw new RpcException(RpcError.INVALID_REQUEST, "Missing request");
        }
        JsonElement id = object.get("id");
        if (id == null || id.isJsonNull() || !id.isJsonPrimitive()) {
            throw new RpcException(RpcError.INVALID_REQUEST,
                    "Request must have a primitive id");
        }
        JsonPrimitive primitive = id.getAsJsonPrimitive();
        if (!primitive.isNumber() && !primitive.isString()) {
            throw new RpcException(RpcError.INVALID_REQUEST,
                    "Request id must be a number or string");
        }
        JsonElement methodElement = object.get("method");
        if (methodElement == null || !methodElement.isJsonPrimitive()
                || !methodElement.getAsJsonPrimitive().isString()) {
            throw new RpcException(RpcError.INVALID_REQUEST,
                    "Request must have a string method");
        }
        JsonObject params = Json.object();
        JsonElement paramsElement = object.get("params");
        if (paramsElement != null && !paramsElement.isJsonNull()) {
            if (!paramsElement.isJsonObject()) {
                throw new RpcException(RpcError.INVALID_PARAMS,
                        "Request params must be an object");
            }
            params = paramsElement.getAsJsonObject();
        }
        return new RpcRequest(id, methodElement.getAsString(), params);
    }

    public static JsonObject encodeResult(JsonElement id, JsonElement result) {
        JsonObject envelope = new JsonObject();
        envelope.addProperty("jsonrpc", "2.0");
        envelope.add("id", id == null ? com.google.gson.JsonNull.INSTANCE : id);
        envelope.add("result", result == null ? com.google.gson.JsonNull.INSTANCE : result);
        return envelope;
    }

    public static JsonObject encodeError(JsonElement id, int code, String message) {
        JsonObject error = new JsonObject();
        error.addProperty("code", code);
        error.addProperty("message", message == null ? "" : message);
        JsonObject envelope = new JsonObject();
        envelope.addProperty("jsonrpc", "2.0");
        envelope.add("id", id == null ? com.google.gson.JsonNull.INSTANCE : id);
        envelope.add("error", error);
        return envelope;
    }

    public static JsonObject encodeEvent(String name, JsonObject data) {
        JsonObject envelope = new JsonObject();
        envelope.addProperty("jsonrpc", "2.0");
        envelope.addProperty("event", name);
        envelope.add("data", data == null ? new JsonObject() : data);
        return envelope;
    }
}
