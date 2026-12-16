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
import org.reicharch.ide.engine.lsp.JdtlsDiscovery;
import org.reicharch.ide.engine.lsp.LspService;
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

    /**
     * Close jdtls gracefully, but arm a daemon watchdog that force-kills the
     * child if graceful shutdown is blocked (e.g. start() is still waiting on
     * jdtls initialize while holding the lifecycle lock). Without this, a UI
     * quit during startup would leave an orphan jdtls process.
     */
    private static void closeLspWithWatchdog(LspService lsp) {
        Thread watchdog = new Thread(() -> {
            try {
                Thread.sleep(800);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
            lsp.abort();
        }, "reichide-lsp-watchdog");
        watchdog.setDaemon(true);
        watchdog.start();
        lsp.close();
        watchdog.interrupt();
    }

    public static void main(String[] args) throws Exception {
        EventSink sink = new StdioEventSink(System.out);
        Dispatcher dispatcher = new Dispatcher(sink, System.err);
        GradleDiscovery discovery = GradleDiscovery.fromEnvironment();
        GradleService gradle = new GradleService(discovery, sink);
        LspService lsp = new LspService(JdtlsDiscovery.fromEnvironment(), sink);
        Runtime.getRuntime().addShutdownHook(new Thread(
                () -> closeLspWithWatchdog(lsp), "reichide-lsp-shutdown"));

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
        dispatcher.register("lsp.discover", lsp::discover);
        dispatcher.register("lsp.start", lsp::start);
        dispatcher.register("lsp.stop", lsp::stop);
        dispatcher.register("lsp.didOpen", lsp::didOpen);
        dispatcher.register("lsp.didChange", lsp::didChange);
        dispatcher.register("lsp.didSave", lsp::didSave);
        dispatcher.register("lsp.didClose", lsp::didClose);
        dispatcher.register("lsp.request", lsp::request);

        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                dispatcher.handleLine(line);
            }
        } finally {
            closeLspWithWatchdog(lsp);
            dispatcher.close();
        }
    }
}
