/*
 * reichide engine — Agent Client Protocol JSON-RPC connection.
 *
 * Responsibility: own the ACP wire protocol on an InputStream/OutputStream
 * pair (newline-delimited JSON-RPC 2.0):
 *   - reader daemon thread parses lines and dispatches responses (completing
 *     pending futures), notifications (callback) and agent->client requests
 *     (handler with an asynchronous Responder; the handler may answer later
 *     from another thread, which is required for permission prompts while
 *     streaming updates must keep flowing)
 *   - synchronized writer sends requests/notifications/responses
 * Thread-safety: any thread may call request()/notify()/responder methods;
 * callbacks run on the reader thread or RPC worker thread and must be
 * thread-safe. Exactly one close() transition completes all pending futures
 * exceptionally and invokes closeHandler once.
 */
package org.reicharch.ide.engine.agent;

import com.google.gson.JsonElement;
import com.google.gson.JsonNull;
import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;

import org.reicharch.ide.engine.util.Json;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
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

/** JSON-RPC 2.0 over ACP newline framing. */
public final class AcpConnection {
    /** Handler for an agent->client request; answer via @responder. */
    @FunctionalInterface
    public interface ServerRequestHandler {
        void handle(String method, JsonElement id, JsonObject params,
                    Responder responder) throws Exception;
    }

    /** One-shot response handle for an agent->client request. */
    public interface Responder {
        void result(JsonElement result);

        void error(int code, String message);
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

