/*
 * reichide engine — test runner and test suite.
 *
 * Responsibility: zero-dependency JUnit replacement that runs every engine
 * unit/integration test and exits non-zero on failure. Kept as one runner
 * file with small focused test methods; GradleServiceTest uses the real
 * installed Gradle Tooling API against a temporary project.
 */
package org.reicharch.ide.engine;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleInstallation;
import org.reicharch.ide.engine.gradle.GradleService;
import org.reicharch.ide.engine.jdk.JdkDiscovery;
import org.reicharch.ide.engine.jdk.JdkInfo;
import org.reicharch.ide.engine.lsp.JdtlsDiscovery;
import org.reicharch.ide.engine.lsp.JdtlsInstallation;
import org.reicharch.ide.engine.lsp.LspConnection;
import org.reicharch.ide.engine.lsp.LspException;
import org.reicharch.ide.engine.lsp.LspFraming;
import org.reicharch.ide.engine.lsp.LspService;
import org.reicharch.ide.engine.protocol.Dispatcher;
import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.JsonRpcCodec;
import org.reicharch.ide.engine.protocol.RpcError;
import org.reicharch.ide.engine.protocol.RpcException;
import org.reicharch.ide.engine.protocol.RpcRequest;
import org.reicharch.ide.engine.protocol.StdioEventSink;
import org.reicharch.ide.engine.util.Argv;
import org.reicharch.ide.engine.util.Json;
import org.reicharch.ide.engine.util.LineOutputStream;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.PipedInputStream;
import java.io.PipedOutputStream;
import java.io.PrintStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.Predicate;

/** All engine tests. Run with: java ... EngineTests */
public final class EngineTests {
    private static int testsRun = 0;
    private static int testsFailed = 0;

    @FunctionalInterface
    private interface TestBody {
        void run() throws Exception;
    }

    private EngineTests() {
    }

