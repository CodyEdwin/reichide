/*
 * reichide engine — Agent Client Protocol (ACP) error model.
 *
 * Responsibility: JSON-RPC 2.0 error codes and a checked exception for
 * ACP transport/agent failures with an optional data payload. Kept separate
 * from LSP exceptions because ACP has its own request lifecycle and callers.
 */
package org.reicharch.ide.engine.agent;

/** Error reported by the ACP agent or the transport. */
public final class AcpException extends Exception {
    private static final long serialVersionUID = 1L;

    public static final int PARSE_ERROR = -32700;
    public static final int INVALID_REQUEST = -32600;
    public static final int METHOD_NOT_FOUND = -32601;
    public static final int INVALID_PARAMS = -32602;
    public static final int INTERNAL_ERROR = -32603;
    public static final int REQUEST_FAILED = -32000;
    public static final int REQUEST_CANCELLED = -32001;

    private final int code;
    private final transient Object data;

    public AcpException(int code, String message) {
        this(code, message, null);
    }

    public AcpException(int code, String message, Object data) {
        super(message);
        this.code = code;
        this.data = data;
    }

    public int code() {
        return code;
    }

    public Object data() {
        return data;
    }
}
