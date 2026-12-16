/*
 * reichide engine — bidirectional LSP JSON-RPC 2.0 connection.
 *
 * Responsibility: own the wire protocol on an InputStream/OutputStream pair:
 *   - reader daemon thread parses Content-Length frames and dispatches
 *     responses (completing pending futures), notifications (callback) and
 *     server->client requests (handler callback, automatic response)
 *   - synchronized writer sends requests/notifications/responses with
 *     Content-Length framing
 * Thread-safety: any thread may call request()/notify(); callbacks run on the
 * reader thread and must be thread-safe. Exactly one close() transition
 * completes all pending futures exceptionally and invokes onClosed once.
 */
package org.reicharch.ide.engine.lsp;

import com.google.gson.JsonElement;
import com.google.gson.JsonNull;
import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;

import org.reicharch.ide.engine.util.Json;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Map;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;
import java.util.function.BiConsumer;
import java.util.function.Consumer;

/** JSON-RPC 2.0 over LSP base-protocol framing. */
public final class LspConnection {
    /** Handler for a server->client request; returns the result value. */
    @FunctionalInterface
    public interface ServerRequestHandler {
        JsonElement handle(String method, JsonObject params) throws Exception;
    }

    private final InputStream in;
    private final OutputStream out;
    private final ServerRequestHandler requestHandler;
    private final BiConsumer<String, JsonObject> notificationHandler;
    private final Consumer<String> logConsumer;
    private final Runnable closeHandler;
    private final Object writeLock = new Object();
    private final Map<Long, CompletableFuture<JsonElement>> pending =
            new ConcurrentHashMap<>();
    private final AtomicLong nextId = new AtomicLong(1);
    private final AtomicBoolean closed = new AtomicBoolean(false);
    private final Thread readerThread;

    public LspConnection(InputStream in, OutputStream out,
                         ServerRequestHandler requestHandler,
                         BiConsumer<String, JsonObject> notificationHandler,
                         Consumer<String> logConsumer, Runnable closeHandler) {
        this.in = in;
        this.out = out;
        this.requestHandler = requestHandler;
        this.notificationHandler = notificationHandler;
        this.logConsumer = logConsumer == null ? msg -> { } : logConsumer;
        this.closeHandler = closeHandler == null ? () -> { } : closeHandler;
        this.readerThread = new Thread(this::readLoop, "reichide-lsp-reader");
        this.readerThread.setDaemon(true);
    }

    public void start() {
        readerThread.start();
    }

    public boolean isClosed() {
        return closed.get();
    }

    private void log(String message) {
        logConsumer.accept(message);
    }

    // ------------------------------------------------------------------
    // Reader

    private void readLoop() {
        try {
            while (!closed.get()) {
                byte[] frame = LspFraming.readMessage(in);
                if (frame == null) {
                    break;
                }
                handleMessage(frame);
            }
        } catch (IOException e) {
            if (!closed.get()) {
                log("LSP transport error: " + e.getMessage());
            }
        } catch (RuntimeException e) {
            if (!closed.get()) {
                log("LSP reader failure: " + e);
            }
        } finally {
            close();
        }
    }

    private void handleMessage(byte[] frame) {
        JsonElement parsed;
        try {
            parsed = Json.parse(new String(frame, StandardCharsets.UTF_8));
        } catch (JsonParseException e) {
            log("LSP invalid JSON: " + e.getMessage());
            return;
        }
        if (parsed == null || !parsed.isJsonObject()) {
            return;
        }
        JsonObject message = parsed.getAsJsonObject();
        boolean hasMethod = message.has("method") && message.get("method").isJsonPrimitive();
        if (hasMethod) {
            String method = message.get("method").getAsString();
            JsonObject params = message.has("params") && message.get("params").isJsonObject()
                    ? message.getAsJsonObject("params") : new JsonObject();
            if (message.has("id") && !message.get("id").isJsonNull()) {
                handleServerRequest(message.get("id"), method, params);
            } else {
                try {
                    notificationHandler.accept(method, params);
                } catch (RuntimeException e) {
                    log("LSP notification handler failed for " + method + ": " + e);
                }
            }
            return;
        }
        if (message.has("id")) {
            handleResponse(message);
        }
    }

