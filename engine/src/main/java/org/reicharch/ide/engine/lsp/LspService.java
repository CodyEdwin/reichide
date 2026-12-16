/*
 * reichide engine — Eclipse JDT LS lifecycle and LSP operations.
 *
 * Responsibility: validate/discover the system jdtls installation, launch it
 * as a child process with a bounded heap and a workspace-specific data
 * directory (~/.cache/reichide/jdtls/<hash>), perform the initialize/
 * initialized handshake, forward document lifecycle notifications, expose a
 * generic `lsp.request` for language features (hover/completion/definition/
 * references/semantic tokens/formatting/code actions/rename/symbols), and
 * translate server notifications into engine events:
 *   lsp.diagnostics  {uri, version, diagnostics:[...]}
 *   lsp.log          {level, message}
 *   lsp.status       {type, message}
 *   lsp.progress     {token, value}
 *   lsp.exited       {message}
 *
 * Only one jdtls process is active at a time. All public methods are safe to
 * call from Dispatcher worker threads; start/stop are serialized by @lock.
 */
package org.reicharch.ide.engine.lsp;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonNull;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.EngineInfo;
import org.reicharch.ide.engine.jdk.JdkDiscovery;
import org.reicharch.ide.engine.jdk.JdkInfo;
import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.RpcError;
import org.reicharch.ide.engine.protocol.RpcException;
import org.reicharch.ide.engine.util.Json;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.HexFormat;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

/** Manages the single Eclipse JDT LS child process and LSP traffic. */
public final class LspService {
    private static final int DEFAULT_HEAP_MB = 512;
    private static final int INITIALIZE_TIMEOUT_MS = 180_000;
    private static final int REQUEST_DEFAULT_TIMEOUT_MS = 60_000;

    private final JdtlsDiscovery discovery;
    private final EventSink events;
    private final Object lock = new Object();
    private Active active;
    /** Live child process for emergency shutdown without taking @lock. */
    private volatile Process activeProcess;
    /** Caller-provided cancellation keys -> in-flight LSP request ids. */
    private final Map<String, Long> cancelIds = new ConcurrentHashMap<>();

    private static final class Active {
        final Process process;
        final LspConnection connection;
        final String workspace;
        final String rootUri;
        final JdtlsInstallation installation;
        final String javaHome;
        final Path dataDir;
        final Deque<String> stderrTail = new ArrayDeque<>();
        final Thread stderrThread;
        JsonObject settingsRoot = new JsonObject();
        JsonObject serverCapabilities = new JsonObject();

        Active(Process process, LspConnection connection, String workspace,
               String rootUri, JdtlsInstallation installation, String javaHome,
               Path dataDir, Thread stderrThread) {
            this.process = process;
            this.connection = connection;
            this.workspace = workspace;
            this.rootUri = rootUri;
            this.installation = installation;
            this.javaHome = javaHome;
            this.dataDir = dataDir;
            this.stderrThread = stderrThread;
        }

        void rememberStderr(String line) {
            synchronized (stderrTail) {
                if (stderrTail.size() >= 80) {
                    stderrTail.removeFirst();
                }
                stderrTail.add(line);
            }
        }

        String stderrSummary() {
            synchronized (stderrTail) {
                if (stderrTail.isEmpty()) {
                    return "";
                }
                return String.join(" | ", stderrTail);
            }
        }
    }

    public LspService(JdtlsDiscovery discovery, EventSink events) {
        this.discovery = discovery;
        this.events = events;
    }

    /** List discovered jdtls installations (explicit setting first). */
    public JsonElement discover(JsonObject params) throws RpcException {
        String explicit = Json.stringOr(params, "jdtls_path", "").trim();
        JsonArray array = new JsonArray();
        for (JdtlsInstallation install : discovery.discover(explicit)) {
            array.add(install.toJson());
        }
        JsonObject result = Json.object();
        result.add("installations", array);
        result.addProperty("arch", System.getProperty("os.arch", ""));
        return result;
    }

