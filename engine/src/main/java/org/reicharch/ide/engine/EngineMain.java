/*
 * reichide engine — process entry point.
 *
 * Responsibility: wire the stdin/stdout JSON-RPC dispatcher to the Gradle
 * service and runtime info handlers, then run the blocking line reader loop.
 * Nothing is ever printed to stdout except protocol frames; diagnostics go to
 * stderr. The process exits cleanly on stdin EOF (the UI destroyed the pipe).
 */
package org.reicharch.ide.engine;

import com.google.gson.JsonObject;

import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleService;
import org.reicharch.ide.engine.protocol.Dispatcher;
import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.StdioEventSink;
import org.reicharch.ide.engine.util.Json;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/** Main class; the engine speaks line-delimited JSON-RPC on stdio. */
public final class EngineMain {
    private EngineMain() {
    }

    public static void main(String[] args) throws Exception {
        EventSink sink = new StdioEventSink(System.out);
        Dispatcher dispatcher = new Dispatcher(sink, System.err);
        GradleDiscovery discovery = GradleDiscovery.fromEnvironment();
        GradleService gradle = new GradleService(discovery, sink);

        dispatcher.register("ping", params -> {
            JsonObject result = new JsonObject();
            result.addProperty("pong", true);
            result.addProperty("engine_version", EngineInfo.VERSION);
            return result;
        });
        dispatcher.register("engine.info",
                params -> EngineInfo.collect(discovery));
        dispatcher.register("gradle.discover", gradle::discover);
        dispatcher.register("gradle.sync", gradle::sync);
        dispatcher.register("gradle.run", gradle::run);
        dispatcher.register("gradle.cancel", gradle::cancel);

        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                dispatcher.handleLine(line);
            }
        } finally {
            dispatcher.close();
        }
    }
}
