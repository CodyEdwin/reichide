/*
 * reichide engine — JDWP debugger backed by JDI.
 *
 * Responsibility: launch a Java main class through the JDI
 * CommandLineLaunch connector with debugging enabled, install deferred line
 * breakpoints (with optional simple conditions), surface suspension state
 * (stack, locals, threads), and implement resume/suspend/step/evaluate/
 * disconnect. Process stdout/stderr are streamed as `debug.output` events;
 * state transitions emit `debug.started`, `debug.suspended`,
 * `debug.terminated`.
 */
package org.reicharch.ide.engine.debug;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.sun.jdi.AbsentInformationException;
import com.sun.jdi.BooleanValue;
import com.sun.jdi.Bootstrap;
import com.sun.jdi.ClassType;
import com.sun.jdi.Field;
import com.sun.jdi.FloatValue;
import com.sun.jdi.IntegerValue;
import com.sun.jdi.LocalVariable;
import com.sun.jdi.Location;
import com.sun.jdi.LongValue;
import com.sun.jdi.ObjectReference;
import com.sun.jdi.PrimitiveValue;
import com.sun.jdi.ReferenceType;
import com.sun.jdi.ShortValue;
import com.sun.jdi.StackFrame;
import com.sun.jdi.StringReference;
import com.sun.jdi.ThreadReference;
import com.sun.jdi.VMDisconnectedException;
import com.sun.jdi.Value;
import com.sun.jdi.VirtualMachine;
import com.sun.jdi.ArrayReference;
import com.sun.jdi.ByteValue;
import com.sun.jdi.CharValue;
import com.sun.jdi.DoubleValue;
import com.sun.jdi.event.BreakpointEvent;
import com.sun.jdi.event.ClassPrepareEvent;
import com.sun.jdi.event.Event;
import com.sun.jdi.event.EventSet;
import com.sun.jdi.event.ExceptionEvent;
import com.sun.jdi.event.StepEvent;
import com.sun.jdi.event.VMDeathEvent;
import com.sun.jdi.event.VMDisconnectEvent;
import com.sun.jdi.event.VMStartEvent;
import com.sun.jdi.request.BreakpointRequest;
import com.sun.jdi.request.ClassPrepareRequest;
import com.sun.jdi.request.EventRequest;
import com.sun.jdi.request.EventRequestManager;
import com.sun.jdi.request.ExceptionRequest;
import com.sun.jdi.request.StepRequest;
import com.sun.jdi.connect.AttachingConnector;
import com.sun.jdi.connect.Connector;
import com.sun.jdi.connect.LaunchingConnector;

import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.RpcError;
import org.reicharch.ide.engine.protocol.RpcException;
import org.reicharch.ide.engine.util.Argv;
import org.reicharch.ide.engine.util.Json;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.concurrent.TimeUnit;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;

/** Single active JDI debugging session. */
public final class DebugService implements AutoCloseable {
    private final EventSink events;
    private final Object lock = new Object();
    private final AtomicLong nextBreakpointId = new AtomicLong(1);
    private Session session;

    private static final class BreakpointSpec {
        final long id;
        final String className;
        final int line;
        final String condition;
        BreakpointRequest request;
        int hitCount;

        BreakpointSpec(long id, String className, int line, String condition) {
            this.id = id;
            this.className = className;
            this.line = line;
            this.condition = condition == null ? "" : condition.trim();
        }
    }

    private static final class Session {
        VirtualMachine vm;
        Process process;
        EventRequestManager erm;
        Thread eventThread;
        Thread outThread;
        Thread errThread;
        final AtomicBoolean terminated = new AtomicBoolean(false);
        volatile boolean suspended;
        volatile EventSet suspendSet;
        volatile ThreadReference currentThread;
        volatile BreakpointSpec currentBreakpoint;
        volatile String suspendReason;
        volatile StepRequest activeStep;
        volatile ExceptionRequest exceptionRequest;
        final List<BreakpointSpec> breakpoints = new ArrayList<>();
        final Map<Long, BreakpointSpec> breakpointsByRequest = new ConcurrentHashMap<>();
        final Map<String, List<BreakpointSpec>> pending = new ConcurrentHashMap<>();
        final List<ClassPrepareRequest> prepareRequests = new ArrayList<>();
    }

    public DebugService(EventSink events) {
        this.events = events;
    }

    private JsonObject ok() {
        JsonObject result = new JsonObject();
        result.addProperty("ok", true);
        return result;
    }

    private static JsonObject data(String message) {
        JsonObject obj = Json.object();
        obj.addProperty("message", message == null ? "" : message);
        return obj;
    }