    /**
     * Start jdtls for @params.workspace and complete initialize handshake.
     * Optional params: jdtls_path, java_home, data_dir, heap_mb.
     */
    public JsonElement start(JsonObject params) throws RpcException {
        String workspace = requireWorkspace(params);
        String rootUri = Paths.get(workspace).toUri().toString();
        String jdtlsPath = Json.stringOr(params, "jdtls_path", "").trim();
        JdtlsInstallation installation = discovery.resolve(jdtlsPath);
        List<JdkInfo> jdks = JdkDiscovery.discoverDefault();
        String jdtlsJavaHome = resolveLanguageServerJavaHome(params, jdks);
        String projectJavaHome = resolveProjectJavaHome(jdks, jdtlsJavaHome);
        String requestedProjectHome = Json.stringOr(params, "project_java_home", "").trim();
        if (!requestedProjectHome.isEmpty()) {
            Path homePath = Paths.get(requestedProjectHome).toAbsolutePath().normalize();
            if (Files.isDirectory(homePath)) {
                projectJavaHome = homePath.toString();
            }
        }
        String javaExe = Paths.get(jdtlsJavaHome, "bin", "java").toString();
        if (!Files.isExecutable(Paths.get(javaExe))) {
            throw RpcException.invalidParams("No executable java at " + javaExe);
        }
        int heapMb = clamp(Json.intOr(params, "heap_mb", DEFAULT_HEAP_MB), 128, 3072);
        String explicitData = Json.stringOr(params, "data_dir", "").trim();
        Path dataDir = explicitData.isEmpty()
                ? defaultDataDir(workspace) : Paths.get(explicitData).toAbsolutePath();
        try {
            Files.createDirectories(dataDir);
        } catch (IOException e) {
            throw RpcException.serverError(
                    "Cannot create jdtls data directory " + dataDir + ": " + e.getMessage());
        }

        boolean restart = Json.boolOr(params, "restart", false);
        synchronized (lock) {
            if (active != null) {
                if (!restart && active.workspace.equals(workspace)
                        && active.process.isAlive()
                        && !active.connection.isClosed()) {
                    return describe(active);
                }
                stopLocked();
            }

            List<String> command = new ArrayList<>();
            command.add(javaExe);
            command.add("-Xms64m");
            command.add("-Xmx" + heapMb + "m");
            command.add("-Declipse.application=org.eclipse.jdt.ls.core.id1");
            command.add("-Dosgi.bundles.defaultStartLevel=4");
            command.add("-Declipse.product=org.eclipse.jdt.ls.core.product");
            command.add("-Dosgi.checkConfiguration=true");
            command.add("-Dosgi.sharedConfiguration.area=" + installation.configDir());
            command.add("-Dosgi.sharedConfiguration.area.readOnly=true");
            command.add("-Dosgi.configuration.cascaded=true");
            command.add("--add-modules=ALL-SYSTEM");
            command.add("--add-opens");
            command.add("java.base/java.util=ALL-UNNAMED");
            command.add("--add-opens");
            command.add("java.base/java.lang=ALL-UNNAMED");
            Path configurationDir = dataDir.resolve("configuration");
            try {
                Files.createDirectories(configurationDir);
            } catch (IOException e) {
                throw RpcException.serverError(
                        "Cannot create jdtls configuration directory: " + e.getMessage());
            }
            command.add("-jar");
            command.add(installation.launcherJar());
            command.add("-configuration");
            command.add(configurationDir.toString());
            command.add("-data");
            command.add(dataDir.toString());

            Process process;
            try {
                ProcessBuilder builder = new ProcessBuilder(command);
                builder.directory(new File(workspace));
                // jdtls itself may run on the newest JRE, but Gradle and
                // Java projects need the full JDK with javac.
                builder.environment().put("JAVA_HOME", projectJavaHome);
                String oldPath = builder.environment().getOrDefault("PATH", "");
                builder.environment().put("PATH",
                        Paths.get(projectJavaHome, "bin") + File.pathSeparator + oldPath);
                builder.redirectErrorStream(false);
                process = builder.start();
            } catch (IOException e) {
                throw RpcException.serverError(
                        "Cannot start jdtls: " + e.getMessage());
            }

            final Active[] holder = new Active[1];
            Thread stderrThread = new Thread(() -> drainStderr(holder), "reichide-jdtls-stderr");
            stderrThread.setDaemon(true);

            LspConnection connection = new LspConnection(
                    process.getInputStream(), process.getOutputStream(),
                    (method, reqParams) -> handleServerRequest(holder[0], method, reqParams),
                    (method, noteParams) -> handleNotification(holder[0], method, noteParams),
                    line -> events.event("lsp.log", logData(3, line)),
                    () -> events.event("lsp.exited", exitedData(holder[0])));
            activeProcess = process;
            Active server = new Active(process, connection, workspace, rootUri,
                    installation, jdtlsJavaHome, dataDir, stderrThread);
            holder[0] = server;
            active = server;
            stderrThread.start();
            connection.start();

            JsonObject settingsRoot = defaultSettings(projectJavaHome, jdks);
            if (params.has("settings") && params.get("settings").isJsonObject()) {
                mergeSettings(settingsRoot, params.getAsJsonObject("settings"));
            }
            server.settingsRoot = settingsRoot;
            JsonObject initParams = buildInitializeParams(workspace, rootUri, settingsRoot);
            JsonElement initializeResult;
            try {
                initializeResult = connection.requestBlocking(
                        "initialize", initParams, INITIALIZE_TIMEOUT_MS);
            } catch (LspException e) {
                String tail = server.stderrSummary();
                stopLocked();
                String message = "jdtls initialize failed: " + e.getMessage();
                if (!tail.isEmpty()) {
                    message += " (" + tail + ")";
                }
                throw new RpcException(RpcError.SERVER_ERROR, message);
            }

            if (initializeResult != null && initializeResult.isJsonObject()) {
                JsonObject resultObj = initializeResult.getAsJsonObject();
                if (resultObj.has("capabilities")
                        && resultObj.get("capabilities").isJsonObject()) {
                    server.serverCapabilities =
                            resultObj.getAsJsonObject("capabilities");
                }
                try {
                    connection.notify("initialized", Json.object());
                    JsonObject change = Json.object();
                    change.add("settings", settingsRoot);
                    connection.notify("workspace/didChangeConfiguration", change);
                } catch (LspException e) {
                    stopLocked();
                    throw new RpcException(RpcError.SERVER_ERROR,
                            "jdtls communication failed after initialize: " + e.getMessage());
                }
                JsonObject described = describe(server);
                if (resultObj.has("serverInfo")) {
                    described.add("server_info", resultObj.get("serverInfo"));
                }
                return described;
            }
            stopLocked();
            throw new RpcException(RpcError.SERVER_ERROR,
                    "jdtls initialize returned an unexpected result");
        }
    }