    public AcpConnection(InputStream in, OutputStream out,
                         ServerRequestHandler requestHandler,
                         BiConsumer<String, JsonObject> notificationHandler,
                         Consumer<String> logConsumer, Runnable closeHandler) {
        this.in = in;
        this.out = out;
        this.requestHandler = requestHandler;
        this.notificationHandler = notificationHandler;
        this.logConsumer = logConsumer == null ? msg -> { } : logConsumer;
        this.closeHandler = closeHandler == null ? () -> { } : closeHandler;
        this.readerThread = new Thread(this::readLoop, "reichide-acp-reader");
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
                String line = AcpFraming.readLine(in);
                if (line == null) {
                    break;
                }
                if (line.trim().isEmpty()) {
                    continue;
                }
                handleLine(line);
            }
        } catch (IOException e) {
            if (!closed.get()) {
                log("ACP transport error: " + e.getMessage());
            }
        } catch (RuntimeException e) {
            if (!closed.get()) {
                log("ACP reader failure: " + e);
            }
        } finally {
            close();
        }
    }

    private void handleLine(String line) {
        JsonElement parsed;
        try {
            parsed = Json.parse(line);
        } catch (JsonParseException e) {
            log("ACP invalid JSON: " + e.getMessage());
            return;
        }
        if (parsed == null || !parsed.isJsonObject()) {
            return;
        }
        JsonObject message = parsed.getAsJsonObject();
        boolean hasMethod = message.has("method")
                && message.get("method").isJsonPrimitive();
        if (hasMethod) {
            String method = message.get("method").getAsString();
            JsonObject params = message.has("params")
                    && message.get("params").isJsonObject()
                    ? message.getAsJsonObject("params") : new JsonObject();
            if (message.has("id") && !message.get("id").isJsonNull()) {
                handleServerRequest(message.get("id"), method, params);
            } else {
                try {
                    notificationHandler.accept(method, params);
                } catch (RuntimeException e) {
                    log("ACP notification handler failed for " + method + ": " + e);
                }
            }
            return;
        }
        if (message.has("id")) {
            handleResponse(message);
        }
    }

    private void handleServerRequest(JsonElement id, String method,
                                     JsonObject params) {
        PeerResponder responder = new PeerResponder(id);
        if (requestHandler == null) {
            responder.error(AcpException.METHOD_NOT_FOUND,
                    "Client does not handle " + method);
            return;
        }
        try {
            requestHandler.handle(method, id, params, responder);
        } catch (AcpException e) {
            responder.error(e.code(), e.getMessage());
        } catch (Exception e) {
            responder.error(AcpException.INTERNAL_ERROR,
                    e.getMessage() == null ? e.getClass().getSimpleName()
                            : e.getMessage());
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
            int code = Json.intOr(error, "code", AcpException.INTERNAL_ERROR);
            String text = Json.stringOr(error, "message", "ACP error");
            JsonElement data = error.has("data") ? error.get("data") : null;
            future.completeExceptionally(new AcpException(code, text, data));
        } else {
            JsonElement result = message.has("result") ? message.get("result")
                    : JsonNull.INSTANCE;
            future.complete(result);
        }
    }

    private final class PeerResponder implements Responder {
        private final JsonElement id;
        private final AtomicBoolean answered = new AtomicBoolean(false);

        PeerResponder(JsonElement id) {
            this.id = id;
        }

        @Override
        public void result(JsonElement result) {
            if (!answered.compareAndSet(false, true)) {
                return;
            }
            JsonObject message = new JsonObject();
            message.addProperty("jsonrpc", "2.0");
            message.add("id", id);
            message.add("result", result == null ? JsonNull.INSTANCE : result);
            send(message);
        }

        @Override
        public void error(int code, String text) {
            if (!answered.compareAndSet(false, true)) {
                return;
            }
            JsonObject error = new JsonObject();
            error.addProperty("code", code);
            error.addProperty("message", text == null ? "" : text);
            JsonObject message = new JsonObject();
            message.addProperty("jsonrpc", "2.0");
            message.add("id", id);
            message.add("error", error);
            send(message);
        }
    }

    // ------------------------------------------------------------------
    // Writer

    private boolean send(JsonObject message) {
        if (closed.get()) {
            return false;
        }
        String json = Json.compact(message);
        synchronized (writeLock) {
            if (closed.get()) {
                return false;
            }
            try {
                AcpFraming.writeLine(out, json);
                return true;
            } catch (IOException e) {
                log("ACP write failed: " + e.getMessage());
                close();
                return false;
            }
        }
    }

    /** Send a request and return a future completed with the result value. */
    public CompletableFuture<JsonElement> request(String method, JsonObject params) {
        long id = nextId.getAndIncrement();
        CompletableFuture<JsonElement> future = new CompletableFuture<>();
        if (closed.get()) {
            future.completeExceptionally(new AcpException(
                    AcpException.REQUEST_CANCELLED, "ACP connection is closed"));
            return future;
        }
        pending.put(id, future);
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.addProperty("id", id);
        message.addProperty("method", method);
        message.add("params", params == null ? new JsonObject() : params);
        if (!send(message)) {
            pending.remove(id);
            future.completeExceptionally(new AcpException(
                    AcpException.REQUEST_CANCELLED, "ACP connection is closed"));
        }
        return future;
    }

    /** Blocking request with a timeout, throwing AcpException on failure. */
    public JsonElement requestBlocking(String method, JsonObject params,
                                       long timeoutMs) throws AcpException {
        try {
            return request(method, params).get(timeoutMs, TimeUnit.MILLISECONDS);
        } catch (TimeoutException e) {
            throw new AcpException(AcpException.REQUEST_FAILED,
                    "ACP request timed out: " + method);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new AcpException(AcpException.REQUEST_CANCELLED,
                    "Interrupted during ACP request: " + method);
        } catch (ExecutionException e) {
            Throwable cause = e.getCause();
            if (cause instanceof AcpException acp) {
                throw acp;
            }
            throw new AcpException(AcpException.INTERNAL_ERROR,
                    cause != null && cause.getMessage() != null
                            ? cause.getMessage()
                            : "ACP request failed: " + method);
        }
    }

    public void notify(String method, JsonObject params) throws AcpException {
        JsonObject message = new JsonObject();
        message.addProperty("jsonrpc", "2.0");
        message.addProperty("method", method);
        message.add("params", params == null ? new JsonObject() : params);
        if (!send(message)) {
            throw new AcpException(AcpException.REQUEST_CANCELLED,
                    "ACP connection is closed");
        }
    }

    // ------------------------------------------------------------------
    // Lifetime

    public void close() {
        if (!closed.compareAndSet(false, true)) {
            return;
        }
        AcpException failure = new AcpException(AcpException.REQUEST_CANCELLED,
                "ACP connection closed");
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