    public JsonElement launch(JsonObject params) throws RpcException {
        String workspace = Json.stringOr(params, "workspace", "").trim();
        String mainClass = Json.stringOr(params, "main_class", "").trim();
        if (workspace.isEmpty() || !Files.isDirectory(Paths.get(workspace))) {
            throw RpcException.invalidParams("workspace directory is required");
        }
        if (mainClass.isEmpty()) {
            throw RpcException.invalidParams("main_class is required");
        }
        String classpath = classpathString(params, workspace);
        String programArgs = Json.stringOr(params, "args", "");
        String vmArgs = Json.stringOr(params, "vm_args", "");
        String javaHome = Json.stringOr(params, "java_home", "").trim();
        String workingDir = Json.stringOr(params, "working_dir", "").trim();
        if (workingDir.isEmpty()) {
            workingDir = workspace;
        }
        if (!Files.isDirectory(Paths.get(workingDir))) {
            throw RpcException.invalidParams(
                    "working directory does not exist: " + workingDir);
        }
        close();

        String javaExe = javaHome.isEmpty()
                ? Paths.get(System.getProperty("java.home"), "bin", "java").toString()
                : Paths.get(javaHome, "bin", "java").toString();
        if (!Files.isExecutable(Paths.get(javaExe))) {
            throw RpcException.invalidParams("Java executable not found: " + javaExe);
        }
        int port;
        try (ServerSocket socket = new ServerSocket(0, 1,
                InetAddress.getByName("127.0.0.1"))) {
            port = socket.getLocalPort();
        } catch (IOException e) {
            throw RpcException.serverError(
                    "Cannot reserve JDWP port: " + e.getMessage());
        }

        List<String> command = new ArrayList<>();
        command.add(javaExe);
        command.add("-agentlib:jdwp=transport=dt_socket,server=y,suspend=y,"
                + "address=127.0.0.1:" + port);
        try {
            command.addAll(Argv.split(vmArgs));
            if (!classpath.isEmpty()) {
                command.add("-classpath");
                command.add(classpath);
            }
            command.add(mainClass);
            command.addAll(Argv.split(programArgs));
        } catch (IllegalArgumentException e) {
            throw RpcException.invalidParams("arguments: " + e.getMessage());
        }

        ProcessBuilder builder = new ProcessBuilder(command);
        builder.directory(new File(workingDir));
        if (params.has("env") && params.get("env").isJsonObject()) {
            for (Map.Entry<String, JsonElement> entry
                    : params.getAsJsonObject("env").entrySet()) {
                if (entry.getValue().isJsonPrimitive()) {
                    builder.environment().put(entry.getKey(),
                            entry.getValue().getAsString());
                }
            }
        }
        Process process;
        try {
            process = builder.start();
        } catch (IOException e) {
            throw RpcException.serverError(
                    "Cannot launch debuggee: " + (e.getMessage() == null
                            ? e.getClass().getSimpleName() : e.getMessage()));
        }

        AttachingConnector connector = null;
        for (AttachingConnector candidate
                : Bootstrap.virtualMachineManager().attachingConnectors()) {
            if ("com.sun.jdi.SocketAttach".equals(candidate.name())) {
                connector = candidate;
                break;
            }
        }
        if (connector == null) {
            process.destroyForcibly();
            throw RpcException.serverError("JDWP socket attaching connector unavailable");
        }
        VirtualMachine vm = null;
        Exception lastError = null;
        for (int attempt = 0; attempt < 120; attempt++) {
            if (!process.isAlive()) {
                String output = drainProcessOutput(process);
                throw RpcException.serverError(
                        "Debuggee exited before attaching (exit "
                                + process.exitValue() + ")"
                                + (output.isEmpty() ? "" : ": " + output));
            }
            Map<String, Connector.Argument> arguments = connector.defaultArguments();
            if (arguments.containsKey("hostname")) {
                arguments.get("hostname").setValue("127.0.0.1");
            }
            if (arguments.containsKey("port")) {
                arguments.get("port").setValue(String.valueOf(port));
            }
            if (arguments.containsKey("timeout")) {
                arguments.get("timeout").setValue("500");
            }
            try {
                vm = connector.attach(arguments);
                break;
            } catch (Exception e) {
                lastError = e;
                try {
                    Thread.sleep(100);
                } catch (InterruptedException ie) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
        }
        if (vm == null) {
            if (process.isAlive()) {
                process.destroyForcibly();
            }
            String output = drainProcessOutput(process);
            String detail = lastError == null ? "" : lastError.getMessage();
            if (output.length() > 0) {
                detail = detail.isEmpty() ? output : detail + ": " + output;
            }
            throw RpcException.serverError("Cannot attach debugger to launched JVM: "
                    + (detail.isEmpty() ? "timeout" : detail));
        }

        Session s = new Session();
        s.vm = vm;
        s.process = process;
        s.erm = vm.eventRequestManager();
        synchronized (lock) {
            session = s;
        }

        ClassPrepareRequest prepare = s.erm.createClassPrepareRequest();
        prepare.setSuspendPolicy(EventRequest.SUSPEND_ALL);
        prepare.enable();
        s.prepareRequests.add(prepare);

        JsonObject started = Json.object();
        started.addProperty("started", true);
        started.addProperty("main_class", mainClass);
        started.addProperty("working_dir", workingDir);
        started.add("process", data(""));
        events.event("debug.started", started);

        s.outThread = startOutputPump(s, s.process.getInputStream(), "stdout");
        s.errThread = startOutputPump(s, s.process.getErrorStream(), "stderr");
        s.eventThread = new Thread(() -> eventLoop(s), "reichide-debug-events");
        s.eventThread.setDaemon(true);
        s.eventThread.start();
        /* Give the client a short window to install breakpoints before the
         * suspended-at-startup JVM is allowed to run main(). */
        Thread resumeThread = new Thread(() -> {
            try {
                Thread.sleep(250);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
            if (!s.terminated.get() && s.vm != null) {
                try {
                    s.vm.resume();
                } catch (Exception ignored) {
                    // already running or disconnected
                }
            }
        }, "reichide-debug-resume");
        resumeThread.setDaemon(true);
        resumeThread.start();
        return started;
    }

    private static String drainProcessOutput(Process process) {
        try {
            if (!process.waitFor(500, TimeUnit.MILLISECONDS)) {
                process.destroyForcibly();
            }
            String out = new String(process.getInputStream().readAllBytes(),
                    StandardCharsets.UTF_8).trim();
            String err = new String(process.getErrorStream().readAllBytes(),
                    StandardCharsets.UTF_8).trim();
            if (out.isEmpty()) {
                return err;
            }
            if (err.isEmpty()) {
                return out;
            }
            return out + "\n" + err;
        } catch (Exception e) {
            return "";
        }
    }

    /** Attach to a running JVM's JDWP socket. Params: host?, port. */
    public JsonElement attach(JsonObject params) throws RpcException {
        String host = Json.stringOr(params, "host", "127.0.0.1").trim();
        int port = Json.intOr(params, "port", 0);
        if (host.isEmpty() || port <= 0 || port > 65535) {
            throw RpcException.invalidParams("host and a valid port are required");
        }
        close();
        AttachingConnector connector = null;
        for (AttachingConnector candidate
                : Bootstrap.virtualMachineManager().attachingConnectors()) {
            if ("com.sun.jdi.SocketAttach".equals(candidate.name())) {
                connector = candidate;
                break;
            }
        }
        if (connector == null) {
            throw RpcException.serverError("JDWP socket attaching connector unavailable");
        }
        Map<String, Connector.Argument> arguments = connector.defaultArguments();
        if (arguments.containsKey("hostname")) {
            arguments.get("hostname").setValue(host);
        }
        if (arguments.containsKey("port")) {
            arguments.get("port").setValue(String.valueOf(port));
        }
        if (arguments.containsKey("timeout")) {
            arguments.get("timeout").setValue("5000");
        }
        VirtualMachine vm;
        try {
            vm = connector.attach(arguments);
        } catch (Exception e) {
            throw RpcException.serverError(
                    "Cannot attach debugger: " + (e.getMessage() == null
                            ? e.getClass().getSimpleName() : e.getMessage()));
        }
        Session s = new Session();
        s.vm = vm;
        s.process = null;
        s.erm = vm.eventRequestManager();
        synchronized (lock) {
            session = s;
        }
        ClassPrepareRequest prepare = s.erm.createClassPrepareRequest();
        prepare.setSuspendPolicy(EventRequest.SUSPEND_ALL);
        prepare.enable();
        s.prepareRequests.add(prepare);

        JsonObject started = Json.object();
        started.addProperty("started", true);
        started.addProperty("attached", true);
        started.addProperty("host", host);
        started.addProperty("port", port);
        events.event("debug.started", started);
        s.eventThread = new Thread(() -> eventLoop(s), "reichide-debug-events");
        s.eventThread.setDaemon(true);
        s.eventThread.start();
        // Resume the target if JDWP attached it in a suspended state; ignore
        // errors when the VM is already running. Callers can pass
        // resume=false to install breakpoints before resuming.
        if (Json.boolOr(params, "resume", true)) {
            try {
                s.vm.resume();
            } catch (Exception ignored) {
                // already running or unsupported state
            }
        }
        return started;
    }

    private static String quoteOption(String value) {
        return "\"" + value.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
    }

    /**
     * Accept `classpath` as an array of entries or a path-separator joined
     * string; relative entries are resolved against @workspace.
     */
    private static String classpathString(JsonObject params, String workspace) {
        List<String> entries = new ArrayList<>();
        if (params.has("classpath")) {
            JsonElement cp = params.get("classpath");
            if (cp.isJsonArray()) {
                for (JsonElement e : cp.getAsJsonArray()) {
                    if (e.isJsonPrimitive()) {
                        entries.add(e.getAsString());
                    }
                }
            } else if (cp.isJsonPrimitive()) {
                for (String part : cp.getAsString().split(java.io.File.pathSeparator)) {
                    if (!part.isEmpty()) {
                        entries.add(part);
                    }
                }
            }
        }
        StringBuilder out = new StringBuilder();
        for (String entry : entries) {
            Path p = Paths.get(entry);
            if (!p.isAbsolute()) {
                p = Paths.get(workspace).resolve(entry);
            }
            if (out.length() > 0) {
                out.append(java.io.File.pathSeparatorChar);
            }
            out.append(p.normalize());
        }
        return out.toString();
    }

    private Thread startOutputPump(Session s, InputStream stream, String name) {
        Thread t = new Thread(() -> {
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(stream, StandardCharsets.UTF_8))) {
                String line;
                while ((line = reader.readLine()) != null) {
                    JsonObject ev = Json.object();
                    ev.addProperty("stream", name);
                    ev.addProperty("line", line);
                    events.event("debug.output", ev);
                }
            } catch (Exception ignored) {
                // stream closed
            }
        }, "reichide-debug-" + name);
        t.setDaemon(true);
        t.start();
        return t;
    }

