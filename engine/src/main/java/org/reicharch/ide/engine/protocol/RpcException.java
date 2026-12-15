/*
 * reichide engine — checked exception carrying an RpcError.
 *
 * Request handlers throw RpcException for expected application failures
 * (invalid params, busy build, Gradle failure). Dispatcher converts it to a
 * JSON-RPC error response; unexpected Throwable becomes INTERNAL_ERROR.
 */
package org.reicharch.ide.engine.protocol;

/** Error thrown by a request handler with a stable JSON-RPC code. */
public final class RpcException extends Exception {
    private static final long serialVersionUID = 1L;
    private final int code;
    private final String detail;

    public RpcException(int code, String message) {
        this(code, message, null);
    }

    public RpcException(int code, String message, String detail) {
        super(message);
        this.code = code;
        this.detail = detail;
    }

    public int code() {
        return code;
    }

    public String detail() {
        return detail;
    }

    public RpcError toError() {
        return new RpcError(code, getMessage());
    }

    public static RpcException invalidParams(String message) {
        return new RpcException(RpcError.INVALID_PARAMS, message);
    }

    public static RpcException serverError(String message) {
        return new RpcException(RpcError.SERVER_ERROR, message);
    }
}
