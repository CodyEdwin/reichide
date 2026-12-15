/*
 * reichide engine — JSON-RPC error model.
 *
 * Responsibility: stable error codes and the RpcException thrown by request
 * handlers. Codes follow JSON-RPC 2.0 for protocol errors and reserve -32000
 * and below for application errors (see docs/PROTOCOL.md).
 */
package org.reicharch.ide.engine.protocol;

/** Immutable JSON-RPC error payload. */
public final class RpcError {
    public static final int PARSE_ERROR = -32700;
    public static final int INVALID_REQUEST = -32600;
    public static final int METHOD_NOT_FOUND = -32601;
    public static final int INVALID_PARAMS = -32602;
    public static final int INTERNAL_ERROR = -32603;
    public static final int SERVER_ERROR = -32000;
    public static final int BUSY = -32001;
    public static final int CANCELLED = -32002;

    private final int code;
    private final String message;

    public RpcError(int code, String message) {
        this.code = code;
        this.message = message == null ? "" : message;
    }

    public int code() {
        return code;
    }

    public String message() {
        return message;
    }
}