    private void eventLoop(Session s) {
        try {
            while (!s.terminated.get()) {
                EventSet set;
                try {
                    set = s.vm.eventQueue().remove();
                } catch (VMDisconnectedException e) {
                    break;
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                } catch (RuntimeException e) {
                    if (s.terminated.get()) {
                        break;
                    }
                    continue;
                }
                boolean resume = true;
                for (Event event : set) {
                    if (event instanceof VMStartEvent) {
                        /* Keep the VM suspended; launch() schedules a short
                         * delayed resume so breakpoints can be installed, and
                         * attach() resumes explicitly when requested. */
                        resume = false;
                    } else if (event instanceof ClassPrepareEvent cpe) {
                        installPendingForClass(s, cpe.referenceType());
                        resume = true;
                    } else if (event instanceof BreakpointEvent be) {
                        BreakpointSpec spec = s.breakpointsByRequest.get(
                                be.request().getProperty("rh-id") instanceof Long
                                        ? (Long) be.request().getProperty("rh-id")
                                        : -1L);
                        if (spec != null) {
                            spec.hitCount++;
                        }
                        if (spec != null && !spec.condition.isEmpty()) {
                            Boolean cond = Boolean.TRUE;
                            try {
                                StackFrame frame = be.thread().frame(0);
                                cond = evaluateCondition(be.thread(), frame,
                                        spec.condition);
                            } catch (Exception ignored) {
                                cond = Boolean.TRUE;
                            }
                            if (Boolean.FALSE.equals(cond)) {
                                resume = true;
                                continue;
                            }
                        }
                        s.suspendSet = set;
                        s.currentThread = be.thread();
                        s.currentBreakpoint = spec;
                        s.suspendReason = "breakpoint";
                        s.suspended = true;
                        emitSuspended(s, "breakpoint", spec,
                                locationSourceName(be.location()), be.location().lineNumber());
                        resume = false;
                        break;
                    } else if (event instanceof StepEvent se) {
                        s.suspendSet = set;
                        s.currentThread = se.thread();
                        s.currentBreakpoint = null;
                        s.suspendReason = "step";
                        s.suspended = true;
                        deleteStepRequest(s);
                        emitSuspended(s, "step", null,
                                locationSourceName(se.location()), se.location().lineNumber());
                        resume = false;
                        break;
                    } else if (event instanceof ExceptionEvent ee) {
                        s.suspendSet = set;
                        s.currentThread = ee.thread();
                        s.currentBreakpoint = null;
                        s.suspendReason = "exception";
                        s.suspended = true;
                        JsonObject extra = emitSuspended(s, "exception", null,
                                locationSourceName(ee.location()), ee.location().lineNumber());
                        extra.addProperty("exception", ee.exception().referenceType().name());
                        events.event("debug.exception", extra);
                        resume = false;
                        break;
                    } else if (event instanceof VMDeathEvent ||
                               event instanceof VMDisconnectEvent) {
                        resume = false;
                        markTerminated(s);
                        break;
                    }
                }
                if (resume && !s.terminated.get()) {
                    try {
                        set.resume();
                    } catch (VMDisconnectedException ignored) {
                        break;
                    } catch (RuntimeException ignored) {
                        // event set may already be resumed/deleted
                    }
                }
            }
        } finally {
            markTerminated(s);
        }
    }