    private static void check(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static void checkEq(Object actual, Object expected, String message) {
        if (!java.util.Objects.equals(actual, expected)) {
            throw new AssertionError(message + ": got <" + actual + "> expected <" + expected + ">");
        }
    }

    private static void test(String name, TestBody body) {
        testsRun++;
        try {
            body.run();
            System.out.println("  ok   " + name);
        } catch (Throwable t) {
            testsFailed++;
            System.out.println("  FAIL " + name + ": " + t);
            t.printStackTrace(System.out);
        }
    }

    /** Collects EventSink messages for assertions. */
    private static final class CaptureSink implements EventSink, AutoCloseable {
        final BlockingQueue<JsonObject> messages = new LinkedBlockingQueue<>();
        final List<JsonObject> results = java.util.Collections.synchronizedList(new ArrayList<>());
        final List<JsonObject> errors = java.util.Collections.synchronizedList(new ArrayList<>());
        final List<JsonObject> events = java.util.Collections.synchronizedList(new ArrayList<>());
        final CountDownLatch gate;

        CaptureSink() {
            this(null);
        }

        CaptureSink(CountDownLatch gate) {
            this.gate = gate;
        }

        @Override
        public void result(JsonElement id, JsonElement result) {
            JsonObject msg = JsonRpcCodec.encodeResult(id, result);
            messages.add(msg);
            results.add(msg);
            if (gate != null) {
                gate.countDown();
            }
        }

        @Override
        public void error(JsonElement id, RpcError error) {
            JsonObject msg = JsonRpcCodec.encodeError(id, error.code(), error.message());
            messages.add(msg);
            errors.add(msg);
            if (gate != null) {
                gate.countDown();
            }
        }

        @Override
        public void event(String name, JsonObject data) {
            JsonObject msg = JsonRpcCodec.encodeEvent(name, data);
            messages.add(msg);
            events.add(msg);
        }

        @Override
        public void close() {
        }
    }

    private static void cleanup(Path root) {
        if (root == null || !Files.exists(root)) {
            return;
        }
        try (java.util.stream.Stream<Path> stream = Files.walk(root)) {
            stream.sorted(java.util.Comparator.reverseOrder()).forEach(p -> {
                try {
                    Files.deleteIfExists(p);
                } catch (Exception ignored) {
                    // best effort cleanup of temp test data
                }
            });
        } catch (Exception ignored) {
        }
    }

    private static Path tempDir(String prefix) throws Exception {
        return Files.createTempDirectory(prefix);
    }

    private static void touch(Path file) throws Exception {
        Files.createDirectories(file.getParent());
        Files.writeString(file, "");
    }

    // ------------------------------------------------------------------
    // Protocol / util tests

    private static void testJsonHelpers() {
        JsonObject obj = Json.parse("{\"a\":\"x\",\"b\":true,\"c\":3,\"d\":[\"x\",\"y\"]}").getAsJsonObject();
        checkEq(Json.stringOr(obj, "a", "z"), "x", "stringOr reads value");
        checkEq(Json.stringOr(obj, "missing", "z"), "z", "stringOr fallback");
        check(Json.boolOr(obj, "b", false), "boolOr true");
        checkEq(Json.intOr(obj, "c", 0), 3, "intOr");
        checkEq(Json.stringList(obj, "d"), List.of("x", "y"), "stringList");
        boolean threw = false;
        try {
            Json.parse("{\"a\":1} trailing");
        } catch (RuntimeException e) {
            threw = true;
        }
        check(threw, "Json.parse rejects trailing garbage");
        threw = false;
        try {
            Json.stringList(Json.parse("{\"a\":[1]}").getAsJsonObject(), "a");
        } catch (IllegalArgumentException e) {
            threw = true;
        }
        check(threw, "stringList rejects non-strings");
    }

    private static void testArgv() {
        checkEq(Argv.split(""), List.of(), "empty argv");
        checkEq(Argv.split("  -Xmx1g   -Dfoo=bar "), List.of("-Xmx1g", "-Dfoo=bar"), "simple split");
        checkEq(Argv.split("-Dmsg='hello world' \"a b\" c\\ d"),
                List.of("-Dmsg=hello world", "a b", "c d"), "quotes");
        checkEq(Argv.split("\"a\\\"b\\\\c\""), List.of("a\"b\\c"), "double quote escapes");
        checkEq(Argv.split("'' \"\""), List.of("", ""), "empty quoted tokens");
        boolean threw = false;
        try {
            Argv.split("'unterminated");
        } catch (IllegalArgumentException e) {
            threw = true;
        }
        check(threw, "unterminated quote rejected");
    }

    private static void testLineOutputStream() {
        List<String> lines = new ArrayList<>();
        LineOutputStream out = new LineOutputStream(lines::add);
        byte[] text = "héllo\nworld\r\n\nlast".getBytes(StandardCharsets.UTF_8);
        // Split deliberately in the middle of the multi-byte é sequence.
        out.write(text, 0, 2);
        out.write(text, 2, text.length - 2);
        out.close();
        checkEq(lines, List.of("héllo", "world", "last"), "split lines + UTF-8 + close flush");
        // Writes after close are ignored.
        try {
            out.write('x');
        } catch (Exception e) {
            throw new AssertionError("write after close threw");
        }
    }

    private static void testJsonRpcCodec() throws Exception {
        JsonObject msg = JsonRpcCodec.parseObject("{\"id\":7,\"method\":\"ping\",\"params\":{\"x\":1}}");
        RpcRequest request = JsonRpcCodec.decodeRequest(msg);
        checkEq(request.id().getAsInt(), 7, "request id");
        checkEq(request.method(), "ping", "request method");
        checkEq(request.params().get("x").getAsInt(), 1, "request params");

        // Missing params defaults to empty object.
        RpcRequest noParams = JsonRpcCodec.decodeRequest(
                JsonRpcCodec.parseObject("{\"id\":\"a\",\"method\":\"m\"}"));
        checkEq(noParams.params().size(), 0, "missing params defaults empty");

        boolean rejected = false;
        try {
            JsonRpcCodec.parseObject("{broken");
        } catch (RpcException e) {
            rejected = e.code() == RpcError.PARSE_ERROR;
        }
        check(rejected, "parse error code");
        rejected = false;
        try {
            JsonRpcCodec.decodeRequest(JsonRpcCodec.parseObject("[]"));
        } catch (RpcException e) {
            rejected = true;
        }
        check(rejected, "non-object rejected");

        JsonObject result = JsonRpcCodec.encodeResult(new com.google.gson.JsonPrimitive(1),
                Json.parse("{\"ok\":true}"));
        checkEq(result.get("jsonrpc").getAsString(), "2.0", "result jsonrpc");
        JsonObject error = JsonRpcCodec.encodeError(null, -32601, "no method");
        checkEq(error.getAsJsonObject("error").get("code").getAsInt(), -32601, "error code");
        JsonObject event = JsonRpcCodec.encodeEvent("evt", Json.object());
        checkEq(event.get("event").getAsString(), "evt", "event name");
    }

    private static void testStdioSink() throws Exception {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        StdioEventSink sink = new StdioEventSink(bytes);
        sink.result(new com.google.gson.JsonPrimitive(1), Json.parse("{\"a\":1}"));
        sink.error(new com.google.gson.JsonPrimitive(2), new RpcError(-1, "bad"));
        sink.event("e", Json.parse("{\"b\":2}").getAsJsonObject());
        String[] lines = bytes.toString(StandardCharsets.UTF_8).split("\n");
        checkEq(lines.length, 3, "three lines");
        check(lines[0].contains("\"result\""), "result line");
        check(lines[1].contains("\"error\""), "error line");
        check(lines[2].contains("\"event\":\"e\""), "event line");
    }

    private static void testDispatcher() throws Exception {
        CaptureSink sink = new CaptureSink();
        Dispatcher dispatcher = new Dispatcher(sink, new PrintStream(new ByteArrayOutputStream()));
        dispatcher.register("echo", params -> {
            JsonObject out = Json.object();
            out.add("params", params);
            return out;
        });
        dispatcher.register("fail", params -> {
            throw RpcException.invalidParams("bad value");
        });
        dispatcher.register("boom", params -> {
            throw new RuntimeException("unexpected");
        });

        dispatcher.handleLine("{\"id\":1,\"method\":\"echo\",\"params\":{\"v\":42}}");
        JsonObject first = sink.messages.poll(3, TimeUnit.SECONDS);
        check(first != null && first.has("result"), "echo result");
        checkEq(first.getAsJsonObject("result").getAsJsonObject("params").get("v").getAsInt(),
                42, "echo param");

        dispatcher.handleLine("{\"id\":2,\"method\":\"fail\",\"params\":{}}");
        JsonObject second = sink.messages.poll(3, TimeUnit.SECONDS);
        check(second != null && second.has("error"), "fail error");
        checkEq(second.getAsJsonObject("error").get("code").getAsInt(),
                RpcError.INVALID_PARAMS, "invalid params code");

        dispatcher.handleLine("{\"id\":3,\"method\":\"nope\",\"params\":{}}");
        JsonObject third = sink.messages.poll(3, TimeUnit.SECONDS);
        checkEq(third.getAsJsonObject("error").get("code").getAsInt(),
                RpcError.METHOD_NOT_FOUND, "method not found");

        dispatcher.handleLine("{\"id\":4,\"method\":\"boom\",\"params\":{}}");
        JsonObject fourth = sink.messages.poll(3, TimeUnit.SECONDS);
        checkEq(fourth.getAsJsonObject("error").get("code").getAsInt(),
                RpcError.INTERNAL_ERROR, "internal error");

        dispatcher.handleLine("{bad json");
        JsonObject fifth = sink.messages.poll(3, TimeUnit.SECONDS);
        checkEq(fifth.getAsJsonObject("error").get("code").getAsInt(),
                RpcError.PARSE_ERROR, "parse error");

        dispatcher.handleLine("{\"method\":\"echo\",\"params\":{}}");
        JsonObject sixth = sink.messages.poll(3, TimeUnit.SECONDS);
        checkEq(sixth.getAsJsonObject("error").get("code").getAsInt(),
                RpcError.INVALID_REQUEST, "missing id");

        boolean duplicate = false;
        try {
            dispatcher.register("echo", params -> Json.object());
        } catch (IllegalStateException e) {
            duplicate = true;
        }
        check(duplicate, "duplicate register rejected");
        dispatcher.close();
    }

    private static void testEngineInfo() {
        Path home = null;
        try {
            home = tempDir("rh-info-");
        } catch (Exception e) {
            throw new AssertionError(e);
        }
        try {
            GradleDiscovery discovery = new GradleDiscovery(home, "", "");
            JsonObject info = EngineInfo.collect(discovery);
            checkEq(info.get("engine_version").getAsString(), EngineInfo.VERSION, "version");
            check(info.has("java_version"), "java version present");
            check(info.getAsJsonArray("gradle_installations").size() == 0, "no gradle in empty home");
        } finally {
            cleanup(home);
        }
    }

    private static void testGradleDiscovery() throws Exception {
        Path home = tempDir("rh-gradle-disc-");
        try {
            Path g8 = home.resolve(".gradle/wrapper/dists/gradle-8.13-bin/hash/gradle-8.13");
            Path g7 = home.resolve(".gradle/wrapper/dists/gradle-7.6-bin/hash2/gradle-7.6");
            touch(g8.resolve("bin/gradle"));
            touch(g8.resolve("lib/gradle-tooling-api-8.13.jar"));
            touch(g8.resolve("lib/gradle-tooling-api-provider-8.13.jar"));
            touch(g7.resolve("bin/gradle"));
            touch(g7.resolve("lib/gradle-tooling-api-7.6.jar"));

            Path envHome = home.resolve("env-gradle");
            touch(envHome.resolve("bin/gradle"));
            touch(envHome.resolve("lib/gradle-tooling-api-8.5.jar"));

            Path pathBin = home.resolve("pathbin");
            Files.createDirectories(pathBin);
            Files.createSymbolicLink(pathBin.resolve("gradle"), g8.resolve("bin/gradle"));

            GdDiscoveryResult result = discoverWith(home, envHome.toString(), pathBin.toString());
            checkEq(result.names.size(), 3, "three unique installations");
            checkEq(result.names.get(0).version(), "8.13", "sorted newest first");
            checkEq(result.names.get(1).version(), "8.5", "second");
            checkEq(result.names.get(2).version(), "7.6", "third");
            // Same g8 found via PATH must be deduplicated.
            long g8Count = result.names.stream().filter(i -> i.version().equals("8.13")).count();
            checkEq(g8Count, 1L, "PATH/wrapper duplicate deduped");
            checkEq(GradleDiscovery.validate("/no/such/gradle", "settings"), null, "invalid rejected");

            String explicitHome = g7.toString();
            checkEq(result.discovery.resolve(explicitHome).version(), "7.6", "explicit resolve");
            checkEq(result.discovery.resolve("").version(), "8.13", "auto resolve first");
            boolean threw = false;
            try {
                result.discovery.resolve("/no/such/gradle");
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "bad explicit gradle_home rejected");

            GradleService service = new GradleService(result.discovery, new CaptureSink());
            JsonObject params = Json.object();
            JsonElement discovered = service.discover(params);
            checkEq(discovered.getAsJsonObject().getAsJsonArray("installations").size(), 3,
                    "service discover returns installations");

            GradleDiscovery empty = new GradleDiscovery(home.resolve("nohome"), "", "");
            boolean noGradle = false;
            try {
                empty.resolve("");
            } catch (RpcException e) {
                noGradle = e.code() == RpcError.SERVER_ERROR;
            }
            check(noGradle, "no installation is SERVER_ERROR");
        } finally {
            cleanup(home);
        }
    }

    private record GdDiscoveryResult(GradleDiscovery discovery, List<GradleInstallation> names) {
    }

    private static GdDiscoveryResult discoverWith(Path home, String envHome, String path) {
        GradleDiscovery discovery = new GradleDiscovery(home, envHome, path);
        return new GdDiscoveryResult(discovery, discovery.discover());
    }

    private static void testGradleSyncAndRun() throws Exception {
        // Test with the real installed Gradle only if one is discoverable.
        GradleDiscovery discovery = GradleDiscovery.fromEnvironment();
        List<GradleInstallation> installs = discovery.discover();
        if (installs.isEmpty()) {
            System.out.println("    (skipping Gradle integration: no installation found)");
            return;
        }
        Path workspace = tempDir("rh-gradle-proj-");
        try {
            Files.writeString(workspace.resolve("settings.gradle"), "rootProject.name = 'sample'\n");
            Files.writeString(workspace.resolve("build.gradle"),
                    "tasks.register('hello') {\n"
                    + "    doLast { println 'HELLO_FROM_GRADLE' }\n"
                    + "}\n");
            CaptureSink sink = new CaptureSink();
            GradleService service = new GradleService(discovery, sink);

            JsonObject syncParams = Json.object();
            syncParams.addProperty("workspace", workspace.toString());
            syncParams.addProperty("offline", true);
            JsonObject syncResult = service.sync(syncParams).getAsJsonObject();
            checkEq(syncResult.getAsJsonObject("project").get("name").getAsString(),
                    "sample", "project name");
            // The model must report the version of whichever discovered
            // installation GradleService selected (newest-first ordering).
            String selectedVersion = discovery.resolve("").version();
            checkEq(syncResult.getAsJsonObject("gradle").get("version").getAsString(),
                    selectedVersion, "gradle version from model");
            JsonArray tasks = syncResult.getAsJsonObject("project").getAsJsonArray("tasks");
            boolean hasHelp = false;
            boolean hasHello = false;
            for (JsonElement task : tasks) {
                String name = task.getAsJsonObject().get("name").getAsString();
                hasHelp |= name.equals("help");
                hasHello |= name.equals("hello");
            }
            check(hasHelp, "sync lists help task");
            check(hasHello, "sync lists hello task");

            // Idle cancel returns cancelling=false.
            JsonObject idleCancel = service.cancel(Json.object()).getAsJsonObject();
            check(!idleCancel.get("cancelling").getAsBoolean(), "idle cancel false");

            JsonObject runParams = Json.object();
            runParams.addProperty("workspace", workspace.toString());
            runParams.addProperty("offline", true);
            JsonArray runTasks = new JsonArray();
            runTasks.add("hello");
            runParams.add("tasks", runTasks);
            JsonObject started = service.run(runParams).getAsJsonObject();
            check(started.get("started").getAsBoolean(), "run starts async");

            boolean finished = false;
            boolean success = false;
            List<String> output = new ArrayList<>();
            long deadline = System.currentTimeMillis() + 120_000L;
            while (System.currentTimeMillis() < deadline) {
                JsonObject msg = sink.messages.poll(1, TimeUnit.SECONDS);
                if (msg == null) {
                    continue;
                }
                if (!msg.has("event")) {
                    continue;
                }
                String event = msg.get("event").getAsString();
                JsonObject data = msg.getAsJsonObject("data");
                if (event.equals("gradle.output")) {
                    output.add(data.get("line").getAsString());
                } else if (event.equals("gradle.build.finished")) {
                    finished = true;
                    success = data.get("success").getAsBoolean();
                    break;
                }
            }
            check(finished, "build finished event received");
            check(success, "hello task succeeded");
            check(output.stream().anyMatch(line -> line.contains("HELLO_FROM_GRADLE")),
                    "task output streamed: " + output);

            // Invalid workspace is INVALID_PARAMS.
            boolean invalid = false;
            try {
                JsonObject bad = Json.object();
                bad.addProperty("workspace", workspace.resolve("missing").toString());
                service.sync(bad);
            } catch (RpcException e) {
                invalid = e.code() == RpcError.INVALID_PARAMS;
            }
            check(invalid, "missing workspace invalid params");

            // Running with no tasks is INVALID_PARAMS.
            JsonObject noTasks = Json.object();
            noTasks.addProperty("workspace", workspace.toString());
            boolean invalidTasks = false;
            try {
                service.run(noTasks);
            } catch (RpcException e) {
                invalidTasks = e.code() == RpcError.INVALID_PARAMS;
            }
            check(invalidTasks, "empty task list rejected");
        } finally {
            cleanup(workspace);
        }
    }


    // ------------------------------------------------------------------
    // LSP framing / connection tests

    private static void expectIoError(String label, byte[] input) {
        boolean threw = false;
        try {
            LspFraming.readMessage(new ByteArrayInputStream(input));
        } catch (IOException e) {
            threw = true;
        }
        check(threw, label);
    }

    private static void testLspFraming() throws Exception {
        byte[] body = "{\"jsonrpc\":\"2.0\",\"method\":\"x\",\"text\":\"héllo\"}"
                .getBytes(StandardCharsets.UTF_8);
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        LspFraming.writeMessage(out, body);
        byte[] encoded = out.toByteArray();
        String header = new String(encoded, 0, encoded.length - body.length,
                StandardCharsets.US_ASCII);
        checkEq(header, "Content-Length: " + body.length + "\r\n\r\n",
                "header uses byte length");
        ByteArrayInputStream in = new ByteArrayInputStream(encoded);
        check(java.util.Arrays.equals(LspFraming.readMessage(in), body),
                "roundtrip body");
        check(LspFraming.readMessage(in) == null, "clean EOF returns null");

        // Lowercase header names, extra headers, LF-only and empty bodies.
        String stream = "content-type: application/vscode-jsonrpc; charset=utf-8\n"
                + "Content-Length: 2\n\n{}Content-Length: 0\r\n\r\n";
        ByteArrayInputStream multi = new ByteArrayInputStream(
                stream.getBytes(StandardCharsets.US_ASCII));
        checkEq(new String(LspFraming.readMessage(multi), StandardCharsets.UTF_8),
                "{}", "lowercase header and extra header");
        checkEq(LspFraming.readMessage(multi).length, 0, "empty body frame");
        check(LspFraming.readMessage(multi) == null, "EOF after two frames");

        expectIoError("invalid length rejected",
                "Content-Length: abc\r\n\r\n".getBytes(StandardCharsets.US_ASCII));
        expectIoError("missing length rejected",
                "Content-Type: x\r\n\r\n{}".getBytes(StandardCharsets.US_ASCII));
        expectIoError("oversized length rejected",
                "Content-Length: 70000000\r\n\r\n".getBytes(StandardCharsets.US_ASCII));
        expectIoError("truncated body rejected",
                "Content-Length: 10\r\n\r\nabc".getBytes(StandardCharsets.US_ASCII));
        expectIoError("truncated header rejected",
                "Content-Length: 2\r\n".getBytes(StandardCharsets.US_ASCII));
    }

    private static JsonObject readLspFrame(InputStream in) throws IOException {
        byte[] frame = LspFraming.readMessage(in);
        if (frame == null) {
            return null;
        }
        return Json.parse(new String(frame, StandardCharsets.UTF_8)).getAsJsonObject();
    }

    private static void writeLspFrame(OutputStream out, JsonObject message)
            throws IOException {
        LspFraming.writeMessage(out, Json.compact(message)
                .getBytes(StandardCharsets.UTF_8));
    }

    private static void testLspConnection() throws Exception {
        PipedOutputStream clientOut = new PipedOutputStream();
        PipedInputStream serverIn = new PipedInputStream(clientOut, 65536);
        PipedOutputStream serverOut = new PipedOutputStream();
        PipedInputStream clientIn = new PipedInputStream(serverOut, 65536);

        AtomicReference<String> serverMethod = new AtomicReference<>("");
        AtomicReference<JsonObject> serverParams = new AtomicReference<>();
        AtomicBoolean sawBoom = new AtomicBoolean(false);
        BlockingQueue<String> notifications = new LinkedBlockingQueue<>();
        CopyOnWriteArrayList<String> logs = new CopyOnWriteArrayList<>();
        AtomicInteger closeCount = new AtomicInteger();

        LspConnection conn = new LspConnection(clientIn, clientOut,
                (method, params) -> {
                    serverMethod.set(method);
                    serverParams.set(params);
                    if ("boom".equals(method)) {
                        sawBoom.set(true);
                        throw new LspException(1234, "bad request");
                    }
                    JsonObject res = Json.object();
                    res.addProperty("ok", true);
                    return res;
                },
                (method, params) -> notifications.add(method),
                logs::add, closeCount::incrementAndGet);
        conn.start();

        AtomicReference<Throwable> serverFailure = new AtomicReference<>();
        Thread server = new Thread(() -> {
            try {
                // 1. Request/response.
                JsonObject m = readLspFrame(serverIn);
                check(m != null && "echo".equals(m.get("method").getAsString())
                        && m.has("id"), "server got echo request");
                JsonObject res = Json.object();
                res.addProperty("ok", true);
                res.addProperty("value", 42);
                JsonObject resp = Json.object();
                resp.addProperty("jsonrpc", "2.0");
                resp.add("id", m.get("id"));
                resp.add("result", res);
                writeLspFrame(serverOut, resp);

                // 2. Client notification -> server notification to client.
                m = readLspFrame(serverIn);
                check(m != null && "didOpen".equals(m.get("method").getAsString())
                        && !m.has("id"), "server got didOpen notification");
                JsonObject diagParams = Json.object();
                diagParams.addProperty("uri", "file:///tmp/A.java");
                diagParams.add("diagnostics", new JsonArray());
                JsonObject note = Json.object();
                note.addProperty("jsonrpc", "2.0");
                note.addProperty("method", "textDocument/publishDiagnostics");
                note.add("params", diagParams);
                writeLspFrame(serverOut, note);

                // 3. Server -> client request handled and answered.
                JsonObject sreq = Json.object();
                sreq.addProperty("jsonrpc", "2.0");
                sreq.addProperty("id", 9001);
                sreq.addProperty("method", "workspace/configuration");
                JsonObject sreqParams = Json.object();
                sreqParams.add("items", new JsonArray());
                sreq.add("params", sreqParams);
                writeLspFrame(serverOut, sreq);
                JsonObject r1 = readLspFrame(serverIn);
                check(r1 != null && r1.has("id") && r1.get("id").getAsLong() == 9001L,
                        "server got response id 9001");
                check(r1.has("result")
                        && r1.getAsJsonObject("result").get("ok").getAsBoolean(),
                        "server got handler result");
                JsonObject done = Json.object();
                done.addProperty("jsonrpc", "2.0");
                done.addProperty("method", "test/configDone");
                done.add("params", Json.object());
                writeLspFrame(serverOut, done);

                // 4. Trigger request after server request was answered.
                m = readLspFrame(serverIn);
                check(m != null && "trigger".equals(m.get("method").getAsString()),
                        "server got trigger request");
                JsonObject tres = Json.object();
                tres.addProperty("triggered", true);
                JsonObject tresp = Json.object();
                tresp.addProperty("jsonrpc", "2.0");
                tresp.add("id", m.get("id"));
                tresp.add("result", tres);
                writeLspFrame(serverOut, tresp);

                // 5. Server request whose handler throws LspException.
                JsonObject breq = Json.object();
                breq.addProperty("jsonrpc", "2.0");
                breq.addProperty("id", 9002);
                breq.addProperty("method", "boom");
                breq.add("params", Json.object());
                writeLspFrame(serverOut, breq);
                JsonObject r2 = readLspFrame(serverIn);
                check(r2 != null && r2.get("id").getAsLong() == 9002L
                        && r2.has("error"), "boom returned error response");
                checkEq(r2.getAsJsonObject("error").get("code").getAsInt(), 1234,
                        "boom error code preserved");
                JsonObject bdone = Json.object();
                bdone.addProperty("jsonrpc", "2.0");
                bdone.addProperty("method", "test/boomDone");
                bdone.add("params", Json.object());
                writeLspFrame(serverOut, bdone);

                // 6. Server error response to client request.
                m = readLspFrame(serverIn);
                check(m != null && "fail".equals(m.get("method").getAsString()),
                        "server got fail request");
                JsonObject err = Json.object();
                err.addProperty("code", LspException.METHOD_NOT_FOUND);
                err.addProperty("message", "nope");
                err.add("data", new JsonArray());
                JsonObject eresp = Json.object();
                eresp.addProperty("jsonrpc", "2.0");
                eresp.add("id", m.get("id"));
                eresp.add("error", err);
                writeLspFrame(serverOut, eresp);

                // 7. Slow request: deliberately no response. Drain until the
                // client closes the stream so the thread exits cleanly.
                m = readLspFrame(serverIn);
                check(m != null && "slow".equals(m.get("method").getAsString()),
                        "server got slow request");
                while (readLspFrame(serverIn) != null) {
                    // drain until EOF
                }
            } catch (Throwable t) {
                serverFailure.set(t);
            }
        }, "fake-lsp-server");
        server.setDaemon(true);
        server.start();
        try {
            JsonObject echoParams = Json.object();
            echoParams.addProperty("text", "hi");
            JsonElement echoResult = conn.request("echo", echoParams)
                    .get(3, TimeUnit.SECONDS);
            checkEq(echoResult.getAsJsonObject().get("value").getAsInt(), 42,
                    "echo result");
            JsonObject open = Json.object();
            open.addProperty("uri", "file:///tmp/A.java");
            conn.notify("didOpen", open);
            checkEq(notifications.poll(3, TimeUnit.SECONDS),
                    "textDocument/publishDiagnostics", "notification delivered");

            boolean configDone = false;
            String seen;
            while (!configDone && (seen = notifications.poll(3, TimeUnit.SECONDS)) != null) {
                configDone = "test/configDone".equals(seen);
            }
            check(configDone, "server request answered before next step");
            checkEq(serverMethod.get(), "workspace/configuration",
                    "server request method delivered");
            check(serverParams.get() != null && serverParams.get().has("items"),
                    "server request params delivered");

            JsonElement trigger = conn.request("trigger", Json.object())
                    .get(3, TimeUnit.SECONDS);
            check(trigger.getAsJsonObject().get("triggered").getAsBoolean(),
                    "trigger result");
            boolean boomDone = false;
            while (!boomDone && (seen = notifications.poll(3, TimeUnit.SECONDS)) != null) {
                boomDone = "test/boomDone".equals(seen);
            }
            check(boomDone, "boom response answered before next step");
            check(sawBoom.get(), "boom handler invoked");

            boolean errorPropagated = false;
            try {
                conn.request("fail", Json.object()).get(3, TimeUnit.SECONDS);
            } catch (ExecutionException e) {
                errorPropagated = e.getCause() instanceof LspException lsp
                        && lsp.code() == LspException.METHOD_NOT_FOUND
                        && lsp.data() != null;
            }
            check(errorPropagated, "server error response propagated");

            boolean timedOut = false;
            try {
                conn.requestBlocking("slow", Json.object(), 80);
            } catch (LspException e) {
                timedOut = e.code() == LspException.REQUEST_FAILED;
            }
            check(timedOut, "request timeout maps to REQUEST_FAILED");
            check(!conn.isClosed(), "connection stays open after timeout");

            conn.close();
            conn.close();
            check(conn.isClosed(), "closed state");
            checkEq(closeCount.get(), 1, "close handler runs exactly once");
            boolean cancelled = false;
            try {
                conn.request("x", Json.object()).get(2, TimeUnit.SECONDS);
            } catch (ExecutionException e) {
                cancelled = e.getCause() instanceof LspException lsp
                        && lsp.code() == LspException.SERVER_CANCELLED;
            }
            check(cancelled, "request after close fails with SERVER_CANCELLED");
            boolean notifyRejected = false;
            try {
                conn.notify("x", Json.object());
            } catch (LspException e) {
                notifyRejected = e.code() == LspException.SERVER_CANCELLED;
            }
            check(notifyRejected, "notify after close throws");
            check(logs.stream().noneMatch(l -> l == null), "log consumer receives strings");
        } finally {
            conn.close();
            serverIn.close();
            clientOut.close();
            clientIn.close();
            serverOut.close();
            server.join(2000);
        }
        if (serverFailure.get() != null) {
            throw new AssertionError("fake LSP server failed: " + serverFailure.get(),
                    serverFailure.get());
        }
    }

    // ------------------------------------------------------------------
    // jdtls discovery / JDK discovery tests

    private static void testJdtlsDiscovery() throws Exception {
        Path root = tempDir("rh-jdtls-");
        try {
            touch(root.resolve("config_linux/config.ini"));
            touch(root.resolve("config_linux_arm/config.ini"));
            touch(root.resolve("plugins/org.eclipse.equinox.launcher_1.8.0.jar"));
            touch(root.resolve("plugins/org.eclipse.jdt.ls.core_1.64.0.jar"));

            JdtlsInstallation arm = JdtlsDiscovery.validate(root.toString(), "test", "aarch64");
            check(arm != null, "valid aarch64 install");
            Path realRoot = root.toRealPath();
            checkEq(arm.home(), realRoot.toString(), "install home resolved");
            checkEq(arm.configDir(), realRoot.resolve("config_linux_arm").toString(),
                    "aarch64 selects config_linux_arm");
            checkEq(arm.version(), "1.64.0", "core bundle version extracted");
            checkEq(arm.source(), "test", "source preserved");
            check(arm.launcherJar().endsWith("org.eclipse.equinox.launcher_1.8.0.jar"),
                    "launcher jar resolved");
            JsonObject json = arm.toJson();
            checkEq(json.get("config_dir").getAsString(), arm.configDir(), "json config_dir");
            checkEq(json.get("launcher_jar").getAsString(), arm.launcherJar(), "json launcher_jar");

            JdtlsInstallation x64 = JdtlsDiscovery.validate(root.toString(), "test", "x86_64");
            check(x64 != null && x64.configDir().endsWith("config_linux"),
                    "x86_64 selects config_linux");

            // ARM without a config_linux_arm directory falls back to config_linux.
            Files.delete(root.resolve("config_linux_arm/config.ini"));
            JdtlsInstallation fallback = JdtlsDiscovery.validate(root.toString(), "test", "arm64");
            check(fallback != null && fallback.configDir().endsWith("config_linux"),
                    "arm falls back when arm config missing");

            check(JdtlsDiscovery.validate(null, "t", "aarch64") == null, "null path");
            check(JdtlsDiscovery.validate("", "t", "aarch64") == null, "empty path");
            check(JdtlsDiscovery.validate(root.resolve("missing").toString(), "t", "aarch64") == null,
                    "missing directory rejected");

            JdtlsDiscovery disco = new JdtlsDiscovery(Paths.get("/nonexistent-rh-home"),
                    "", "", "aarch64");
            List<JdtlsInstallation> explicit = disco.discover(root.toString());
            checkEq(explicit.size(), 1, "explicit discovery returns only that install");
            checkEq(explicit.get(0).source(), "settings", "explicit source");

            boolean threw = false;
            try {
                disco.discover(root.resolve("nope").toString());
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "invalid explicit path rejected with INVALID_PARAMS");

            JdtlsDiscovery envDisco = new JdtlsDiscovery(Paths.get("/nonexistent-rh-home"),
                    root.toString(), "", "aarch64");
            List<JdtlsInstallation> viaEnv = envDisco.discover("");
            check(!viaEnv.isEmpty()
                    && viaEnv.get(0).home().equals(realRoot.toString())
                    && "JDTLS_HOME".equals(viaEnv.get(0).source()),
                    "JDTLS_HOME candidate discovered first");

            // PATH entry pointing at <root>/bin/jdtls resolves to <root>.
            Path bin = root.resolve("bin");
            touch(bin.resolve("jdtls"));
            JdtlsDiscovery pathDisco = new JdtlsDiscovery(Paths.get("/nonexistent-rh-home"),
                    "", bin.toString(), "aarch64");
            List<JdtlsInstallation> viaPath = pathDisco.discover("");
            boolean foundPath = false;
            for (JdtlsInstallation install : viaPath) {
                if (install.home().equals(realRoot.toString())
                        && "PATH".equals(install.source())) {
                    foundPath = true;
                }
            }
            check(foundPath, "jdtls executable on PATH discovered");

            // Missing launcher jar or config.ini makes the layout invalid.
            Path broken = tempDir("rh-jdtls-broken-");
            try {
                touch(broken.resolve("config_linux/config.ini"));
                touch(broken.resolve("plugins/org.eclipse.jdt.ls.core_1.0.0.jar"));
                check(JdtlsDiscovery.validate(broken.toString(), "t", "x86_64") == null,
                        "missing launcher rejected");
                touch(broken.resolve("plugins/org.eclipse.equinox.launcher_1.0.jar"));
                Files.delete(broken.resolve("config_linux/config.ini"));
                check(JdtlsDiscovery.validate(broken.toString(), "t", "x86_64") == null,
                        "missing config.ini rejected");
            } finally {
                cleanup(broken);
            }
        } finally {
            cleanup(root);
        }
    }

    private static void makeExecutable(Path file, String content) throws Exception {
        Files.createDirectories(file.getParent());
        Files.writeString(file, content);
        if (!file.toFile().setExecutable(true)) {
            throw new AssertionError("cannot mark executable: " + file);
        }
    }

    private static JdkInfo jdk(String home, int major, boolean compiler, boolean temurin) {
        return new JdkInfo(home, major, major + ".0.1", compiler, temurin);
    }

    private static void testJdkDiscovery() throws Exception {
        Path jvm = tempDir("rh-jvm-");
        try {
            makeExecutable(jvm.resolve("jdk-21/bin/java"), "#!/bin/sh\n");
            makeExecutable(jvm.resolve("jdk-21/bin/javac"), "#!/bin/sh\n");
            Files.writeString(jvm.resolve("jdk-21/release"), "JAVA_VERSION=\"21.0.5\"\n");
            makeExecutable(jvm.resolve("jre-25/bin/java"), "#!/bin/sh\n");
            Files.writeString(jvm.resolve("jre-25/release"), "JAVA_VERSION=\"25.0.1\"\n");
            makeExecutable(jvm.resolve("java-1.8.0/bin/java"), "#!/bin/sh\n");
            Files.writeString(jvm.resolve("java-1.8.0/release"), "JAVA_VERSION=\"1.8.0_400\"\n");
            makeExecutable(jvm.resolve("garbage-xyz/bin/java"), "#!/bin/sh\n");
            Files.createDirectories(jvm.resolve("not-a-jdk"));
            Files.writeString(jvm.resolve("not-a-jdk/README"), "hello");

            List<JdkInfo> found = JdkDiscovery.discover(jvm);
            checkEq(found.size(), 3, "three valid runtimes discovered");
            checkEq(found.get(0).major(), 8, "legacy 1.8 release parsed as major 8");
            checkEq(found.get(1).major(), 21, "sorted ascending: 21");
            checkEq(found.get(2).major(), 25, "sorted ascending: 25");
            check(found.get(1).hasCompiler(), "jdk-21 has compiler");
            check(!found.get(2).hasCompiler(), "jre-25 lacks compiler");
            check(!found.get(1).temurin(), "system flag false");
            JsonObject infoJson = found.get(1).toJson();
            check(infoJson.get("has_compiler").getAsBoolean(), "json has_compiler");
            check(infoJson.has("temurin"), "json temurin field");

            List<JdkInfo> temurin = JdkDiscovery.discover(jvm, true);
            check(!temurin.isEmpty() && temurin.get(0).temurin(), "temurin flag applied");

            check(JdkDiscovery.discover(null).isEmpty(), "null directory empty");
            check(JdkDiscovery.discover(jvm.resolve("missing")).isEmpty(),
                    "missing directory empty");

            JdkInfo sys21 = jdk("/usr/lib/jvm/java-21", 21, true, false);
            JdkInfo tem21 = jdk("/opt/temurin/jdk-21", 21, true, true);
            JdkInfo tem25 = jdk("/opt/temurin/jdk-25", 25, true, true);
            JdkInfo sys17 = jdk("/usr/lib/jvm/java-17", 17, true, false);
            JdkInfo jre25 = jdk("/usr/lib/jvm/java-25", 25, false, false);

            List<JdkInfo> all = List.of(sys17, sys21, tem25, jre25, tem21);
            JdkInfo compiler = JdkDiscovery.bestCompilerJdk(all);
            check(compiler != null && compiler.home().equals("/opt/temurin/jdk-21"),
                    "best compiler prefers compatible major and Temurin on tie");
            JdkInfo newest = JdkDiscovery.newestRuntime(all);
            check(newest != null && newest.home().equals("/opt/temurin/jdk-25"),
                    "newest runtime selects 25 and prefers Temurin");
            check(JdkDiscovery.bestCompilerJdk(List.of(sys17, jre25)) != null
                    && JdkDiscovery.bestCompilerJdk(List.of(sys17, jre25)).major() == 17,
                    "compiler falls back to 17 when no newer compiled JDK");
            check(JdkDiscovery.bestCompilerJdk(List.of(jre25)) == null,
                    "JRE-only list has no compiler JDK");
            check(JdkDiscovery.newestRuntime(List.of(jdk("/usr/lib/jvm/java-11", 11,
                    false, false))) == null, "runtime older than 17 ignored");
            check(JdkDiscovery.newestRuntime(List.of(jre25)) != null
                    && JdkDiscovery.newestRuntime(List.of(jre25)).major() == 25,
                    "JRE-only runtime is usable as language server runtime");
            // Compatibility group wins over a newer incompatible major.
            List<JdkInfo> noCompat = List.of(tem25, sys21);
            checkEq(JdkDiscovery.bestCompilerJdk(noCompat).major(), 21,
                    "compatible runtime preferred over newer incompatible one");
            List<JdkInfo> onlyIncompatible = List.of(jdk("/o/jdk-25", 25, true, false),
                    jdk("/o/jdk-24", 24, true, false));
            checkEq(JdkDiscovery.bestCompilerJdk(onlyIncompatible).major(), 25,
                    "highest incompatible compiled JDK used when no compatible one");
        } finally {
            cleanup(jvm);
        }
    }

    // ------------------------------------------------------------------
    // LspService tests

    private static JsonObject lspRequestParams(String method, JsonObject params) {
        JsonObject req = Json.object();
        req.addProperty("method", method);
        req.add("params", params);
        return req;
    }

    private static JsonObject findEvent(List<JsonObject> events, String name,
                                        Predicate<JsonObject> dataFilter) {
        synchronized (events) {
            for (JsonObject envelope : events) {
                if (!name.equals(envelope.get("event").getAsString())) {
                    continue;
                }
                JsonObject data = envelope.getAsJsonObject("data");
                if (dataFilter == null || dataFilter.test(data)) {
                    return data;
                }
            }
        }
        return null;
    }

    private static void testLspServiceBasics() throws Exception {
        JdtlsDiscovery none = new JdtlsDiscovery(Paths.get("/nonexistent-rh-home"),
                "", "", "aarch64");
        CaptureSink sink = new CaptureSink();
        LspService service = new LspService(none, sink);
        JsonObject discovered = service.discover(Json.object()).getAsJsonObject();
        check(discovered.has("arch"), "discover reports architecture");
        check(discovered.get("installations").isJsonArray(), "installations is array");

        boolean threw = false;
        JsonObject badPath = Json.object();
        badPath.addProperty("jdtls_path", "/nonexistent/rh-jdtls");
        try {
            service.discover(badPath);
        } catch (RpcException e) {
            threw = e.code() == RpcError.INVALID_PARAMS;
        }
        check(threw, "discover rejects invalid explicit path");

        threw = false;
        try {
            service.start(Json.object());
        } catch (RpcException e) {
            threw = e.code() == RpcError.INVALID_PARAMS;
        }
        check(threw, "start rejects missing workspace");

        Path ws = tempDir("rh-lsp-basics-");
        try {
            JsonObject missingWs = Json.object();
            missingWs.addProperty("workspace", ws.resolve("missing").toString());
            threw = false;
            try {
                service.start(missingWs);
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "start rejects non-directory workspace");

            JsonObject badInstall = Json.object();
            badInstall.addProperty("workspace", ws.toString());
            badInstall.addProperty("jdtls_path", ws.resolve("nope").toString());
            threw = false;
            try {
                service.start(badInstall);
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "start rejects invalid jdtls path");

            JsonObject open = Json.object();
            open.addProperty("uri", "file:///tmp/A.java");
            open.addProperty("text", "class A {}");
            threw = false;
            try {
                service.didOpen(open);
            } catch (RpcException e) {
                threw = e.code() == RpcError.SERVER_ERROR;
            }
            check(threw, "didOpen before start rejected");
            JsonObject change = Json.object();
            change.addProperty("uri", "file:///tmp/A.java");
            change.addProperty("version", 2);
            change.addProperty("text", "class A { }");
            threw = false;
            try {
                service.didChange(change);
            } catch (RpcException e) {
                threw = e.code() == RpcError.SERVER_ERROR;
            }
            check(threw, "didChange before start rejected");
            JsonObject save = Json.object();
            save.addProperty("uri", "file:///tmp/A.java");
            threw = false;
            try {
                service.didSave(save);
            } catch (RpcException e) {
                threw = e.code() == RpcError.SERVER_ERROR;
            }
            check(threw, "didSave before start rejected");
            JsonObject close = Json.object();
            close.addProperty("uri", "file:///tmp/A.java");
            threw = false;
            try {
                service.didClose(close);
            } catch (RpcException e) {
                threw = e.code() == RpcError.SERVER_ERROR;
            }
            check(threw, "didClose before start rejected");
            threw = false;
            try {
                service.request(lspRequestParams("textDocument/hover", Json.object()));
            } catch (RpcException e) {
                threw = e.code() == RpcError.SERVER_ERROR;
            }
            check(threw, "request before start rejected");

            JsonObject stop = service.stop(Json.object()).getAsJsonObject();
            check(!stop.get("stopped").getAsBoolean(), "idle stop reports stopped=false");
            service.close();
            service.close();
        } finally {
            cleanup(ws);
        }
    }

    private static void testLspServiceWithJdtls() throws Exception {
        JdtlsDiscovery discovery = JdtlsDiscovery.fromEnvironment();
        List<JdtlsInstallation> installs;
        try {
            installs = discovery.discover("");
        } catch (RpcException e) {
            installs = List.of();
        }
        if (installs.isEmpty()) {
            System.out.println("    (skipping jdtls integration: no jdtls installation found)");
            return;
        }
        JdkInfo newest = JdkDiscovery.newestRuntime(JdkDiscovery.discoverDefault());
        if (newest == null || newest.major() < 25) {
            System.out.println("    (skipping jdtls integration: no Java 25+ runtime for jdtls 1.64)");
            return;
        }
        Path ws = tempDir("rh-lsp-ws-");
        Path dataDir = tempDir("rh-lsp-data-");
        CaptureSink sink = new CaptureSink();
        LspService service = new LspService(discovery, sink);
        try {
            // No build file / package: jdtls still provides semantic tokens
            // and diagnostics for the standalone file without Gradle import.
            Path src = ws.resolve("App.java");
            String text = "public class App {\n"
                    + "    public static void main(String[] args) {\n"
                    + "        System.out.println(\"hi\");\n    }\n}\n";
            Files.writeString(src, text);

            JsonObject startParams = Json.object();
            startParams.addProperty("workspace", ws.toString());
            startParams.addProperty("heap_mb", 384);
            startParams.addProperty("data_dir", dataDir.toString());
            JsonObject started = service.start(startParams).getAsJsonObject();
            checkEq(started.get("workspace").getAsString(),
                    ws.toAbsolutePath().normalize().toString(), "workspace echoed");
            check(started.get("jdtls").isJsonObject(), "jdtls descriptor returned");
            JsonElement legend = started.get("semantic_tokens_legend");
            check(legend != null && legend.isJsonObject()
                    && legend.getAsJsonObject().has("tokenTypes"), "semantic legend present");
            check(legend.getAsJsonObject().getAsJsonArray("tokenTypes").size() > 5,
                    "semantic legend has token types");

            // Starting the same workspace again returns the running server.
            JsonObject again = service.start(startParams).getAsJsonObject();
            checkEq(again.getAsJsonObject("jdtls").get("home").getAsString(),
                    started.getAsJsonObject("jdtls").get("home").getAsString(),
                    "second start reuses active server");

            String uri = src.toUri().toString();
            JsonObject open = Json.object();
            open.addProperty("uri", uri);
            open.addProperty("text", text);
            open.addProperty("languageId", "java");
            open.addProperty("version", 1);
            check(service.didOpen(open).getAsJsonObject().get("ok").getAsBoolean(),
                    "didOpen ok");

            JsonObject td = Json.object();
            td.addProperty("uri", uri);
            JsonObject semParams = Json.object();
            semParams.add("textDocument", td);
            JsonObject semReq = lspRequestParams("textDocument/semanticTokens/full", semParams);

            JsonElement semantic = null;
            String lastError = "";
            long deadline = System.currentTimeMillis() + 60_000;
            while (System.currentTimeMillis() < deadline) {
                try {
                    JsonElement res = service.request(semReq);
                    if (res != null && res.isJsonObject()
                            && res.getAsJsonObject().has("data")
                            && res.getAsJsonObject().getAsJsonArray("data").size() > 0) {
                        semantic = res;
                        break;
                    }
                } catch (RpcException e) {
                    lastError = e.getMessage();
                }
                Thread.sleep(300);
            }
            check(semantic != null, "semantic tokens returned" +
                    (lastError.isEmpty() ? "" : " (last error: " + lastError + ")"));

            JsonObject hoverParams = Json.object();
            hoverParams.add("textDocument", td.deepCopy());
            JsonObject pos = Json.object();
            pos.addProperty("line", 2);
            pos.addProperty("character", 12);
            hoverParams.add("position", pos);
            JsonObject hoverReq = lspRequestParams("textDocument/hover", hoverParams);
            JsonElement hover = null;
            deadline = System.currentTimeMillis() + 30_000;
            while (System.currentTimeMillis() < deadline) {
                try {
                    JsonElement res = service.request(hoverReq);
                    if (res != null && res.isJsonObject()
                            && res.getAsJsonObject().has("contents")) {
                        hover = res;
                        break;
                    }
                } catch (RpcException e) {
                    lastError = e.getMessage();
                }
                Thread.sleep(300);
            }
            check(hover != null, "hover returned" +
                    (lastError.isEmpty() ? "" : " (last error: " + lastError + ")"));
            check(hover.toString().contains("System"), "hover describes System");

            // Break the document and wait for jdtls publishDiagnostics.
            String badText = text.replace("System", "Sysxstem");
            JsonObject change = Json.object();
            change.addProperty("uri", uri);
            change.addProperty("version", 2);
            change.addProperty("text", badText);
            check(service.didChange(change).getAsJsonObject().get("ok").getAsBoolean(),
                    "didChange ok");
            JsonObject diagData = null;
            deadline = System.currentTimeMillis() + 40_000;
            while (System.currentTimeMillis() < deadline) {
                diagData = findEvent(sink.events, "lsp.diagnostics", d -> {
                    if (!uri.equals(Json.stringOr(d, "uri", ""))
                            || !d.has("diagnostics")) {
                        return false;
                    }
                    for (JsonElement diag : d.getAsJsonArray("diagnostics")) {
                        if (Json.stringOr(diag.getAsJsonObject(), "message", "")
                                .contains("Sysxstem")) {
                            return true;
                        }
                    }
                    return false;
                });
                if (diagData != null) {
                    break;
                }
                Thread.sleep(250);
            }
            check(diagData != null, "diagnostic reports unresolved Sysxstem");

            JsonObject save = Json.object();
            save.addProperty("uri", uri);
            check(service.didSave(save).getAsJsonObject().get("ok").getAsBoolean(),
                    "didSave ok");
            JsonObject close = Json.object();
            close.addProperty("uri", uri);
            check(service.didClose(close).getAsJsonObject().get("ok").getAsBoolean(),
                    "didClose ok");

            JsonObject stop = service.stop(Json.object()).getAsJsonObject();
            check(stop.get("stopped").getAsBoolean(), "stop reports stopped=true");
            JsonObject stopAgain = service.stop(Json.object()).getAsJsonObject();
            check(!stopAgain.get("stopped").getAsBoolean(), "second stop false");
        } finally {
            service.close();
            cleanup(ws);
            cleanup(dataDir);
        }
    }

    public static void main(String[] args) {
        System.out.println("== engine ==");
        test("json helpers", EngineTests::testJsonHelpers);
        test("argv", EngineTests::testArgv);
        test("line output stream", EngineTests::testLineOutputStream);
        test("jsonrpc codec", EngineTests::testJsonRpcCodec);
        test("stdio sink", EngineTests::testStdioSink);
        test("dispatcher", EngineTests::testDispatcher);
        test("engine info", EngineTests::testEngineInfo);
        test("gradle discovery", EngineTests::testGradleDiscovery);
        test("gradle sync and run", EngineTests::testGradleSyncAndRun);
        test("lsp framing", EngineTests::testLspFraming);
        test("lsp connection", EngineTests::testLspConnection);
        test("jdtls discovery", EngineTests::testJdtlsDiscovery);
        test("jdk discovery", EngineTests::testJdkDiscovery);
        test("lsp service basics", EngineTests::testLspServiceBasics);
        test("lsp service with jdtls", EngineTests::testLspServiceWithJdtls);
        System.out.println(testsRun + " run, " + testsFailed + " failed");
        if (testsFailed != 0) {
            System.exit(1);
        }
    }
}
