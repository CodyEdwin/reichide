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

import org.reicharch.ide.engine.agent.AcpService;
import org.reicharch.ide.engine.agent.OpencodeDiscovery;
import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleService;
import org.reicharch.ide.engine.jdk.JdkService;
import org.reicharch.ide.engine.lsp.JdtlsDiscovery;
import org.reicharch.ide.engine.lsp.LspService;
import org.reicharch.ide.engine.debug.DebugService;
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
     * Close jdtls and the ACP agent gracefully, but arm a daemon watchdog
     * that force-kills children if graceful shutdown is blocked (for example
     * start() still waiting on initialize while holding a lifecycle lock).
     * Without this, quitting the UI during startup would orphan child
     * processes.
     */
    private static void closeChildrenWithWatchdog(LspService lsp, DebugService debug, AcpService agent) {
        Thread watchdog = new Thread(() -> {
            try {
                Thread.sleep(800);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
            lsp.abort();
            debug.close();
            agent.abort();
        }, "reichide-child-watchdog");
        watchdog.setDaemon(true);
        watchdog.start();
        try {
            agent.close();
        } finally {
            try {
                debug.close();
            } finally {
                lsp.close();
            }
        }
        watchdog.interrupt();
    }

    public static void main(String[] args) throws Exception {
        EventSink sink = new StdioEventSink(System.out);
        Dispatcher dispatcher = new Dispatcher(sink, System.err);
        GradleDiscovery discovery = GradleDiscovery.fromEnvironment();
        GradleService gradle = new GradleService(discovery, sink);
        JdkService jdk = new JdkService();
        LspService lsp = new LspService(JdtlsDiscovery.fromEnvironment(), sink);
        DebugService debug = new DebugService(sink);
        AcpService agent = new AcpService(OpencodeDiscovery.fromEnvironment(), sink);
        Runtime.getRuntime().addShutdownHook(new Thread(
                () -> closeChildrenWithWatchdog(lsp, debug, agent),
                "reichide-children-shutdown"));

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
        dispatcher.register("jdk.discover", jdk::discover);
        dispatcher.register("lsp.discover", lsp::discover);
        dispatcher.register("lsp.start", lsp::start);
        dispatcher.register("lsp.stop", lsp::stop);
        dispatcher.register("lsp.didOpen", lsp::didOpen);
        dispatcher.register("lsp.didChange", lsp::didChange);
        dispatcher.register("lsp.didSave", lsp::didSave);
        dispatcher.register("lsp.didClose", lsp::didClose);
        dispatcher.register("lsp.didChangeWatchedFiles", lsp::didChangeWatchedFiles);
        dispatcher.register("lsp.configure", lsp::configure);
        dispatcher.register("lsp.notify", lsp::notify);
        dispatcher.register("lsp.request", lsp::request);
        dispatcher.register("lsp.cancelRequest", lsp::cancelRequest);
        dispatcher.register("debug.launch", debug::launch);
        dispatcher.register("debug.attach", debug::attach);
        dispatcher.register("debug.setBreakpoint", debug::setBreakpoint);
        dispatcher.register("debug.removeBreakpoint", debug::removeBreakpoint);
        dispatcher.register("debug.listBreakpoints", debug::listBreakpoints);
        dispatcher.register("debug.setExceptionBreakpoint", debug::setExceptionBreakpoint);
        dispatcher.register("debug.resume", debug::resume);
        dispatcher.register("debug.suspend", debug::suspend);
        dispatcher.register("debug.step", debug::step);
        dispatcher.register("debug.stack", debug::stack);
        dispatcher.register("debug.variables", debug::variables);
        dispatcher.register("debug.threads", debug::threads);
        dispatcher.register("debug.evaluate", debug::evaluate);
        dispatcher.register("debug.disconnect", debug::disconnect);
        dispatcher.register("agent.discover", agent::discover);
        dispatcher.register("agent.start", agent::start);
        dispatcher.register("agent.stop", agent::stop);
        dispatcher.register("agent.newSession", agent::newSession);
        dispatcher.register("agent.listSessions", agent::listSessions);
        dispatcher.register("agent.loadSession", agent::loadSession);
        dispatcher.register("agent.prompt", agent::prompt);
        dispatcher.register("agent.cancel", agent::cancel);
        dispatcher.register("agent.setConfig", agent::setConfig);
        dispatcher.register("agent.permissionRespond", agent::permissionRespond);

        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                dispatcher.handleLine(line);
            }
        } finally {
            closeChildrenWithWatchdog(lsp, debug, agent);
            dispatcher.close();
        }
    }
}