    private JsonObject emitSuspended(Session s, String reason, BreakpointSpec spec,
                                     String file, int line) {
        JsonObject ev = Json.object();
        ev.addProperty("reason", reason);
        ev.addProperty("file", file == null ? "" : file);
        ev.addProperty("line", line);
        ThreadReference thread = s.currentThread;
        if (thread != null) {
            ev.addProperty("thread_id", thread.uniqueID());
            ev.addProperty("thread_name", thread.name());
        }
        if (spec != null) {
            JsonObject bp = Json.object();
            bp.addProperty("id", spec.id);
            bp.addProperty("class_name", spec.className);
            bp.addProperty("line", spec.line);
            bp.addProperty("hit_count", spec.hitCount);
            ev.add("breakpoint", bp);
        }
        ev.add("stack", stackArray(thread));
        ev.add("variables", variablesArray(thread));
        events.event("debug.suspended", ev);
        return ev;
    }

    private void deleteStepRequest(Session s) {
        StepRequest step = s.activeStep;
        if (step != null) {
            try {
                s.erm.deleteEventRequest(step);
            } catch (RuntimeException ignored) {
                // already deleted
            }
            s.activeStep = null;
        }
    }

    private void installPendingForClass(Session s, ReferenceType type) {
        List<BreakpointSpec> specs = s.pending.remove(type.name());
        if (specs == null) {
            return;
        }
        for (BreakpointSpec spec : specs) {
            try {
                installBreakpoint(s, type, spec);
            } catch (Exception ignored) {
                // class may not have executable line (e.g. comments)
            }
        }
    }

