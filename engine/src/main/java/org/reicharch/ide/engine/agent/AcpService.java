/*
 * reichide engine — OpenCode Agent Client Protocol (ACP) service.
 *
 * Responsibility: discover the system `opencode` binary, own the single
 * `opencode acp` child process, perform the ACP initialize/session handshake,
 * and expose the agent to the UI:
 *   agent.discover            {found, installations, opencode?}
 *   agent.start               spawn + initialize + session/new (+ model/mode)
 *   agent.stop                cancel prompt, close stdin, terminate process
 *   agent.newSession          session/new for a fresh chat
 *   agent.listSessions        session/list for the workspace (paginated merge)
 *   agent.loadSession         session/load to resume a saved session + replay
 *   agent.prompt              fire session/prompt asynchronously; updates and
 *                             completion arrive as events
 *   agent.cancel              session/cancel notification
 *   agent.setConfig           session/set_config_option (model/mode/effort)
 *   agent.permissionRespond   answer an agent session/request_permission
 *
 * Events:
 *   agent.update             {session_id, update:<raw ACP update>}
 *   agent.permission.request {request_id, session_id, tool_call, options}
 *   agent.prompt.finished    {session_id, ok, stop_reason?, usage?, error?}
 *   agent.file.written       {path} (fs/write_text_file completed)
 *   agent.log                {level, message}
 *   agent.exited             {message}
 *
 * Client-side ACP methods implemented: fs/read_text_file and
 * fs/write_text_file constrained to real paths inside the workspace (rejects
 * symlink escapes); session/request_permission is held open until the UI
 * answers. Terminal capability is not advertised, so terminal/* methods are
 * rejected with METHOD_NOT_FOUND. All public methods are safe for Dispatcher
 * worker/reader threads; start/stop are serialized by @lock.
 */
package org.reicharch.ide.engine.agent;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonNull;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.EngineInfo;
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
import java.nio.file.StandardOpenOption;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Manages the single `opencode acp` child process and ACP traffic. */
public final class AcpService {
    private static final int PROTOCOL_VERSION = 1;
    private static final int INITIALIZE_TIMEOUT_MS = 20_000;
    private static final int SESSION_TIMEOUT_MS = 30_000;
    private static final int CONFIG_TIMEOUT_MS = 10_000;
    private static final int LIST_TIMEOUT_MS = 10_000;
    private static final int LIST_MAX_PAGES = 10;
    private static final long MAX_READ_BYTES = 16L * 1024 * 1024;

    private final OpencodeDiscovery discovery;
    private final EventSink events;
    private final Object lock = new Object();
    private Active active;
    /** Live child process for emergency shutdown without taking @lock. */
    private volatile Process activeProcess;
    private final Map<String, PendingPermission> pendingPermissions =
            new ConcurrentHashMap<>();

    private static final class Active {
        final Process process;
        final AcpConnection connection;
        final OpencodeInstallation installation;
        final String workspace;
        final String workspaceReal;
        final Thread stderrThread;
        final Deque<String> stderrTail = new ArrayDeque<>();
        final AtomicBoolean promptInFlight = new AtomicBoolean(false);
        volatile String sessionId = "";
        volatile JsonArray configOptions = new JsonArray();
        volatile JsonObject initializeResult = new JsonObject();

