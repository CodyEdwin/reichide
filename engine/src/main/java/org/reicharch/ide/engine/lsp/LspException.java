/*
 * reichide engine — LSP error/exception model.
 *
 * Responsibility: JSON-RPC 2.0 error codes shared by Language Server
 * Protocol connections, plus a checked exception for server/protocol
 * failures with optional data payload.
 */
package org.reicharch.ide.engine.lsp;

/** Error reported by an LSP server or the transport. */
public final class LspException extends Exception {
    private static final long serialVersionUID = 1L;

    public static final int PARSE_ERROR = -32700;
    public static final int INVALID_REQUEST = -32600;
    public static final int METHOD_NOT_FOUND = -32601;
    public static final int INVALID_PARAMS = -32602;
    public static final int INTERNAL_ERROR = -32603;
    public static final int SERVER_NOT_INITIALIZED = -32002;
    public static final int REQUEST_CANCELLED = -32800;
    public static final int CONTENT_MODIFIED = -32801;
    public static final int REQUEST_FAILED = -32803;
    public static final int SERVER_CANCELLED = -32802;

    private final int code;
    private final transient Object data;

    public LspException(int code, String message) {
        this(code, message, null);
    }

    public LspException(int code, String message, Object data) {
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