    private boolean installBreakpoint(Session s, ReferenceType type,
                                      BreakpointSpec spec) throws Exception {
        Location location = null;
        for (Location loc : type.allLineLocations()) {
            if (loc.lineNumber() == spec.line) {
                location = loc;
                break;
            }
        }
        if (location == null) {
            return false;
        }
        BreakpointRequest request = s.erm.createBreakpointRequest(location);
        request.setSuspendPolicy(EventRequest.SUSPEND_ALL);
        request.putProperty("rh-id", spec.id);
        request.enable();
        spec.request = request;
        s.breakpointsByRequest.put(spec.id, spec);
        return true;
    }

    private BreakpointSpec addBreakpoint(Session s, String className, int line,
                                         String condition) throws Exception {
        BreakpointSpec spec = new BreakpointSpec(nextBreakpointId.getAndIncrement(),
                className, line, condition);
        s.breakpoints.add(spec);
        List<ReferenceType> loaded = s.vm.classesByName(className);
        boolean installed = false;
        for (ReferenceType type : loaded) {
            installed = installBreakpoint(s, type, spec);
            if (installed) {
                break;
            }
        }
        if (!installed) {
            s.pending.computeIfAbsent(className, k -> new ArrayList<>()).add(spec);
        }
        return spec;
    }

    private Session requireSessionSuspended() throws RpcException {
        Session s;
        synchronized (lock) {
            s = session;
        }
        if (s == null || s.terminated.get()) {
            throw new RpcException(RpcError.SERVER_ERROR, "No active debug session");
        }
        if (!s.suspended || s.currentThread == null) {
            throw new RpcException(RpcError.SERVER_ERROR, "Debuggee is not suspended");
        }
        return s;
    }

    public JsonElement setBreakpoint(JsonObject params) throws RpcException {
        Session s = requireActive();
        String className = Json.stringOr(params, "class_name", "").trim();
        int line = Json.intOr(params, "line", 0);
        String condition = Json.stringOr(params, "condition", "");
        if (className.isEmpty() || line <= 0) {
            throw RpcException.invalidParams("class_name and line are required");
        }
        synchronized (lock) {
            try {
                BreakpointSpec spec = addBreakpoint(s, className, line, condition);
                JsonObject result = ok();
                result.addProperty("id", spec.id);
                result.addProperty("class_name", spec.className);
                result.addProperty("line", spec.line);
                return result;
            } catch (Exception e) {
                throw RpcException.serverError("Cannot set breakpoint: " + e.getMessage());
            }
        }
    }

    public JsonElement removeBreakpoint(JsonObject params) throws RpcException {
        Session s = requireActive();
        long id = Json.intOr(params, "id", 0);
        String className = Json.stringOr(params, "class_name", "");
        int line = Json.intOr(params, "line", 0);
        synchronized (lock) {
            boolean removed = false;
            for (BreakpointSpec spec : new ArrayList<>(s.breakpoints)) {
                if ((id > 0 && spec.id == id) ||
                    (id == 0 && spec.className.equals(className) && spec.line == line)) {
                    s.breakpoints.remove(spec);
                    s.breakpointsByRequest.remove(spec.id);
                    List<BreakpointSpec> pending = s.pending.get(spec.className);
                    if (pending != null) {
                        pending.remove(spec);
                    }
                    if (spec.request != null) {
                        try {
                            s.erm.deleteEventRequest(spec.request);
                        } catch (RuntimeException ignored) {
                            // already deleted
                        }
                    }
                    removed = true;
                }
            }
            JsonObject result = ok();
            result.addProperty("removed", removed);
            return result;
        }
    }

    public JsonElement listBreakpoints(JsonObject params) throws RpcException {
        Session s = requireActive();
        JsonArray arr = new JsonArray();
        synchronized (lock) {
            for (BreakpointSpec spec : s.breakpoints) {
                JsonObject b = Json.object();
                b.addProperty("id", spec.id);
                b.addProperty("class_name", spec.className);
                b.addProperty("line", spec.line);
                b.addProperty("installed", spec.request != null);
                b.addProperty("hit_count", spec.hitCount);
                arr.add(b);
            }
        }
        JsonObject result = ok();
        result.add("breakpoints", arr);
        return result;
    }

