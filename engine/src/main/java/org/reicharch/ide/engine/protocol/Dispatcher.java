/*
 * reichide engine — method router and request executor.
 *
 * Responsibility: map method names to handlers, run them off the stdin reader
 * thread so a blocking Gradle sync never prevents a `gradle.cancel`, and
 * always emit exactly one response (result or error) per request.
 *
 * Threading: handleLine() is called by the reader thread; each request is
 * submitted to a daemon cached thread pool. EventSink implementations are
 * responsible for serialising writes.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonPrimitive;

import org.reicharch.ide.engine.util.Json;

import java.io.PrintStream;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Routes decoded requests to registered handlers on worker threads. */
public final class Dispatcher {
    private final EventSink sink;
    private final PrintStream log;
    private final Map<String, RequestHandler> handlers = new ConcurrentHashMap<>();
    private final ExecutorService workers;
    private final AtomicBoolean closed = new AtomicBoolean(false);

    public Dispatcher(EventSink sink, PrintStream log) {
        this.sink = sink;
        this.log = log;
        this.workers = Executors.newCachedThreadPool(runnable -> {
            Thread thread = new Thread(runnable, "reichide-rpc-worker");
            thread.setDaemon(true);
            return thread;
        });
    }

    /** Register @handler for @method; replacing an existing method is a bug. */
    public void register(String method, RequestHandler handler) {
        if (handlers.putIfAbsent(method, handler) != null) {
            throw new IllegalStateException("duplicate RPC method: " + method);
        }
    }

    /**
     * Parse and dispatch one input line. Never throws for bad input; errors
     * become JSON-RPC error responses on the sink.
     */
    public void handleLine(String line) {
        if (line == null || line.trim().isEmpty() || closed.get()) {
            return;
        }
        JsonObject object;
        try {
            object = JsonRpcCodec.parseObject(line);
        } catch (RpcException e) {
            sink.error(null, e.toError());
            return;
        }
        final RpcRequest request;
        try {
            request = JsonRpcCodec.decodeRequest(object);
        } catch (RpcException e) {
            JsonElement id = object.has("id") ? object.get("id") : null;
            sink.error(id, e.toError());
            return;
        }
        workers.execute(() -> dispatch(request));
    }

    private void dispatch(RpcRequest request) {
        RequestHandler handler = handlers.get(request.method());
        if (handler == null) {
            sink.error(request.id(), new RpcError(RpcError.METHOD_NOT_FOUND,
                    "Unknown method: " + request.method()));
            return;
        }
        try {
            JsonElement result = handler.handle(request.params());
            sink.result(request.id(), result == null ? com.google.gson.JsonNull.INSTANCE : result);
        } catch (RpcException e) {
            sink.error(request.id(), e.toError());
        } catch (IllegalArgumentException e) {
            sink.error(request.id(), new RpcError(RpcError.INVALID_PARAMS,
                    e.getMessage() == null ? "Invalid parameters" : e.getMessage()));
        } catch (Throwable t) {
            if (log != null) {
                log.println("[engine] handler " + request.method() + " failed: " + t);
                t.printStackTrace(log);
            }
            sink.error(request.id(), new RpcError(RpcError.INTERNAL_ERROR,
                    t.getMessage() == null ? t.getClass().getSimpleName() : t.getMessage()));
        }
    }

    /** Submit a task on the dispatcher worker pool (used by long builds). */
    public void execute(Runnable task) {
        if (!closed.get()) {
            workers.execute(task);
        }
    }

    /** Emit a server event through the sink. */
    public void emit(String name, JsonObject data) {
        sink.event(name, data);
    }

    /** Stop accepting requests; let quick replies finish, then interrupt. */
    public void close() {
        if (closed.compareAndSet(false, true)) {
            workers.shutdown();
            try {
                if (!workers.awaitTermination(1, TimeUnit.SECONDS)) {
                    workers.shutdownNow();
                }
            } catch (InterruptedException e) {
                workers.shutdownNow();
                Thread.currentThread().interrupt();
            }
        }
    }

    /** Convenience for engine.info/ping handlers. */
    public static JsonElement boolResult(boolean value) {
        JsonObject obj = new JsonObject();
        obj.addProperty("ok", value);
        return obj;
    }

    public static JsonPrimitive string(String value) {
        return new JsonPrimitive(value);
    }
}