    /** Stop the active jdtls process (used by RPC and engine shutdown). */
    public void close() {
        synchronized (lock) {
            stopLocked();
        }
    }

    /**
     * Emergency stop that does not acquire @lock: forcibly terminates the
     * jdtls child so a shutdown hook blocked in start() (for example while
     * initialize is still in flight) can unblock and finish cleanup.
     */
    public void abort() {
        Process process = activeProcess;
        if (process != null && process.isAlive()) {
            process.destroyForcibly();
        }
    }

    /** Stop the active jdtls process cleanly (shutdown/exit + destroy). */
    public JsonElement stop(JsonObject params) {
        synchronized (lock) {
            boolean stopped = active != null;
            if (active != null) {
                stopLocked();
            }
            JsonObject result = Json.object();
            result.addProperty("stopped", stopped);
            return result;
        }
    }

    /** Forward textDocument/didOpen. Params: uri, text, languageId?, version? */
    public JsonElement didOpen(JsonObject params) throws RpcException {
        Active server = requireActive();
        String uri = requireUri(params);
        JsonObject doc = Json.object();
        doc.addProperty("uri", uri);
        doc.addProperty("languageId", Json.stringOr(params, "languageId", "java"));
        doc.addProperty("version", Json.intOr(params, "version", 1));
        doc.addProperty("text", Json.stringOr(params, "text", ""));
        JsonObject notification = Json.object();
        notification.add("textDocument", doc);
        try {
            server.connection.notify("textDocument/didOpen", notification);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Forward full-text textDocument/didChange. Params: uri, version, text */
    public JsonElement didChange(JsonObject params) throws RpcException {
        Active server = requireActive();
        String uri = requireUri(params);
        JsonObject doc = Json.object();
        doc.addProperty("uri", uri);
        doc.addProperty("version", Json.intOr(params, "version", 1));
        JsonObject change = Json.object();
        change.addProperty("text", Json.stringOr(params, "text", ""));
        JsonArray changes = new JsonArray();
        changes.add(change);
        JsonObject notification = Json.object();
        notification.add("textDocument", doc);
        notification.add("contentChanges", changes);
        try {
            server.connection.notify("textDocument/didChange", notification);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Forward textDocument/didSave. Params: uri, text? */
    public JsonElement didSave(JsonObject params) throws RpcException {
        Active server = requireActive();
        String uri = requireUri(params);
        JsonObject doc = Json.object();
        doc.addProperty("uri", uri);
        JsonObject notification = Json.object();
        notification.add("textDocument", doc);
        if (params.has("text") && params.get("text").isJsonPrimitive()) {
            notification.addProperty("text", params.get("text").getAsString());
        }
        try {
            server.connection.notify("textDocument/didSave", notification);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Forward textDocument/didClose. Params: uri */
    public JsonElement didClose(JsonObject params) throws RpcException {
        Active server = requireActive();
        String uri = requireUri(params);
        JsonObject doc = Json.object();
        doc.addProperty("uri", uri);
        JsonObject notification = Json.object();
        notification.add("textDocument", doc);
        try {
            server.connection.notify("textDocument/didClose", notification);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Send an arbitrary LSP notification. Params: method, params? */
    public JsonElement notify(JsonObject params) throws RpcException {
        Active server = requireActive();
        String method = Json.stringOr(params, "method", "").trim();
        if (method.isEmpty()) {
            throw RpcException.invalidParams("method is required");
        }
        JsonObject lspParams = params.has("params") && params.get("params").isJsonObject()
                ? params.getAsJsonObject("params") : new JsonObject();
        try {
            server.connection.notify(method, lspParams);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Notify jdtls that watched files were created/changed/deleted. */
    public JsonElement didChangeWatchedFiles(JsonObject params) throws RpcException {
        Active server = requireActive();
        JsonArray changes = params.has("changes")
                && params.get("changes").isJsonArray()
                ? params.getAsJsonArray("changes") : new JsonArray();
        JsonObject notification = Json.object();
        notification.add("changes", changes);
        try {
            server.connection.notify("workspace/didChangeWatchedFiles", notification);
        } catch (LspException e) {
            throw RpcException.serverError(e.getMessage());
        }
        return okResult();
    }

    /** Merge workspace settings and push them through didChangeConfiguration. */
    public JsonElement configure(JsonObject params) throws RpcException {
        Active server = requireActive();
        JsonObject incoming = params.has("settings") && params.get("settings").isJsonObject()
                ? params.getAsJsonObject("settings") : new JsonObject();
        synchronized (lock) {
            mergeSettings(server.settingsRoot, incoming);
            JsonObject change = Json.object();
            change.add("settings", server.settingsRoot.deepCopy());
            try {
                server.connection.notify("workspace/didChangeConfiguration", change);
            } catch (LspException e) {
                throw RpcException.serverError(e.getMessage());
            }
            return okResult();
        }
    }

    private static void mergeSettings(JsonObject target, JsonObject incoming) {
        if (target == null || incoming == null) {
            return;
        }
        for (String key : incoming.keySet()) {
            JsonElement value = incoming.get(key);
            if (value != null && value.isJsonObject()
                    && target.has(key) && target.get(key).isJsonObject()) {
                mergeSettings(target.getAsJsonObject(key), value.getAsJsonObject());
            } else if (value != null) {
                target.add(key, value.deepCopy());
            }
        }
    }

    /**
     * Generic LSP request/response. Params: method (string), params (object,
     * optional), timeout_ms (int, optional).
     */
    public JsonElement request(JsonObject params) throws RpcException {
        Active server = requireActive();
        String method = Json.stringOr(params, "method", "").trim();
        if (method.isEmpty()) {
            throw RpcException.invalidParams("method is required");
        }
        JsonObject lspParams = params.has("params") && params.get("params").isJsonObject()
                ? params.getAsJsonObject("params") : new JsonObject();
        int timeout = clamp(Json.intOr(params, "timeout_ms", REQUEST_DEFAULT_TIMEOUT_MS),
                1000, 600_000);
        String cancelKey = Json.stringOr(params, "cancel_key", "").trim();
        try {
            JsonElement result;
            if (cancelKey.isEmpty()) {
                result = server.connection.requestBlocking(method, lspParams, timeout);
            } else {
                result = requestWithCancelKey(server, method, lspParams, timeout, cancelKey);
            }
            return result == null ? JsonNull.INSTANCE : result;
        } catch (LspException e) {
            throw new RpcException(RpcError.SERVER_ERROR,
                    "LSP " + method + " failed (" + e.code() + "): " + e.getMessage());
        }
    }

    private JsonElement requestWithCancelKey(Active server, String method,
                                             JsonObject params, int timeout,
                                             String cancelKey) throws LspException {
        Long previous = cancelIds.remove(cancelKey);
        if (previous != null) {
            server.connection.cancel(previous);
        }
        LspConnection.RequestHandle handle = server.connection.sendRequest(method, params);
        cancelIds.put(cancelKey, handle.id);
        try {
            JsonElement result = handle.future.get(timeout, TimeUnit.MILLISECONDS);
            return result == null ? JsonNull.INSTANCE : result;
        } catch (TimeoutException e) {
            handle.future.cancel(false);
            server.connection.cancel(handle.id);
            throw new LspException(LspException.REQUEST_FAILED,
                    "LSP request timed out: " + method);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            server.connection.cancel(handle.id);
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
        } finally {
            cancelIds.remove(cancelKey, handle.id);
        }
    }

    /** Cancel an in-flight cancel-keyed request. Params: cancel_key. */
    public JsonElement cancelRequest(JsonObject params) throws RpcException {
        String key = Json.stringOr(params, "cancel_key", "").trim();
        boolean cancelled = false;
        if (!key.isEmpty()) {
            Long id = cancelIds.remove(key);
            if (id != null) {
                Active server = active;
                if (server != null) {
                    server.connection.cancel(id);
                    cancelled = true;
                }
            }
        }
        JsonObject result = Json.object();
        result.addProperty("cancelled", cancelled);
        return result;
    }

    // ------------------------------------------------------------------
    // Server callbacks

    private JsonElement handleServerRequest(Active server, String method,
                                            JsonObject params) throws LspException {
        switch (method) {
        case "workspace/configuration": {
            JsonArray items = params.has("items") && params.get("items").isJsonArray()
                    ? params.getAsJsonArray("items") : new JsonArray();
            JsonArray response = new JsonArray();
            for (JsonElement item : items) {
                String section = "";
                if (item != null && item.isJsonObject()
                        && item.getAsJsonObject().has("section")) {
                    section = Json.stringOr(item.getAsJsonObject(), "section", "");
                }
                response.add(resolveSection(server.settingsRoot, section));
            }
            return response;
        }
        case "workspace/applyEdit": {
            if (params.has("edit")) {
                JsonObject data = Json.object();
                data.add("edit", params.get("edit").deepCopy());
                events.event("lsp.applyEdit", data);
            }
            JsonObject response = Json.object();
            response.addProperty("applied", true);
            return response;
        }
        case "window/workDoneProgress/create":
        case "window/showMessageRequest":
            return JsonNull.INSTANCE;
        case "client/registerCapability":
        case "client/unregisterCapability": {
            JsonObject data = Json.object();
            data.addProperty("method", method);
            if (params.has("registrations")) {
                data.add("registrations", params.get("registrations"));
            }
            if (params.has("unregisterations")) {
                data.add("unregisterations", params.get("unregisterations"));
            } else if (params.has("unregistrations")) {
                data.add("unregistrations", params.get("unregistrations"));
            }
            events.event("lsp.capabilities", data);
            return JsonNull.INSTANCE;
        }
        case "workspace/executeClientCommand": {
            JsonObject data = params.has("command") || params.has("arguments")
                    ? params.deepCopy() : Json.object();
            events.event("lsp.clientCommand", data);
            return JsonNull.INSTANCE;
        }
        case "workspace/semanticTokens/refresh":
        case "workspace/inlayHint/refresh":
        case "workspace/codeLens/refresh":
        case "workspace/diagnostic/refresh": {
            JsonObject data = Json.object();
            data.addProperty("method", method);
            events.event("lsp.refresh", data);
            return JsonNull.INSTANCE;
        }
        default:
            return JsonNull.INSTANCE;
        }
    }

    private static JsonElement resolveSection(JsonObject root, String section) {
        if (root == null || section == null || section.isEmpty()) {
            return root == null ? new JsonObject() : root.deepCopy();
        }
        JsonElement current = root;
        for (String part : section.split("\\.")) {
            if (current == null || !current.isJsonObject()) {
                return new JsonObject();
            }
            current = current.getAsJsonObject().get(part);
        }
        return current == null || current.isJsonNull() ? new JsonObject() : current.deepCopy();
    }

    private void handleNotification(Active server, String method, JsonObject params) {
        if (server == null) {
            return;
        }
        switch (method) {
        case "textDocument/publishDiagnostics": {
            JsonObject data = Json.object();
            data.addProperty("uri", Json.stringOr(params, "uri", ""));
            if (params.has("version")) {
                data.add("version", params.get("version"));
            }
            JsonArray diagnostics = params.has("diagnostics")
                    && params.get("diagnostics").isJsonArray()
                    ? params.getAsJsonArray("diagnostics") : new JsonArray();
            data.add("diagnostics", diagnostics);
            events.event("lsp.diagnostics", data);
            break;
        }
        case "window/logMessage":
            events.event("lsp.log", logData(
                    Json.intOr(params, "type", 3),
                    Json.stringOr(params, "message", "")));
            break;
        case "window/showMessage":
            events.event("lsp.log", logData(
                    Json.intOr(params, "type", 3),
                    Json.stringOr(params, "message", "")));
            break;
        case "language/status": {
            JsonObject data = Json.object();
            data.addProperty("type", Json.stringOr(params, "type", ""));
            data.addProperty("message", Json.stringOr(params, "message", ""));
            events.event("lsp.status", data);
            break;
        }
        case "$/progress": {
            JsonObject data = Json.object();
            data.addProperty("token", Json.stringOr(params, "token", ""));
            if (params.has("value")) {
                data.add("value", params.get("value"));
            }
            events.event("lsp.progress", data);
            break;
        }
        case "language/actionableNotification": {
            JsonObject data = Json.object();
            data.addProperty("type", Json.stringOr(params, "type", ""));
            data.addProperty("message", Json.stringOr(params, "message", ""));
            events.event("lsp.log", logData(2, Json.stringOr(params, "message", "")));
            events.event("lsp.actionable", data);
            break;
        }
        case "telemetry/event":
        default:
            break;
        }
    }

    // ------------------------------------------------------------------
    // Helpers

    private static JsonObject logData(int level, String message) {
        JsonObject data = Json.object();
        data.addProperty("level", level);
        data.addProperty("message", message == null ? "" : message);
        return data;
    }

    private JsonObject exitedData(Active server) {
        JsonObject data = Json.object();
        data.addProperty("message", server == null ? "" : server.stderrSummary());
        return data;
    }

    private JsonObject describe(Active server) {
        JsonObject result = Json.object();
        result.addProperty("workspace", server.workspace);
        result.addProperty("root_uri", server.rootUri);
        result.addProperty("java_home", server.javaHome);
        result.add("jdtls", server.installation.toJson());
        result.addProperty("data_dir", server.dataDir.toString());
        result.add("capabilities", server.serverCapabilities);
        JsonElement legend = JsonNull.INSTANCE;
        if (server.serverCapabilities.has("semanticTokensProvider")
                && server.serverCapabilities.get("semanticTokensProvider").isJsonObject()) {
            JsonObject provider = server.serverCapabilities
                    .getAsJsonObject("semanticTokensProvider");
            if (provider.has("legend")) {
                legend = provider.get("legend");
            }
        }
        result.add("semantic_tokens_legend", legend);
        return result;
    }

    private void stopLocked() {
        Active server = active;
        if (server == null) {
            return;
        }
        active = null;
        for (Long id : cancelIds.values()) {
            server.connection.cancel(id);
        }
        cancelIds.clear();
        try {
            if (!server.connection.isClosed() && server.process.isAlive()) {
                try {
                    server.connection.requestBlocking("shutdown", Json.object(), 3000);
                } catch (LspException ignored) {
                    // server may already be shutting down or dead
                }
                try {
                    server.connection.notify("exit", Json.object());
                } catch (LspException ignored) {
                    // ignore
                }
            }
        } finally {
            server.connection.close();
            if (activeProcess == server.process) {
                activeProcess = null;
            }
            try {
                if (!server.process.waitFor(4, java.util.concurrent.TimeUnit.SECONDS)) {
                    server.process.destroy();
                    if (!server.process.waitFor(2, java.util.concurrent.TimeUnit.SECONDS)) {
                        server.process.destroyForcibly();
                    }
                }
            } catch (InterruptedException e) {
                server.process.destroyForcibly();
                Thread.currentThread().interrupt();
            }
            try {
                server.process.getInputStream().close();
            } catch (IOException ignored) {
                // best effort
            }
            try {
                server.process.getOutputStream().close();
            } catch (IOException ignored) {
                // best effort
            }
        }
    }

    private void drainStderr(Active[] holder) {
        Process process = null;
        // The process is stored in the holder once constructed; wait briefly
        // for start() to populate it (the thread is started right after).
        while (holder[0] == null) {
            Thread.onSpinWait();
        }
        Active server = holder[0];
        process = server.process;
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(process.getErrorStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                server.rememberStderr(line);
                events.event("lsp.log", logData(3, line));
            }
        } catch (IOException ignored) {
            // process closed
        }
    }

    private Active requireActive() throws RpcException {
        synchronized (lock) {
            Active server = active;
            if (server == null || server.process == null || !server.process.isAlive()
                    || server.connection.isClosed()) {
                throw RpcException.serverError("Java language server (jdtls) is not running");
            }
            return server;
        }
    }

    private static String requireWorkspace(JsonObject params) throws RpcException {
        String workspace = Json.stringOr(params, "workspace", "").trim();
        if (workspace.isEmpty()) {
            throw RpcException.invalidParams("workspace is required");
        }
        Path path = Paths.get(workspace).toAbsolutePath().normalize();
        if (!Files.isDirectory(path)) {
            throw RpcException.invalidParams("Workspace is not a directory: " + workspace);
        }
        return path.toString();
    }

    private static String requireUri(JsonObject params) throws RpcException {
        String uri = Json.stringOr(params, "uri", "").trim();
        if (uri.isEmpty()) {
            throw RpcException.invalidParams("uri is required");
        }
        return uri;
    }

    /** Java runtime for the jdtls process itself (newest installed runtime). */
    private static String resolveLanguageServerJavaHome(JsonObject params,
                                                        List<JdkInfo> jdks)
            throws RpcException {
        String requested = Json.stringOr(params, "java_home", "").trim();
        if (!requested.isEmpty()) {
            Path home = Paths.get(requested).toAbsolutePath().normalize();
            if (!Files.isDirectory(home)) {
                throw RpcException.invalidParams("java_home is not a directory: " + requested);
            }
            return home.toString();
        }
        JdkInfo newest = JdkDiscovery.newestRuntime(jdks);
        if (newest != null) {
            return newest.home();
        }
        return System.getProperty("java.home", "/usr/lib/jvm/java-21-openjdk-arm64");
    }

    /** Full JDK (with javac) for Gradle and Java projects. */
    private static String resolveProjectJavaHome(List<JdkInfo> jdks,
                                                  String fallback) {
        JdkInfo compiler = JdkDiscovery.bestCompilerJdk(jdks);
        return compiler != null ? compiler.home() : fallback;
    }

    /** Stable per-workspace index directory under ~/.cache/reichide/jdtls. */
    static Path defaultDataDir(String workspace) {
        String home = System.getProperty("user.home", "/home/reich");
        String key = sha256Hex(workspace).substring(0, 16);
        return Paths.get(home, ".cache", "reichide", "jdtls", key);
    }

    private static String sha256Hex(String text) {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            return HexFormat.of().formatHex(
                    digest.digest(text.getBytes(StandardCharsets.UTF_8)));
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException("SHA-256 unavailable", e);
        }
    }

    private static int clamp(int value, int min, int max) {
        return Math.max(min, Math.min(max, value));
    }

    private static JsonObject okResult() {
        JsonObject result = Json.object();
        result.addProperty("ok", true);
        return result;
    }

    /** True when @candidate is the better runtime entry than @current. */
    private static boolean preferRuntime(JdkInfo candidate, JdkInfo current,
                                         String projectJavaHome) {
        boolean candDefault = candidate.home().equals(projectJavaHome);
        boolean curDefault = current.home().equals(projectJavaHome);
        if (candDefault != curDefault) {
            return candDefault;
        }
        if (candidate.temurin() != current.temurin()) {
            return candidate.temurin();
        }
        return candidate.home().compareTo(current.home()) < 0;
    }

    /** Settings object for JDT LS initialization/config updates. */
    private static JsonObject defaultSettings(String javaHome, List<JdkInfo> jdks) {
        JsonObject root = Json.object();
        JsonObject java = Json.object();
        if (javaHome != null && !javaHome.isEmpty()) {
            java.addProperty("home", javaHome);
        }
        // jdtls expects unique runtime names; keep one full JDK per major,
        // preferring the selected project JDK, then Temurin, then path.
        java.util.TreeMap<Integer, JdkInfo> perMajor = new java.util.TreeMap<>();
        for (JdkInfo jdk : jdks) {
            if (!jdk.hasCompiler()) {
                continue;
            }
            JdkInfo current = perMajor.get(jdk.major());
            if (current == null || preferRuntime(jdk, current, javaHome)) {
                perMajor.put(jdk.major(), jdk);
            }
        }
        JsonArray runtimes = new JsonArray();
        for (JdkInfo jdk : perMajor.values()) {
            JsonObject runtime = Json.object();
            runtime.addProperty("name", "JavaSE-" + jdk.major());
            runtime.addProperty("path", jdk.home());
            if (jdk.home().equals(javaHome)) {
                runtime.addProperty("default", true);
            }
            runtimes.add(runtime);
        }
        if (runtimes.size() > 0) {
            java.add("configuration.runtimes", runtimes);
        }
        java.addProperty("configuration.updateBuildConfiguration", "automatic");
        java.addProperty("import.gradle.enabled", true);
        java.addProperty("import.gradle.wrapper.enabled", true);
        java.addProperty("import.maven.enabled", true);
        java.addProperty("import.maven.useWrapper", false);
        java.addProperty("semanticHighlighting.enabled", true);
        java.addProperty("completion.enabled", true);
        java.addProperty("completion.postfix.enabled", true);
        java.addProperty("completion.overwrite", true);
        java.addProperty("edit.smartSemicolonDetection.enabled", true);
        java.addProperty("signatureHelp.enabled", true);
        java.addProperty("referencesCodeLens.enabled", false);
        java.addProperty("implementationsCodeLens.enabled", false);
        java.addProperty("downloadSources", false);
        java.addProperty("decompile.enabled", false);
        java.addProperty("format.enabled", true);
        java.addProperty("eclipse.downloadSources", false);
        root.add("java", java);
        JsonObject files = Json.object();
        files.addProperty("trimTrailingWhitespace", false);
        files.addProperty("insertFinalNewline", false);
        root.add("files", files);
        return root;
    }

    private static JsonObject clientCapabilities() {
        JsonObject caps = Json.object();

        JsonObject workspace = Json.object();
        workspace.addProperty("applyEdit", false);
        JsonObject workspaceEdit = Json.object();
        workspaceEdit.addProperty("documentChanges", true);
        JsonArray resourceOps = new JsonArray();
        resourceOps.add("create");
        resourceOps.add("rename");
        resourceOps.add("delete");
        workspaceEdit.add("resourceOperations", resourceOps);
        workspaceEdit.addProperty("failureHandling", "abort");
        workspace.add("workspaceEdit", workspaceEdit);
        JsonObject didChangeConfiguration = Json.object();
        didChangeConfiguration.addProperty("dynamicRegistration", false);
        workspace.add("didChangeConfiguration", didChangeConfiguration);
        // JDT LS/lsp4j expects workspace.workspaceFolders to be a boolean.
        workspace.addProperty("workspaceFolders", true);
        workspace.addProperty("configuration", true);
        JsonObject symbol = Json.object();
        JsonObject symbolResolve = Json.object();
        JsonArray symbolResolveProps = new JsonArray();
        symbolResolveProps.add("location");
        symbolResolve.add("properties", symbolResolveProps);
        symbol.add("resolveSupport", symbolResolve);
        workspace.add("symbol", symbol);
        workspace.add("executeCommand", Json.object().deepCopy());
        JsonObject watched = Json.object();
        watched.addProperty("dynamicRegistration", false);
        workspace.add("didChangeWatchedFiles", watched);
        JsonObject fileOperations = Json.object();
        fileOperations.addProperty("dynamicRegistration", false);
        workspace.add("fileOperations", fileOperations);
        caps.add("workspace", workspace);

        JsonObject textDocument = Json.object();
        JsonObject sync = Json.object();
        sync.addProperty("dynamicRegistration", false);
        sync.addProperty("willSave", true);
        sync.addProperty("willSaveWaitUntil", false);
        sync.addProperty("didSave", true);
        textDocument.add("synchronization", sync);

        JsonObject completion = Json.object();
        JsonObject completionItem = Json.object();
        completionItem.addProperty("snippetSupport", true);
        JsonArray formats = new JsonArray();
        formats.add("plaintext");
        formats.add("markdown");
        completionItem.add("documentationFormat", formats);
        completionItem.addProperty("deprecatedSupport", true);
        completionItem.addProperty("preselectSupport", true);
        completionItem.addProperty("labelDetailsSupport", true);
        completionItem.addProperty("insertReplaceSupport", true);
        completionItem.addProperty("commitCharactersSupport", true);
        JsonObject tagSupport = Json.object();
        JsonArray tagValues = new JsonArray();
        tagValues.add(1);
        tagSupport.add("valueSet", tagValues);
        completionItem.add("tagSupport", tagSupport);
        JsonObject resolveSupport = Json.object();
        JsonArray resolveProps = new JsonArray();
        resolveProps.add("documentation");
        resolveProps.add("detail");
        resolveProps.add("additionalTextEdits");
        resolveProps.add("command");
        resolveSupport.add("properties", resolveProps);
        completionItem.add("resolveSupport", resolveSupport);
        completion.add("completionItem", completionItem);
        textDocument.add("completion", completion);

        JsonObject hover = Json.object();
        JsonArray hoverFormats = new JsonArray();
        hoverFormats.add("plaintext");
        hoverFormats.add("markdown");
        hover.add("contentFormat", hoverFormats);
        textDocument.add("hover", hover);

        JsonObject definition = Json.object();
        definition.addProperty("linkSupport", false);
        textDocument.add("definition", definition);
        textDocument.add("typeDefinition", Json.object().deepCopy());
        textDocument.add("implementation", Json.object().deepCopy());
        textDocument.add("references", Json.object().deepCopy());
        textDocument.add("documentHighlight", Json.object().deepCopy());
        textDocument.add("documentSymbol", Json.object().deepCopy());
        JsonObject inlayHint = Json.object();
        inlayHint.add("resolveSupport", Json.object().deepCopy());
        textDocument.add("inlayHint", inlayHint);
        JsonObject codeLens = Json.object();
        codeLens.add("resolveSupport", Json.object().deepCopy());
        textDocument.add("codeLens", codeLens);
        textDocument.add("selectionRange", Json.object().deepCopy());
        textDocument.add("linkedEditingRange", Json.object().deepCopy());
        textDocument.add("callHierarchy", Json.object().deepCopy());
        textDocument.add("typeHierarchy", Json.object().deepCopy());
        textDocument.add("moniker", Json.object().deepCopy());
        JsonObject formatting = Json.object();
        formatting.addProperty("dynamicRegistration", false);
        textDocument.add("formatting", formatting);
        textDocument.add("rangeFormatting", Json.object().deepCopy());
        textDocument.add("onTypeFormatting", Json.object().deepCopy());

        JsonObject rename = Json.object();
        rename.addProperty("prepareSupport", false);
        textDocument.add("rename", rename);

        JsonObject codeAction = Json.object();
        JsonObject codeActionLiteral = Json.object();
        JsonArray kinds = new JsonArray();
        kinds.add("quickfix");
        kinds.add("refactor");
        kinds.add("refactor.extract");
        kinds.add("refactor.inline");
        kinds.add("refactor.rewrite");
        kinds.add("source");
        kinds.add("source.organizeImports");
        codeActionLiteral.add("valueSet", kinds);
        codeAction.add("codeActionLiteralSupport", codeActionLiteral);
        textDocument.add("codeAction", codeAction);

        JsonObject semanticTokens = Json.object();
        JsonObject requests = Json.object();
        requests.addProperty("range", false);
        JsonObject full = Json.object();
        full.addProperty("delta", false);
        requests.add("full", full);
        semanticTokens.add("requests", requests);
        JsonArray tokenTypes = new JsonArray();
        String[] types = {"namespace", "type", "class", "enum", "interface", "struct",
                "typeParameter", "parameter", "variable", "property", "enumMember",
                "event", "function", "method", "macro", "keyword", "modifier",
                "comment", "string", "number", "regexp", "operator", "decorator"};
        for (String type : types) {
            tokenTypes.add(type);
        }
        semanticTokens.add("tokenTypes", tokenTypes);
        JsonArray tokenModifiers = new JsonArray();
        String[] modifiers = {"declaration", "definition", "readonly", "static",
                "deprecated", "abstract", "async", "modification", "documentation",
                "defaultLibrary"};
        for (String modifier : modifiers) {
            tokenModifiers.add(modifier);
        }
        semanticTokens.add("tokenModifiers", tokenModifiers);
        JsonArray tokenFormats = new JsonArray();
        tokenFormats.add("relative");
        semanticTokens.add("formats", tokenFormats);
        semanticTokens.addProperty("overlappingTokenSupport", false);
        semanticTokens.addProperty("multilineTokenSupport", true);
        textDocument.add("semanticTokens", semanticTokens);

        JsonObject publishDiagnostics = Json.object();
        publishDiagnostics.addProperty("relatedInformation", true);
        publishDiagnostics.addProperty("versionSupport", true);
        textDocument.add("publishDiagnostics", publishDiagnostics);

        JsonObject signatureHelp = Json.object();
        JsonArray signatureFormats = new JsonArray();
        signatureFormats.add("plaintext");
        signatureFormats.add("markdown");
        signatureHelp.add("signatureInformation", Json.object().deepCopy());
        textDocument.add("signatureHelp", signatureHelp);
        JsonObject folding = Json.object();
        folding.addProperty("rangeLimit", 5000);
        folding.addProperty("lineFoldingOnly", true);
        textDocument.add("foldingRange", folding);
        JsonObject diagnostic = Json.object();
        diagnostic.addProperty("dynamicRegistration", false);
        diagnostic.addProperty("relatedDocumentSupport", false);
        textDocument.add("diagnostic", diagnostic);

        caps.add("textDocument", textDocument);

        JsonObject window = Json.object();
        window.addProperty("workDoneProgress", true);
        JsonObject showMessage = Json.object();
        JsonObject messageActionItem = Json.object();
        messageActionItem.addProperty("additionalPropertiesSupport", false);
        showMessage.add("messageActionItem", messageActionItem);
        window.add("showMessage", showMessage);
        caps.add("window", window);

        JsonObject general = Json.object();
        JsonArray encodings = new JsonArray();
        encodings.add("utf-16");
        general.add("positionEncodings", encodings);
        caps.add("general", general);
        return caps;
    }

    private JsonObject buildInitializeParams(String workspace, String rootUri,
                                             JsonObject settingsRoot) {
        JsonObject params = Json.object();
        params.addProperty("processId", ProcessHandle.current().pid());
        JsonObject clientInfo = Json.object();
        clientInfo.addProperty("name", "ReichIDE");
        clientInfo.addProperty("version", EngineInfo.VERSION);
        params.add("clientInfo", clientInfo);
        params.addProperty("locale", "en");
        params.addProperty("rootPath", workspace);
        params.addProperty("rootUri", rootUri);
        JsonArray folders = new JsonArray();
        JsonObject folder = Json.object();
        folder.addProperty("uri", rootUri);
        folder.addProperty("name", Paths.get(workspace).getFileName() != null
                ? Paths.get(workspace).getFileName().toString() : workspace);
        folders.add(folder);
        params.add("workspaceFolders", folders);
        params.add("capabilities", clientCapabilities());
        JsonObject initOptions = Json.object();
        initOptions.add("settings", settingsRoot);
        JsonObject extended = Json.object();
        extended.addProperty("advancedExtractRefactoringSupport", true);
        extended.addProperty("advancedOrganizeImportsSupport", true);
        extended.addProperty("advancedGenerateAccessorsSupport", true);
        extended.addProperty("generateAccessorsPromptSupport", true);
        extended.addProperty("overrideMethodsPromptSupport", true);
        extended.addProperty("hashCodeEqualsPromptSupport", true);
        extended.addProperty("generateToStringPromptSupport", true);
        extended.addProperty("moveRefactoringSupport", true);
        JsonArray inferSelections = new JsonArray();
        inferSelections.add("extract_method");
        inferSelections.add("extract_variable");
        inferSelections.add("extract_constant");
        inferSelections.add("extract_field");
        extended.add("inferSelectionSupport", inferSelections);
        initOptions.add("extendedClientCapabilities", extended);
        params.add("initializationOptions", initOptions);
        return params;
    }
}