    private void handleServerRequest(JsonElement id, String method, JsonObject params) {
        try {
            JsonElement result = requestHandler.handle(method, params);
            respond(id, result == null ? JsonNull.INSTANCE : result);
        } catch (LspException e) {
            respondError(id, e.code(), e.getMessage());
        } catch (Exception e) {
            respondError(id, LspException.INTERNAL_ERROR,
                    e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
        }
    }

    private void handleResponse(JsonObject message) {
        JsonElement idElement = message.get("id");
        if (idElement == null || !idElement.isJsonPrimitive()) {
            return;
        }
        long id;
        try {
            id = idElement.getAsLong();
        } catch (RuntimeException e) {
            return;
        }
        CompletableFuture<JsonElement> future = pending.remove(id);
        if (future == null) {
            return;
        }
        if (message.has("error") && message.get("error").isJsonObject()) {
            JsonObject error = message.getAsJsonObject("error");
            int code = Json.intOr(error, "code", LspException.INTERNAL_ERROR);
            String text = Json.stringOr(error, "message", "LSP error");
            JsonElement data = error.has("data") ? error.get("data") : null;
            future.completeExceptionally(new LspException(code, text, data));
        } else {
            JsonElement result = message.has("result") ? message.get("result") : JsonNull.INSTANCE;
            future.complete(result);
        }
    }

    // ------------------------------------------------------------------
    // Writer

    private boolean send(JsonObject message) {
        if (closed.get()) {
            return false;
        }
        byte[] body = Json.compact(message).getBytes(StandardCharsets.UTF_8);
        synchronized (writeLock) {
            if (closed.get()) {
                return false;
            }
            try {
                LspFraming.writeMessage(out, body);
                return true;
            } catch (IOException e) {
                log("LSP write failed: " + e.getMessage());
                close();
                return false;
            }
        }
    }

    /** Handle for a sent request that can be cancelled by protocol id. */
    public static final class RequestHandle {
        public final long id;
        public final CompletableFuture<JsonElement> future;

        RequestHandle(long id, CompletableFuture<JsonElement> future) {
            this.id = id;
            this.future = future;
        }
    }

    /** Send a request and return its protocol id plus completion future. */
    public RequestHandle sendRequest(String method, JsonObject params) {
        long id = nextId.getAndIncrement();
        CompletableFuture<JsonElement> future = new CompletableFuture<>();
        if (closed.get()) {
            future.completeExceptionally(new LspException(
                    LspException.SERVER_CANCELLED, "LSP connection is closed"));
            return new RequestHandle(id, future);
        }
        pending.put(id, future);
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.addProperty("id", id);
        message.addProperty("method", method);
        message.add("params", params == null ? new JsonObject() : params);
        if (!send(message)) {
            pending.remove(id);
            future.completeExceptionally(new LspException(
                    LspException.SERVER_CANCELLED, "LSP connection is closed"));
        }
        return new RequestHandle(id, future);
    }

    /** Send a request and return a future completed with the result value. */
    public CompletableFuture<JsonElement> request(String method, JsonObject params) {
        return sendRequest(method, params).future;
    }

    /**
     * Cancel an in-flight request: notify the server with `$/cancelRequest`
     * and fail the local future immediately with REQUEST_CANCELLED so callers
     * never wait for a server that ignores cancellation. Late responses for
     * the removed pending entry are ignored on the reader thread.
     */
    public void cancel(long id) {
        CompletableFuture<JsonElement> future = pending.remove(id);
        JsonObject params = new JsonObject();
        params.addProperty("id", id);
        try {
            notify("$/cancelRequest", params);
        } catch (LspException ignored) {
            // transport already closed; pending futures were completed by close()
        }
        if (future != null) {
            future.completeExceptionally(new LspException(
                    LspException.REQUEST_CANCELLED, "LSP request cancelled"));
        }
    }

    /** Blocking request with a timeout, throwing LspException on failure. */
    public JsonElement requestBlocking(String method, JsonObject params,
                                       long timeoutMs) throws LspException {
        try {
            return request(method, params).get(timeoutMs, TimeUnit.MILLISECONDS);
        } catch (TimeoutException e) {
            throw new LspException(LspException.REQUEST_FAILED,
                    "LSP request timed out: " + method);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new LspException(LspException.REQUEST_CANCELLED,
                    "Interrupted during LSP request: " + method);
        } catch (ExecutionException e) {
            Throwable cause = e.getCause();
            if (cause instanceof LspException lsp) {
                throw lsp;
            }
            throw new LspException(LspException.INTERNAL_ERROR,
                    cause != null && cause.getMessage() != null ? cause.getMessage()
                            : "LSP request failed: " + method);
        }
    }

    public void notify(String method, JsonObject params) throws LspException {
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.addProperty("method", method);
        message.add("params", params == null ? new JsonObject() : params);
        if (!send(message)) {
            throw new LspException(LspException.SERVER_CANCELLED,
                    "LSP connection is closed");
        }
    }

    public void respond(JsonElement id, JsonElement result) {
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.add("id", id);
        message.add("result", result == null ? JsonNull.INSTANCE : result);
        send(message);
    }

    public void respondError(JsonElement id, int code, String text) {
        JsonObject error = new JsonObject();
        error.addProperty("code", code);
        error.addProperty("message", text == null ? "" : text);
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.add("id", id);
        message.add("error", error);
        send(message);
    }

    // ------------------------------------------------------------------
    // Lifetime

    public void close() {
        if (!closed.compareAndSet(false, true)) {
            return;
        }
        LspException failure = new LspException(LspException.SERVER_CANCELLED,
                "LSP connection closed");
        for (Map.Entry<Long, CompletableFuture<JsonElement>> entry : pending.entrySet()) {
            entry.getValue().completeExceptionally(failure);
        }
        pending.clear();
        try {
            closeHandler.run();
        } catch (RuntimeException ignored) {
            // close callbacks must never break cleanup
        }
    }
}