    public JsonElement setExceptionBreakpoint(JsonObject params) throws RpcException {
        Session s = requireActive();
        boolean enabled = Json.boolOr(params, "enabled", true);
        boolean caught = Json.boolOr(params, "caught", false);
        boolean uncaught = Json.boolOr(params, "uncaught", true);
        synchronized (lock) {
            if (s.exceptionRequest != null) {
                try {
                    s.erm.deleteEventRequest(s.exceptionRequest);
                } catch (RuntimeException ignored) {
                    // ignore
                }
                s.exceptionRequest = null;
            }
            if (enabled) {
                ExceptionRequest req = s.erm.createExceptionRequest(null, caught, uncaught);
                req.setSuspendPolicy(EventRequest.SUSPEND_ALL);
                req.enable();
                s.exceptionRequest = req;
            }
            return ok();
        }
    }

    public JsonElement resume(JsonObject params) throws RpcException {
        Session s = requireActive();
        boolean wasSuspended = s.suspended;
        s.suspended = false;
        EventSet set = s.suspendSet;
        s.suspendSet = null;
        s.currentThread = null;
        if (wasSuspended) {
            try {
                if (set != null) {
                    set.resume();
                } else {
                    s.vm.resume();
                }
            } catch (RuntimeException e) {
                throw RpcException.serverError("Cannot resume: " + e.getMessage());
            }
        }
        JsonObject result = ok();
        result.addProperty("resumed", wasSuspended);
        return result;
    }

    public JsonElement suspend(JsonObject params) throws RpcException {
        Session s = requireActive();
        try {
            if (!s.suspended) {
                // Suspend all and wait for VM to acknowledge via suspend count.
                s.vm.suspend();
                s.suspended = true;
                List<ThreadReference> threads = s.vm.allThreads();
                ThreadReference chosen = null;
                for (ThreadReference t : threads) {
                    if (t.isSuspended() && !t.name().startsWith("Reference Handler")
                            && !t.name().startsWith("Finalizer")
                            && !t.name().startsWith("Signal Dispatcher")) {
                        chosen = t;
                        break;
                    }
                }
                s.currentThread = chosen;
                if (chosen != null) {
                    StackFrame top = chosen.frame(0);
                    emitSuspended(s, "suspend", null, sourceName(top),
                            top.location().lineNumber());
                }
            }
            return ok();
        } catch (Exception e) {
            throw RpcException.serverError("Cannot suspend: " + e.getMessage());
        }
    }

    public JsonElement step(JsonObject params) throws RpcException {
        Session s = requireSessionSuspended();
        String kind = Json.stringOr(params, "kind", "over");
        int size = StepRequest.STEP_LINE;
        if ("min".equals(kind)) {
            size = StepRequest.STEP_MIN;
        }
        int depth;
        if ("into".equals(kind)) {
            depth = StepRequest.STEP_INTO;
        } else if ("out".equals(kind)) {
            depth = StepRequest.STEP_OUT;
        } else {
            depth = StepRequest.STEP_OVER;
        }
        synchronized (lock) {
            deleteStepRequest(s);
            StepRequest request = s.erm.createStepRequest(s.currentThread, size, depth);
            request.setSuspendPolicy(EventRequest.SUSPEND_ALL);
            request.enable();
            s.activeStep = request;
            s.suspended = false;
            EventSet set = s.suspendSet;
            s.suspendSet = null;
            s.currentThread = null;
            try {
                if (set != null) {
                    set.resume();
                } else {
                    s.vm.resume();
                }
            } catch (RuntimeException e) {
                throw RpcException.serverError("Cannot step: " + e.getMessage());
            }
            return ok();
        }
    }

    public JsonElement stack(JsonObject params) throws RpcException {
        Session s = requireSessionSuspended();
        JsonObject result = ok();
        result.add("stack", stackArray(s.currentThread));
        return result;
    }

    private static String locationSourceName(Location loc) {
        try {
            return loc == null ? "" : loc.sourceName();
        } catch (Exception e) {
            return "";
        }
    }

    private static String sourceName(StackFrame frame) {
        try {
            return locationSourceName(frame.location());
        } catch (Exception e) {
            return "";
        }
    }

    private static String sourceName(ThreadReference thread) {
        try {
            return locationSourceName(thread.frame(0).location());
        } catch (Exception e) {
            return "";
        }
    }

    private JsonArray stackArray(ThreadReference thread) {
        JsonArray array = new JsonArray();
        if (thread == null) {
            return array;
        }
        try {
            List<StackFrame> frames = thread.frames();
            int limit = Math.min(frames.size(), 80);
            for (int i = 0; i < limit; i++) {
                StackFrame frame = frames.get(i);
                Location loc = frame.location();
                JsonObject f = Json.object();
                f.addProperty("index", i);
                f.addProperty("class_name", loc.declaringType().name());
                f.addProperty("method", loc.method().name());
                f.addProperty("file", sourceName(frame));
                f.addProperty("line", loc.lineNumber() >= 0 ? loc.lineNumber() : 0);
                array.add(f);
            }
        } catch (Exception ignored) {
            // thread changed or collected
        }
        return array;
    }

    private JsonArray variablesArray(ThreadReference thread) {
        return variablesArray(thread, 0);
    }