        Active(Process process, AcpConnection connection,
               OpencodeInstallation installation, String workspace,
               String workspaceReal, Thread stderrThread) {
            this.process = process;
            this.connection = connection;
            this.installation = installation;
            this.workspace = workspace;
            this.workspaceReal = workspaceReal;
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
                return stderrTail.isEmpty() ? "" : String.join(" | ", stderrTail);
            }
        }
    }

    private static final class PendingPermission {
        final String key;
        final String sessionId;
        final AcpConnection.Responder responder;

        PendingPermission(String key, String sessionId,
                          AcpConnection.Responder responder) {
            this.key = key;
            this.sessionId = sessionId;
            this.responder = responder;
        }
    }

    public AcpService(OpencodeDiscovery discovery, EventSink events) {
        this.discovery = discovery;
        this.events = events;
    }

    /** Report discovered opencode binaries and optionally resolve one. */
    public JsonElement discover(JsonObject params) throws RpcException {
        String requested = Json.stringOr(params, "opencode_binary", "").trim();
        JsonObject result = Json.object();
        if (!requested.isEmpty()) {
            OpencodeInstallation install = discovery.resolve(requested);
            result.addProperty("found", true);
            result.add("opencode", install.toJson());
            return result;
        }
        List<OpencodeInstallation> all = discovery.discover();
        JsonArray array = new JsonArray();
        for (OpencodeInstallation install : all) {
            array.add(install.toJson());
        }
        result.addProperty("found", !all.isEmpty());
        result.add("installations", array);
        if (!all.isEmpty()) {
            result.add("opencode", all.get(0).toJson());
        }
        return result;
    }

    /**
     * Start `opencode acp` in @params.workspace, initialize, create a session
     * and optionally apply model/mode. Optional params: opencode_binary,
     * model, mode, restart. Reuses an existing process for the same workspace
     * unless restart=true.
     */
    public JsonElement start(JsonObject params) throws RpcException {
        String workspace = requireWorkspace(params);
        String requested = Json.stringOr(params, "opencode_binary", "").trim();
        OpencodeInstallation installation = discovery.resolve(requested);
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
            Process process;
            try {
                ProcessBuilder builder = new ProcessBuilder(
                        installation.path(), "acp");
                builder.directory(new File(workspace));
                builder.redirectErrorStream(false);
                process = builder.start();
            } catch (IOException e) {
                throw RpcException.serverError(
                        "Cannot start opencode acp: " + e.getMessage());
            }
            activeProcess = process;
            final Active[] holder = new Active[1];
            Thread stderrThread = new Thread(() -> drainStderr(holder),
                    "reichide-acp-stderr");
            stderrThread.setDaemon(true);
            AcpConnection connection = new AcpConnection(
                    process.getInputStream(), process.getOutputStream(),
                    (method, id, reqParams, responder) ->
                            handleServerRequest(holder[0], method, id,
                                    reqParams, responder),
                    (method, noteParams) ->
                            handleNotification(holder[0], method, noteParams),
                    line -> events.event("agent.log", logData(3, line)),
                    () -> events.event("agent.exited", exitedData(holder[0])));
            String workspaceReal;
            try {
                workspaceReal = Paths.get(workspace).toRealPath().toString();
            } catch (IOException e) {
                workspaceReal = workspace;
            }
            Active server = new Active(process, connection, installation,
                    workspace, workspaceReal, stderrThread);
            holder[0] = server;
            active = server;
            stderrThread.start();
            connection.start();
            try {
                JsonObject clientInfo = Json.object();
                clientInfo.addProperty("name", "ReichIDE");
                clientInfo.addProperty("version", EngineInfo.VERSION);
                JsonObject fs = Json.object();
                fs.addProperty("readTextFile", true);
                fs.addProperty("writeTextFile", true);
                JsonObject caps = Json.object();
                caps.add("fs", fs);
                // Terminal capability is not advertised: opencode executes
                // its own shell tools; terminal/* would be rejected.
                caps.addProperty("terminal", false);
                JsonObject initParams = Json.object();
                initParams.addProperty("protocolVersion", PROTOCOL_VERSION);
                initParams.add("clientCapabilities", caps);
                initParams.add("clientInfo", clientInfo);
                JsonElement initRaw = connection.requestBlocking(
                        "initialize", initParams, INITIALIZE_TIMEOUT_MS);
                if (initRaw == null || !initRaw.isJsonObject()) {
                    throw new AcpException(AcpException.INTERNAL_ERROR,
                            "initialize returned no object");
                }
                server.initializeResult = initRaw.getAsJsonObject().deepCopy();
                createSessionLocked(server);
                String model = Json.stringOr(params, "model", "").trim();
                if (!model.isEmpty()) {
                    applyConfigOption(server, "model", model);
                }
                String mode = Json.stringOr(params, "mode", "").trim();
                if (!mode.isEmpty()) {
                    applyConfigOption(server, "mode", mode);
                }
                return describe(server);
            } catch (AcpException e) {
                String tail = server.stderrSummary();
                stopLocked();
                String message = "opencode acp start failed: " + e.getMessage();
                if (!tail.isEmpty()) {
                    message += " (" + tail + ")";
                }
                throw new RpcException(RpcError.SERVER_ERROR, message);
            } catch (RuntimeException e) {
                stopLocked();
                throw RpcException.serverError(
                        "opencode acp start failed: " + e);
            }
        }
    }

    /** Stop the active ACP process (RPC handler). */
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

    /** Create a fresh ACP session (for the "New Chat" action). */
    public JsonElement newSession(JsonObject params) throws RpcException {
        synchronized (lock) {
            Active server = requireActiveLocked();
            try {
                createSessionLocked(server);
            } catch (AcpException e) {
                throw new RpcException(RpcError.SERVER_ERROR,
                        "ACP session/new failed: " + e.getMessage());
            }
            JsonObject result = Json.object();
            result.addProperty("session_id", server.sessionId);
            result.add("config_options", copyConfigOptions(server));
            return result;
        }
    }

    /**
     * List saved ACP sessions for the active workspace. OpenCode's
     * session/list is cursor-paginated; merge pages (bounded) and return
     * {workspace, sessions:[...]} preserving server ordering.
     */
    public JsonElement listSessions(JsonObject params) throws RpcException {
        Active server = requireActive();
        String cursor = Json.stringOr(params, "cursor", "").trim();
        JsonArray sessions = new JsonArray();
        Set<String> seen = new HashSet<>();
        for (int page = 0; page < LIST_MAX_PAGES; page++) {
            JsonObject request = Json.object();
            request.addProperty("cwd", server.workspace);
            if (!cursor.isEmpty()) {
                request.addProperty("cursor", cursor);
            }
            JsonElement raw;
            try {
                raw = server.connection.requestBlocking("session/list",
                        request, LIST_TIMEOUT_MS);
            } catch (AcpException e) {
                throw new RpcException(RpcError.SERVER_ERROR,
                        "ACP session/list failed: " + e.getMessage());
            }
            if (raw == null || !raw.isJsonObject()) {
                throw RpcException.serverError(
                        "ACP session/list returned no object");
            }
            JsonObject obj = raw.getAsJsonObject();
            JsonArray pageSessions = obj.has("sessions")
                    && obj.get("sessions").isJsonArray()
                    ? obj.getAsJsonArray("sessions") : new JsonArray();
            int added = 0;
            for (JsonElement element : pageSessions) {
                if (element == null || !element.isJsonObject()) {
                    continue;
                }
                JsonObject entry = element.getAsJsonObject();
                String id = Json.stringOr(entry, "sessionId", "").trim();
                if (!id.isEmpty() && seen.add(id)) {
                    sessions.add(element.deepCopy());
                    added++;
                }
            }
            String next = Json.stringOr(obj, "nextCursor", "").trim();
            if (next.isEmpty() || next.equals(cursor) || added == 0) {
                break;
            }
            cursor = next;
        }
        JsonObject result = Json.object();
        result.addProperty("workspace", server.workspace);
        result.add("sessions", sessions);
        return result;
    }

    /**
     * Resume a saved session with session/load. OpenCode replays the
     * conversation as session/update notifications before returning the
     * result, so the UI clears its transcript and renders those updates.
     */
    public JsonElement loadSession(JsonObject params) throws RpcException {
        String sessionId = Json.stringOr(params, "session_id", "").trim();
        if (sessionId.isEmpty()) {
            throw RpcException.invalidParams("session_id is required");
        }
        Active server = requireActive();
        if (!server.promptInFlight.compareAndSet(false, true)) {
            throw new RpcException(RpcError.BUSY,
                    "Stop the running prompt before switching sessions");
        }
        try {
            synchronized (lock) {
                Active current = requireActiveLocked();
                if (current != server) {
                    throw RpcException.serverError("ACP session changed");
                }
                JsonObject request = Json.object();
                request.addProperty("sessionId", sessionId);
                request.addProperty("cwd", current.workspace);
                request.add("mcpServers", new JsonArray());
                JsonElement raw;
                try {
                    raw = current.connection.requestBlocking("session/load",
                            request, SESSION_TIMEOUT_MS);
                } catch (AcpException e) {
                    throw new RpcException(RpcError.SERVER_ERROR,
                            "ACP session/load failed: " + e.getMessage());
                }
                if (raw == null || !raw.isJsonObject()) {
                    throw RpcException.serverError(
                            "ACP session/load returned no object");
                }
                JsonObject obj = raw.getAsJsonObject();
                current.sessionId = sessionId;
                if (obj.has("configOptions")
                        && obj.get("configOptions").isJsonArray()) {
                    current.configOptions =
                            obj.getAsJsonArray("configOptions").deepCopy();
                }
                JsonObject result = Json.object();
                result.addProperty("session_id", current.sessionId);
                result.add("config_options", copyConfigOptions(current));
                return result;
            }
        } finally {
            server.promptInFlight.set(false);
        }
    }

    /**
     * Start a prompt turn. Returns immediately with {started:true,session_id};
     * streaming updates arrive via agent.update and completion via
     * agent.prompt.finished. Only one prompt may run at a time (BUSY).
     * Params: text?, blocks?, context?:[{uri|path, name?, text?, mime_type?}],
     * session_id?.
     */
    public JsonElement prompt(JsonObject params) throws RpcException {
        Active server = requireActive();
        String text = Json.stringOr(params, "text", "");
        JsonArray blocks = new JsonArray();
        if (!text.isEmpty()) {
            JsonObject block = Json.object();
            block.addProperty("type", "text");
            block.addProperty("text", text);
            blocks.add(block);
        }
        if (params.has("blocks") && params.get("blocks").isJsonArray()) {
            for (JsonElement block : params.getAsJsonArray("blocks")) {
                if (block != null && block.isJsonObject()) {
                    blocks.add(block.deepCopy());
                }
            }
        }
        if (params.has("context") && params.get("context").isJsonArray()) {
            for (JsonElement entry : params.getAsJsonArray("context")) {
                if (entry == null || !entry.isJsonObject()) {
                    continue;
                }
                JsonObject ctx = entry.getAsJsonObject();
                String uri = Json.stringOr(ctx, "uri", "").trim();
                String path = Json.stringOr(ctx, "path", "").trim();
                if (uri.isEmpty() && !path.isEmpty()) {
                    try {
                        uri = Paths.get(path).toAbsolutePath().normalize().toUri()
                                .toString();
                    } catch (RuntimeException ignored) {
                        uri = "";
                    }
                }
                if (uri.isEmpty()) {
                    continue;
                }
                String name = Json.stringOr(ctx, "name", "").trim();
                if (name.isEmpty()) {
                    name = uri;
                }
                String embeddedText = Json.stringOr(ctx, "text", "");
                if (!embeddedText.isEmpty()) {
                    JsonObject resource = Json.object();
                    resource.addProperty("uri", uri);
                    String mime = Json.stringOr(ctx, "mime_type", "").trim();
                    if (!mime.isEmpty()) {
                        resource.addProperty("mimeType", mime);
                    }
                    resource.addProperty("text", embeddedText);
                    JsonObject block = Json.object();
                    block.addProperty("type", "resource");
                    block.add("resource", resource);
                    blocks.add(block);
                } else {
                    JsonObject link = Json.object();
                    link.addProperty("type", "resource_link");
                    link.addProperty("uri", uri);
                    link.addProperty("name", name);
                    blocks.add(link);
                }
            }
        }
        if (blocks.size() == 0) {
            throw RpcException.invalidParams(
                    "Prompt requires text, blocks or context");
        }
        if (!server.promptInFlight.compareAndSet(false, true)) {
            throw new RpcException(RpcError.BUSY,
                    "An agent prompt is already running");
        }
        String sessionId = Json.stringOr(params, "session_id",
                server.sessionId).trim();
        if (sessionId.isEmpty()) {
            server.promptInFlight.set(false);
            throw RpcException.serverError("ACP session is not ready");
        }
        JsonObject request = Json.object();
        request.addProperty("sessionId", sessionId);
        request.add("prompt", blocks);
        CompletableFuture<JsonElement> future;
        try {
            future = server.connection.request("session/prompt", request);
        } catch (RuntimeException e) {
            server.promptInFlight.set(false);
            throw RpcException.serverError("Cannot send ACP prompt: " + e);
        }
        future.whenComplete((result, error) -> {
            server.promptInFlight.set(false);
            JsonObject data = Json.object();
            data.addProperty("session_id", sessionId);
            if (error != null) {
                Throwable cause = error;
                if (error instanceof java.util.concurrent.CompletionException
                        && error.getCause() != null) {
                    cause = error.getCause();
                }
                data.addProperty("ok", false);
                if (cause instanceof AcpException acp) {
                    data.addProperty("code", acp.code());
                    data.addProperty("error", acp.getMessage());
                } else {
                    data.addProperty("error", String.valueOf(cause));
                }
            } else {
                data.addProperty("ok", true);
                if (result != null && result.isJsonObject()) {
                    JsonObject obj = result.getAsJsonObject();
                    if (obj.has("stopReason")) {
                        data.addProperty("stop_reason",
                                Json.stringOr(obj, "stopReason", ""));
                    }
                    if (obj.has("usage")) {
                        data.add("usage", obj.get("usage"));
                    }
                }
            }
            events.event("agent.prompt.finished", data);
        });
        JsonObject started = Json.object();
        started.addProperty("started", true);
        started.addProperty("session_id", sessionId);
        return started;
    }

    /** Request cancellation of the active prompt (session/cancel notification). */
    public JsonElement cancel(JsonObject params) throws RpcException {
        Active server = requireActive();
        String sessionId = Json.stringOr(params, "session_id",
                server.sessionId).trim();
        JsonObject request = Json.object();
        request.addProperty("sessionId", sessionId);
        try {
            server.connection.notify("session/cancel", request);
        } catch (AcpException e) {
            throw new RpcException(RpcError.SERVER_ERROR,
                    "Cannot cancel ACP prompt: " + e.getMessage());
        }
        JsonObject result = Json.object();
        result.addProperty("cancelling", true);
        result.addProperty("session_id", sessionId);
        return result;
    }

    /** Apply a config option (model/mode/effort) to the active session. */
    public JsonElement setConfig(JsonObject params) throws RpcException {
        Active server = requireActive();
        String configId = Json.stringOr(params, "config_id", "").trim();
        if (configId.isEmpty()) {
            throw RpcException.invalidParams("config_id is required");
        }
        String value = Json.stringOr(params, "value", "");
        synchronized (lock) {
            Active current = requireActiveLocked();
            if (current != server) {
                throw RpcException.serverError("ACP session changed");
            }
            try {
                applyConfigOption(current, configId, value);
            } catch (AcpException e) {
                throw new RpcException(RpcError.SERVER_ERROR,
                        "ACP set_config_option failed: " + e.getMessage());
            }
            JsonObject result = Json.object();
            result.addProperty("session_id", current.sessionId);
            result.add("config_options", copyConfigOptions(current));
            return result;
        }
    }

    /** Answer a pending session/request_permission from the UI. */
    public JsonElement permissionRespond(JsonObject params) throws RpcException {
        String requestId = Json.stringOr(params, "request_id", "").trim();
        if (requestId.isEmpty()) {
            throw RpcException.invalidParams("request_id is required");
        }
        PendingPermission pending = pendingPermissions.remove(requestId);
        if (pending == null) {
            JsonObject result = Json.object();
            result.addProperty("handled", false);
            return result;
        }
        JsonObject outcome = Json.object();
        if (Json.boolOr(params, "cancelled", false)) {
            outcome.addProperty("outcome", "cancelled");
        } else {
            String optionId = Json.stringOr(params, "option_id", "").trim();
            if (optionId.isEmpty()) {
                pendingPermissions.put(requestId, pending);
                throw RpcException.invalidParams(
                        "option_id is required unless cancelled");
            }
            outcome.addProperty("outcome", "selected");
            outcome.addProperty("optionId", optionId);
        }
        JsonObject result = Json.object();
        result.add("outcome", outcome);
        pending.responder.result(result);
        JsonObject response = Json.object();
        response.addProperty("handled", true);
        return response;
    }

    /** Stop the active ACP process (engine shutdown). */
    public void close() {
        synchronized (lock) {
            stopLocked();
        }
    }

    /** Emergency stop without acquiring @lock (shutdown watchdog). */
    public void abort() {
        Process process = activeProcess;
        if (process != null && process.isAlive()) {
            process.destroyForcibly();
        }
    }

    // ------------------------------------------------------------------
    // Session helpers (lock held)

    private void createSessionLocked(Active server) throws AcpException {
        JsonObject params = Json.object();
        params.addProperty("cwd", server.workspace);
        params.add("mcpServers", new JsonArray());
        JsonElement raw = server.connection.requestBlocking(
                "session/new", params, SESSION_TIMEOUT_MS);
        if (raw == null || !raw.isJsonObject()) {
            throw new AcpException(AcpException.INTERNAL_ERROR,
                    "session/new returned no object");
        }
        JsonObject obj = raw.getAsJsonObject();
        String sessionId = Json.stringOr(obj, "sessionId", "").trim();
        if (sessionId.isEmpty()) {
            throw new AcpException(AcpException.INTERNAL_ERROR,
                    "session/new missing sessionId");
        }
        server.sessionId = sessionId;
        if (obj.has("configOptions")
                && obj.get("configOptions").isJsonArray()) {
            server.configOptions = obj.getAsJsonArray("configOptions").deepCopy();
        } else {
            server.configOptions = new JsonArray();
        }
    }

    private void applyConfigOption(Active server, String configId, String value)
            throws AcpException {
        JsonObject params = Json.object();
        params.addProperty("sessionId", server.sessionId);
        params.addProperty("configId", configId);
        params.addProperty("value", value);
        JsonElement raw = server.connection.requestBlocking(
                "session/set_config_option", params, CONFIG_TIMEOUT_MS);
        if (raw != null && raw.isJsonObject()) {
            JsonObject obj = raw.getAsJsonObject();
            if (obj.has("configOptions")
                    && obj.get("configOptions").isJsonArray()) {
                server.configOptions =
                        obj.getAsJsonArray("configOptions").deepCopy();
            }
        }
    }

    private JsonArray copyConfigOptions(Active server) {
        JsonArray options = server.configOptions;
        return options == null ? new JsonArray() : options.deepCopy();
    }

    private JsonObject describe(Active server) {
        JsonObject result = Json.object();
        result.addProperty("workspace", server.workspace);
        result.add("opencode", server.installation.toJson());
        result.addProperty("session_id", server.sessionId);
        result.add("config_options", copyConfigOptions(server));
        result.addProperty("prompt_in_flight", server.promptInFlight.get());
        JsonObject init = server.initializeResult;
        if (init != null) {
            if (init.has("protocolVersion")) {
                result.addProperty("protocol_version",
                        Json.intOr(init, "protocolVersion", PROTOCOL_VERSION));
            }
            if (init.has("agentCapabilities")) {
                result.add("agent_capabilities", init.get("agentCapabilities"));
            }
            if (init.has("authMethods")) {
                result.add("auth_methods", init.get("authMethods"));
            }
        }
        return result;
    }

    private Active requireActive() throws RpcException {
        synchronized (lock) {
            return requireActiveLocked();
        }
    }

    private Active requireActiveLocked() throws RpcException {
        Active server = active;
        if (server == null || server.process == null
                || !server.process.isAlive()
                || server.connection.isClosed()) {
            throw RpcException.serverError("OpenCode agent is not running");
        }
        return server;
    }

    private static String requireWorkspace(JsonObject params)
            throws RpcException {
        String workspace = Json.stringOr(params, "workspace", "").trim();
        if (workspace.isEmpty()) {
            throw RpcException.invalidParams("workspace is required");
        }
        Path path = Paths.get(workspace).toAbsolutePath().normalize();
        if (!Files.isDirectory(path)) {
            throw RpcException.invalidParams(
                    "Workspace is not a directory: " + workspace);
        }
        return path.toString();
    }

    // ------------------------------------------------------------------
    // ACP server callbacks

    private void handleNotification(Active server, String method,
                                    JsonObject params) {
        if (!"session/update".equals(method)) {
            return;
        }
        JsonObject data = Json.object();
        String sessionId = Json.stringOr(params, "sessionId",
                server == null ? "" : server.sessionId);
        data.addProperty("session_id", sessionId);
        if (params.has("update")) {
            JsonElement update = params.get("update");
            data.add("update", update);
            if (server != null && update != null && update.isJsonObject()) {
                JsonObject upd = update.getAsJsonObject();
                String kind = Json.stringOr(upd, "sessionUpdate", "");
                if ("config_option_update".equals(kind)
                        && upd.has("configOptions")
                        && upd.get("configOptions").isJsonArray()) {
                    server.configOptions =
                            upd.getAsJsonArray("configOptions").deepCopy();
                }
            }
        }
        events.event("agent.update", data);
    }

    private void handleServerRequest(Active server, String method,
                                     JsonElement id, JsonObject params,
                                     AcpConnection.Responder responder)
            throws Exception {
        switch (method) {
        case "session/request_permission": {
            String key = permissionKey(id);
            PendingPermission pending = new PendingPermission(key,
                    Json.stringOr(params, "sessionId", ""), responder);
            pendingPermissions.put(key, pending);
            JsonObject data = Json.object();
            data.addProperty("request_id", key);
            data.addProperty("session_id", pending.sessionId);
            if (params.has("toolCall")) {
                data.add("tool_call", params.get("toolCall"));
            }
            if (params.has("options") && params.get("options").isJsonArray()) {
                data.add("options", params.get("options"));
            } else {
                data.add("options", new JsonArray());
            }
            events.event("agent.permission.request", data);
            return; // answered asynchronously by agent.permissionRespond
        }
        case "fs/read_text_file": {
            if (server == null) {
                throw new AcpException(AcpException.INTERNAL_ERROR,
                        "ACP session is not ready");
            }
            String content = readWorkspaceFile(server,
                    Json.stringOr(params, "path", ""),
                    Json.intOr(params, "line", 0),
                    Json.intOr(params, "limit", 0));
            JsonObject result = Json.object();
            result.addProperty("content", content);
            responder.result(result);
            return;
        }
        case "fs/write_text_file": {
            if (server == null) {
                throw new AcpException(AcpException.INTERNAL_ERROR,
                        "ACP session is not ready");
            }
            Path written = writeWorkspaceFile(server,
                    Json.stringOr(params, "path", ""),
                    Json.stringOr(params, "content", ""));
            JsonObject data = Json.object();
            data.addProperty("path", written.toString());
            events.event("agent.file.written", data);
            responder.result(JsonNull.INSTANCE);
            return;
        }
        default:
            responder.error(AcpException.METHOD_NOT_FOUND,
                    "Unsupported client method: " + method);
        }
    }

    private static String permissionKey(JsonElement id) {
        if (id == null || id.isJsonNull()) {
            return "";
        }
        if (id.isJsonPrimitive() && id.getAsJsonPrimitive().isString()) {
            return id.getAsString();
        }
        return id.toString();
    }

    private void cancelPendingPermissions() {
        if (pendingPermissions.isEmpty()) {
            return;
        }
        List<PendingPermission> all = new ArrayList<>(pendingPermissions.values());
        pendingPermissions.clear();
        JsonObject outcome = Json.object();
        outcome.addProperty("outcome", "cancelled");
        JsonObject result = Json.object();
        result.add("outcome", outcome);
        for (PendingPermission pending : all) {
            try {
                pending.responder.result(result);
            } catch (RuntimeException ignored) {
                // connection may already be closing
            }
        }
    }

    private static String readWorkspaceFile(Active server, String rawPath,
                                            int line, int limit)
            throws AcpException {
        Path path = resolveInsideWorkspace(server, rawPath);
        try {
            long size = Files.size(path);
            if (size > MAX_READ_BYTES) {
                throw new AcpException(AcpException.INVALID_PARAMS,
                        "File too large to return over ACP: " + rawPath);
            }
            String content = Files.readString(path, StandardCharsets.UTF_8);
            if (line <= 0 && limit <= 0) {
                return content;
            }
            String[] lines = content.split("\n", -1);
            int start = Math.max(0, (line > 0 ? line : 1) - 1);
            int end = limit > 0 ? Math.min(lines.length, start + limit)
                    : lines.length;
            StringBuilder selected = new StringBuilder();
            for (int i = start; i < end; i++) {
                if (selected.length() > 0) {
                    selected.append('\n');
                }
                selected.append(lines[i]);
            }
            return selected.toString();
        } catch (IOException e) {
            throw new AcpException(AcpException.INTERNAL_ERROR,
                    "Cannot read " + rawPath + ": " + e.getMessage());
        }
    }

    private static Path writeWorkspaceFile(Active server, String rawPath,
                                           String content) throws AcpException {
        Path path = resolveInsideWorkspace(server, rawPath);
        try {
            Path parent = path.getParent();
            if (parent != null) {
                Files.createDirectories(parent);
            }
            Files.writeString(path, content, StandardCharsets.UTF_8,
                    StandardOpenOption.CREATE, StandardOpenOption.TRUNCATE_EXISTING,
                    StandardOpenOption.WRITE);
            return path;
        } catch (IOException e) {
            throw new AcpException(AcpException.INTERNAL_ERROR,
                    "Cannot write " + rawPath + ": " + e.getMessage());
        }
    }

    /**
     * Resolve @rawPath to a real path inside the workspace. Existing paths
     * and existing ancestors are resolved through symlinks so a link inside
     * the workspace pointing outside is rejected for both reads and writes.
     */
    private static Path resolveInsideWorkspace(Active server, String rawPath)
            throws AcpException {
        if (rawPath == null || rawPath.trim().isEmpty()) {
            throw new AcpException(AcpException.INVALID_PARAMS,
                    "path is required");
        }
        Path workspaceReal = Paths.get(server.workspaceReal);
        try {
            Path raw = Paths.get(rawPath);
            if (!raw.isAbsolute()) {
                raw = Paths.get(server.workspace).resolve(raw);
            }
            Path normalized = raw.normalize();
            Path target;
            if (Files.exists(normalized)) {
                target = normalized.toRealPath();
            } else {
                Path ancestor = normalized;
                List<Path> tail = new ArrayList<>();
                while (ancestor != null && !Files.exists(ancestor)) {
                    Path name = ancestor.getFileName();
                    if (name == null) {
                        break;
                    }
                    tail.add(0, name);
                    ancestor = ancestor.getParent();
                }
                if (ancestor == null || !Files.exists(ancestor)) {
                    throw new AcpException(AcpException.INVALID_PARAMS,
                            "Path has no existing parent: " + rawPath);
                }
                target = ancestor.toRealPath();
                for (Path part : tail) {
                    target = target.resolve(part);
                }
                target = target.normalize();
            }
            if (!target.startsWith(workspaceReal)) {
                throw new AcpException(AcpException.INVALID_PARAMS,
                        "Path is outside the workspace: " + rawPath);
            }
            return target;
        } catch (IOException | java.nio.file.InvalidPathException e) {
            throw new AcpException(AcpException.INVALID_PARAMS,
                    "Invalid path: " + rawPath);
        }
    }

    // ------------------------------------------------------------------
    // Lifecycle helpers

    private void stopLocked() {
        Active server = active;
        if (server == null) {
            return;
        }
        active = null;
        cancelPendingPermissions();
        try {
            if (!server.connection.isClosed() && server.process.isAlive()
                    && server.promptInFlight.get()) {
                try {
                    JsonObject cancel = Json.object();
                    cancel.addProperty("sessionId", server.sessionId);
                    server.connection.notify("session/cancel", cancel);
                } catch (AcpException ignored) {
                    // best effort; process is about to stop
                }
            }
        } finally {
            server.connection.close();
            if (activeProcess == server.process) {
                activeProcess = null;
            }
            // Closing stdin is ACP's clean process-exit path.
            try {
                server.process.getOutputStream().close();
            } catch (IOException ignored) {
                // already closed
            }
            try {
                if (!server.process.waitFor(2, TimeUnit.SECONDS)) {
                    server.process.destroy();
                    if (!server.process.waitFor(1, TimeUnit.SECONDS)) {
                        server.process.destroyForcibly();
                        server.process.waitFor(500, TimeUnit.MILLISECONDS);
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
        }
    }

    private void drainStderr(Active[] holder) {
        while (holder[0] == null) {
            Thread.onSpinWait();
        }
        Active server = holder[0];
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                server.process.getErrorStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                server.rememberStderr(line);
                events.event("agent.log", logData(3, line));
            }
        } catch (IOException ignored) {
            // process closed
        }
    }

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
}
