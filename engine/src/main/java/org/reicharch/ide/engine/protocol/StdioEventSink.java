/*
 * reichide engine — stdout event sink.
 *
 * Responsibility: serialise all responses/events as one compact JSON line per
 * message on stdout. stdout is reserved strictly for protocol traffic; logs
 * go to stderr. All public methods are synchronized so Gradle build threads
 * and RPC workers can never interleave bytes.
 */
package org.reicharch.ide.engine.protocol;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.util.Json;

import java.io.IOException;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;

/** Thread-safe newline-delimited JSON writer. */
public final class StdioEventSink implements EventSink {
    private final Writer writer;
    private boolean closed;

    public StdioEventSink(OutputStream output) {
        this.writer = new OutputStreamWriter(output, StandardCharsets.UTF_8);
    }

    private synchronized void write(JsonObject envelope) {
        if (closed) {
            return;
        }
        try {
            writer.write(Json.compact(envelope));
            writer.write('\n');
            writer.flush();
        } catch (IOException e) {
            closed = true; // peer closed; stop trying to write
        }
    }

    @Override
    public void result(JsonElement id, JsonElement result) {
        write(JsonRpcCodec.encodeResult(id, result));
    }

    @Override
    public void error(JsonElement id, RpcError error) {
        write(JsonRpcCodec.encodeError(id, error.code(), error.message()));
    }

    @Override
    public void event(String name, JsonObject data) {
        write(JsonRpcCodec.encodeEvent(name, data));
    }
}