    private JsonArray variablesArray(ThreadReference thread, int frameIndex) {
        JsonArray array = new JsonArray();
        if (thread == null) {
            return array;
        }
        try {
            StackFrame frame = thread.frame(Math.max(0, frameIndex));
            Map<LocalVariable, Value> values = frame.getValues(frame.visibleVariables());
            for (Map.Entry<LocalVariable, Value> entry : values.entrySet()) {
                LocalVariable var = entry.getKey();
                JsonObject v = Json.object();
                v.addProperty("name", var.name());
                v.addProperty("type", var.typeName());
                v.addProperty("value", formatValue(entry.getValue()));
                array.add(v);
            }
        } catch (AbsentInformationException ignored) {
            // compiled without debug info
        } catch (Exception ignored) {
        }
        return array;
    }

    public JsonElement variables(JsonObject params) throws RpcException {
        Session s = requireSessionSuspended();
        int frameIndex = Json.intOr(params, "frame", 0);
        JsonObject result = ok();
        result.add("variables", variablesArray(s.currentThread, Math.max(0, frameIndex)));
        return result;
    }

    public JsonElement threads(JsonObject params) throws RpcException {
        Session s = requireActive();
        JsonArray array = new JsonArray();
        try {
            for (ThreadReference t : s.vm.allThreads()) {
                JsonObject obj = Json.object();
                obj.addProperty("id", t.uniqueID());
                obj.addProperty("name", t.name());
                obj.addProperty("status", t.status());
                array.add(obj);
            }
        } catch (RuntimeException e) {
            throw RpcException.serverError("Cannot list threads: " + e.getMessage());
        }
        JsonObject result = ok();
        result.add("threads", array);
        return result;
    }

    public JsonElement evaluate(JsonObject params) throws RpcException {
        Session s = requireSessionSuspended();
        String expression = Json.stringOr(params, "expression", "").trim();
        if (expression.isEmpty()) {
            throw RpcException.invalidParams("expression is required");
        }
        int frameIndex = Json.intOr(params, "frame", 0);
        try {
            StackFrame frame = s.currentThread.frame(Math.max(0, frameIndex));
            JsonObject result = ok();
            result.addProperty("type", "");
            Value value = evaluateValue(s.currentThread, frame, expression);
            result.addProperty("value", formatValue(value));
            if (value != null) {
                result.addProperty("type", value.type().name());
            }
            return result;
        } catch (RpcException e) {
            throw e;
        } catch (Exception e) {
            throw RpcException.invalidParams("Cannot evaluate expression: " + e.getMessage());
        }
    }

    private Value evaluateValue(ThreadReference thread, StackFrame frame, String expr)
            throws Exception {
        String text = expr.trim();
        if (text.equals("true")) {
            return thread.virtualMachine().mirrorOf(true);
        }
        if (text.equals("false")) {
            return thread.virtualMachine().mirrorOf(false);
        }
        if (text.equals("null")) {
            return null;
        }
        if (text.startsWith("\"") && text.endsWith("\"") && text.length() >= 2) {
            return thread.virtualMachine().mirrorOf(text.substring(1, text.length() - 1));
        }
        if (text.matches("[-+]?\\d+")) {
            return thread.virtualMachine().mirrorOf(Integer.parseInt(text));
        }
        if (text.matches("[-+]?\\d+\\.\\d+")) {
            return thread.virtualMachine().mirrorOf(Double.parseDouble(text));
        }
        // Local variable access, optionally with .field.
        String base = text;
        String fieldName = null;
        int dot = text.indexOf('.');
        if (dot > 0) {
            base = text.substring(0, dot);
            fieldName = text.substring(dot + 1);
        }
        Value value = null;
        if (base.equals("this")) {
            value = frame.thisObject();
        } else {
            try {
                LocalVariable var = frame.visibleVariableByName(base);
                if (var != null) {
                    value = frame.getValue(var);
                }
            } catch (AbsentInformationException ignored) {
            }
            if (value == null && frame.thisObject() != null) {
                Field field = frame.thisObject().referenceType().fieldByName(base);
                if (field != null) {
                    value = frame.thisObject().getValue(field);
                }
            }
        }
        if (value == null && !base.equals("this")) {
            ReferenceType type = thread.virtualMachine().classesByName(
                    frame.location().declaringType().name()).stream().findFirst().orElse(null);
            if (type != null) {
                Field field = type.fieldByName(base);
                if (field != null) {
                    value = type.getValue(field);
                }
            }
        }
        if (value != null && fieldName != null) {
            String[] parts = fieldName.split("\\.");
            for (String part : parts) {
                if (!(value instanceof ObjectReference obj)) {
                    throw new IllegalArgumentException("Cannot dereference " + expr);
                }
                Field field = obj.referenceType().fieldByName(part);
                if (field == null) {
                    throw new IllegalArgumentException("Unknown field: " + part);
                }
                value = obj.getValue(field);
            }
        }
        if (value == null && !text.equals("null")) {
            throw new IllegalArgumentException("Unknown variable: " + base);
        }
        return value;
    }

    private static String formatValue(Value value) {
        if (value == null) {
            return "null";
        }
        if (value instanceof StringReference str) {
            return "\"" + str.value() + "\"";
        }
        if (value instanceof PrimitiveValue prim) {
            return prim.toString();
        }
        if (value instanceof ArrayReference arr) {
            return arr.referenceType().name() + "[" + arr.length() + "]";
        }
        if (value instanceof ObjectReference obj) {
            return obj.referenceType().name() + "@" + obj.uniqueID();
        }
        return String.valueOf(value);
    }

    private Boolean evaluateCondition(ThreadReference thread, StackFrame frame,
                                      String condition) {
        // Support simple comparisons of a variable/literal: `x > 3`,
        // `name == "abc"`, `done == true`, or a bare boolean variable.
        String[] ops = {"==", "!=", ">=", "<=", ">", "<"};
        for (String op : ops) {
            int idx = condition.indexOf(op);
            if (idx <= 0) {
                continue;
            }
            String left = condition.substring(0, idx).trim();
            String right = condition.substring(idx + op.length()).trim();
            try {
                Value lv = evaluateValue(thread, frame, left);
                Value rv = evaluateValue(thread, frame, right);
                int cmp;
                if (lv == null || rv == null) {
                    cmp = (lv == rv) ? 0 : (lv == null ? -1 : 1);
                } else if (lv instanceof PrimitiveValue lp && rv instanceof PrimitiveValue rp) {
                    if (lp instanceof BooleanValue && rp instanceof BooleanValue) {
                        cmp = Boolean.compare(((BooleanValue) lp).value(),
                                ((BooleanValue) rp).value());
                    } else if (lp instanceof StringReference || rv instanceof StringReference) {
                        String ls = lv instanceof StringReference ? ((StringReference) lv).value()
                                : formatValue(lv);
                        String rs = rv instanceof StringReference ? ((StringReference) rv).value()
                                : formatValue(rv);
                        cmp = ls.compareTo(rs);
                    } else {
                        cmp = Double.compare(numeric(lp), numeric(rp));
                    }
                } else {
                    cmp = formatValue(lv).compareTo(formatValue(rv));
                }
                switch (op) {
                case "==": return cmp == 0;
                case "!=": return cmp != 0;
                case ">": return cmp > 0;
                case ">=": return cmp >= 0;
                case "<": return cmp < 0;
                case "<=": return cmp <= 0;
                default: break;
                }
            } catch (Exception e) {
                return Boolean.TRUE;
            }
        }
        try {
            Value v = evaluateValue(thread, frame, condition);
            if (v instanceof BooleanValue bv) {
                return bv.value();
            }
            return v != null;
        } catch (Exception e) {
            return Boolean.TRUE;
        }
    }

    private static double numeric(PrimitiveValue v) {
        if (v instanceof IntegerValue iv) return iv.value();
        if (v instanceof LongValue lv) return lv.value();
        if (v instanceof ShortValue sv) return sv.value();
        if (v instanceof ByteValue bv) return bv.value();
        if (v instanceof DoubleValue dv) return dv.value();
        if (v instanceof FloatValue fv) return fv.value();
        if (v instanceof CharValue cv) return cv.value();
        if (v instanceof BooleanValue bv) return bv.value() ? 1 : 0;
        return 0;
    }

    private Session requireActive() throws RpcException {
        Session s;
        synchronized (lock) {
            s = session;
        }
        if (s == null || s.terminated.get()) {
            throw new RpcException(RpcError.SERVER_ERROR, "No active debug session");
        }
        return s;
    }

    public JsonElement disconnect(JsonObject params) throws RpcException {
        Session s;
        synchronized (lock) {
            s = session;
        }
        if (s == null) {
            JsonObject result = ok();
            result.addProperty("disconnected", false);
            return result;
        }
        dispose(s);
        JsonObject result = ok();
        result.addProperty("disconnected", true);
        return result;
    }

    private void dispose(Session s) {
        if (!s.terminated.compareAndSet(false, true)) {
            return;
        }
        try {
            if (s.vm != null) {
                s.vm.dispose();
            }
        } catch (Exception ignored) {
        }
        try {
            if (s.process != null && s.process.isAlive()) {
                s.process.destroy();
            }
        } catch (Exception ignored) {
        }
        synchronized (lock) {
            if (session == s) {
                session = null;
            }
        }
        emitTerminated(s);
    }

    private void markTerminated(Session s) {
        if (s.terminated.compareAndSet(false, true)) {
            synchronized (lock) {
                if (session == s) {
                    session = null;
                }
            }
            emitTerminated(s);
        }
    }

    private void emitTerminated(Session s) {
        if (s == null) {
            return;
        }
        JsonObject ev = Json.object();
        int exitCode = -1;
        try {
            if (s.process != null) {
                if (s.process.isAlive()) {
                    s.process.destroy();
                }
                exitCode = s.process.exitValue();
            }
        } catch (Exception ignored) {
        }
        ev.addProperty("exit_code", exitCode);
        events.event("debug.terminated", ev);
    }

    @Override
    public void close() {
        Session s;
        synchronized (lock) {
            s = session;
        }
        if (s != null) {
            dispose(s);
        }
    }
}
