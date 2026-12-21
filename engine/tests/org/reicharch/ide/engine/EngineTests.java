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
import com.google.gson.JsonNull;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.agent.AcpConnection;
import org.reicharch.ide.engine.agent.AcpException;
import org.reicharch.ide.engine.agent.AcpFraming;
import org.reicharch.ide.engine.agent.AcpService;
import org.reicharch.ide.engine.agent.OpencodeDiscovery;
import org.reicharch.ide.engine.agent.OpencodeInstallation;
import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleInstallation;
import org.reicharch.ide.engine.gradle.GradleService;
import org.reicharch.ide.engine.jdk.JdkDiscovery;
import org.reicharch.ide.engine.jdk.JdkInfo;
import org.reicharch.ide.engine.jdk.JdkService;
import org.reicharch.ide.engine.lsp.JdtlsDiscovery;
import org.reicharch.ide.engine.lsp.JdtlsInstallation;
import org.reicharch.ide.engine.lsp.LspConnection;
import org.reicharch.ide.engine.lsp.LspException;
import org.reicharch.ide.engine.lsp.LspFraming;
import org.reicharch.ide.engine.lsp.LspService;
import org.reicharch.ide.engine.debug.DebugService;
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

import java.io.BufferedReader;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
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
import java.util.concurrent.CompletableFuture;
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
        JsonObject nullHolder = Json.object();
        nullHolder.add("result", JsonNull.INSTANCE);
        check(Json.compact(nullHolder).contains("\"result\":null"),
                "compact serializes explicit JSON null members");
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
            Files.createDirectories(workspace.resolve("src/main/java"));
            Files.createDirectories(workspace.resolve("src/test/java"));
            Files.createDirectories(workspace.resolve("libs"));
            Files.write(workspace.resolve("libs/extra.jar"), new byte[]{0x50, 0x4b, 0x05, 0x06, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
            Files.writeString(workspace.resolve("build.gradle"),
                    "plugins { id 'java' }\n"
                    + "dependencies { implementation files('libs/extra.jar') }\n"
                    + "tasks.register('hello') {\n"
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
            JsonObject projectModel = syncResult.getAsJsonObject("project");
            check(projectModel.has("eclipse")
                    && projectModel.get("eclipse").isJsonObject(),
                    "sync includes Eclipse project model");
            JsonObject eclipse = projectModel.getAsJsonObject("eclipse");
            boolean hasMainSource = false;
            for (JsonElement sdir : eclipse.getAsJsonArray("source_dirs")) {
                if ("src/main/java".equals(Json.stringOr(
                        sdir.getAsJsonObject(), "path", ""))) {
                    hasMainSource = true;
                }
            }
            check(hasMainSource, "Eclipse model lists src/main/java source dir: " + eclipse);
            check(eclipse.has("classpath")
                    && eclipse.get("classpath").isJsonArray(),
                    "Eclipse model includes classpath array");
            boolean hasExtraJar = false;
            for (JsonElement dep : eclipse.getAsJsonArray("classpath")) {
                JsonObject d = dep.getAsJsonObject();
                if (Json.stringOr(d, "kind", "").equals("library")
                        && Json.stringOr(d, "file", "").contains("extra.jar")) {
                    hasExtraJar = true;
                }
            }
            check(hasExtraJar, "Eclipse model includes library classpath entry: " + eclipse);
            check(eclipse.has("output")
                    && !Json.stringOr(eclipse, "output", "").isEmpty(),
                    "Eclipse model includes output location");

            // Idle cancel returns cancelling=false.
            JsonObject idleCancel = service.cancel(Json.object()).getAsJsonObject();
            check(!idleCancel.get("cancelling").getAsBoolean(), "idle cancel false");

            JsonObject runParams = Json.object();
            runParams.addProperty("workspace", workspace.toString());
            runParams.addProperty("offline", true);
            JsonArray runTasks = new JsonArray();
            runTasks.add("hello");
            runParams.add("tasks", runTasks);
            JsonArray runArgs = new JsonArray();
            runArgs.add("--info");
            runParams.add("args", runArgs);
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
            check(output.stream().anyMatch(line -> line.contains("Starting Build")
                    || line.contains("Operational build model parameters")),
                    "gradle --info argument passed through: " + output);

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

    private static void testLspConnectionCancel() throws Exception {
        PipedOutputStream clientOut = new PipedOutputStream();
        PipedInputStream serverIn = new PipedInputStream(clientOut, 65536);
        PipedOutputStream serverOut = new PipedOutputStream();
        PipedInputStream clientIn = new PipedInputStream(serverOut, 65536);
        CountDownLatch cancelled = new CountDownLatch(1);
        AtomicReference<Throwable> failure = new AtomicReference<>();
        LspConnection conn = new LspConnection(clientIn, clientOut,
                (method, params) -> JsonNull.INSTANCE,
                (method, params) -> { }, msg -> { }, () -> { });
        conn.start();
        Thread server = new Thread(() -> {
            try {
                JsonObject req = readLspFrame(serverIn);
                check(req != null && "slow".equals(req.get("method").getAsString()),
                        "cancel server got slow request");
                long id = req.get("id").getAsLong();
                JsonObject cancel = readLspFrame(serverIn);
                check(cancel != null && "$/cancelRequest".equals(
                        cancel.get("method").getAsString()),
                        "server got $/cancelRequest");
                checkEq(cancel.getAsJsonObject("params").get("id").getAsLong(),
                        id, "cancel id matches request id");
                cancelled.countDown();
                while (readLspFrame(serverIn) != null) {
                    // drain
                }
            } catch (Throwable t) {
                failure.set(t);
            }
        }, "cancel-fake-server");
        server.setDaemon(true);
        server.start();
        try {
            LspConnection.RequestHandle handle = conn.sendRequest("slow",
                    Json.object());
            conn.cancel(handle.id);
            check(cancelled.await(2, TimeUnit.SECONDS),
                    "server notified of cancellation");
            boolean threwCancel = false;
            try {
                handle.future.get(2, TimeUnit.SECONDS);
            } catch (ExecutionException e) {
                threwCancel = e.getCause() instanceof LspException lsp
                        && lsp.code() == LspException.REQUEST_CANCELLED;
            }
            check(threwCancel, "cancelled future fails with REQUEST_CANCELLED");
        } finally {
            conn.close();
            serverIn.close();
            clientOut.close();
            clientIn.close();
            serverOut.close();
            server.join(2000);
        }
        if (failure.get() != null) {
            throw new AssertionError("cancel server failed", failure.get());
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

    private static void testJdkService() {
        JdkInfo sys21 = jdk("/usr/lib/jvm/java-21", 21, true, false);
        JdkInfo tem21 = jdk("/opt/temurin/jdk-21", 21, true, true);
        JdkInfo tem25 = jdk("/opt/temurin/jdk-25", 25, true, true);
        JsonObject result = JdkService.summarize(List.of(sys21, tem21, tem25));
        check(result.has("jdks"), "jdks array present");
        checkEq(result.getAsJsonArray("jdks").size(), 3, "three jdks serialized");
        JsonObject first = result.getAsJsonArray("jdks").get(0).getAsJsonObject();
        check(first.get("has_compiler").getAsBoolean(), "json has_compiler");
        check(first.has("temurin"), "json temurin field");
        checkEq(result.get("recommended_compiler").getAsString(),
                "/opt/temurin/jdk-21", "recommended compiler prefers Temurin 21");
        checkEq(result.get("language_server_runtime").getAsString(),
                "/opt/temurin/jdk-25", "language server runtime is newest");
        JsonObject empty = JdkService.summarize(List.of());
        checkEq(empty.getAsJsonArray("jdks").size(), 0, "empty jdk list");
        check(!empty.has("recommended_compiler"), "no compiler recommendation when empty");
        check(!empty.has("language_server_runtime"), "no runtime recommendation when empty");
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

    // ------------------------------------------------------------------
    // ACP framing / connection / service tests

    private static void testDebugService() throws Exception {
        Path dir = tempDir("rh-debug-");
        Path src = dir.resolve("DebugMain.java");
        Path classes = dir.resolve("classes");
        Files.createDirectories(classes);
        Files.writeString(src,
                "public class DebugMain {\n"
                + "    public static void main(String[] args) {\n"
                + "        int total = 0;\n"
                + "        for (int i = 0; i < 3; i++) {\n"
                + "            total += i;\n"
                + "        }\n"
                + "        int doubled = total * 2;\n"
                + "        System.out.println(\"TOTAL=\" + doubled);\n"
                + "    }\n"
                + "}\n");
        String javac = System.getProperty("java.home") + "/bin/javac";
        Process compile = new ProcessBuilder(javac, "-g", "-d", classes.toString(),
                src.toString()).redirectErrorStream(true).start();
        String compileOut = new String(compile.getInputStream().readAllBytes(),
                StandardCharsets.UTF_8);
        checkEq(compile.waitFor(), 0, "test debug program compiled: " + compileOut);
        CaptureSink sink = new CaptureSink();
        DebugService debug = new DebugService(sink);
        try {
            JsonObject params = Json.object();
            params.addProperty("workspace", dir.toString());
            params.addProperty("main_class", "DebugMain");
            JsonArray cp = new JsonArray();
            cp.add(classes.toString());
            params.add("classpath", cp);
            debug.launch(params);
            check(waitForEvent(sink.events, "debug.started", d -> true, 3000) != null,
                    "debug.started emitted");
            JsonObject bp = Json.object();
            bp.addProperty("class_name", "DebugMain");
            bp.addProperty("line", 5);
            bp.addProperty("condition", "i == 1");
            JsonObject bpResult = debug.setBreakpoint(bp).getAsJsonObject();
            check(bpResult.get("id").getAsLong() > 0, "breakpoint id assigned");
            JsonObject suspended = waitForEvent(sink.events, "debug.suspended",
                    d -> "breakpoint".equals(Json.stringOr(d, "reason", "")), 15000);
            check(suspended != null, "conditional breakpoint hit");
            checkEq(suspended.get("line").getAsInt(), 5, "suspended at breakpoint line");
            JsonObject frame = suspended.getAsJsonArray("stack").get(0).getAsJsonObject();
            checkEq(Json.stringOr(frame, "class_name", ""), "DebugMain",
                    "top frame is DebugMain");
            boolean sawI = false;
            for (JsonElement e : suspended.getAsJsonArray("variables")) {
                JsonObject v = e.getAsJsonObject();
                if ("i".equals(Json.stringOr(v, "name", ""))
                        && "1".equals(Json.stringOr(v, "value", ""))) {
                    sawI = true;
                }
            }
            check(sawI, "local variable i=1 visible");
            JsonObject evalParams = Json.object();
            evalParams.addProperty("expression", "i");
            JsonObject eval = debug.evaluate(evalParams).getAsJsonObject();
            checkEq(Json.stringOr(eval, "value", ""), "1", "evaluate local variable");
            evalParams.addProperty("expression", "total");
            eval = debug.evaluate(evalParams).getAsJsonObject();
            checkEq(Json.stringOr(eval, "value", ""), "0", "evaluate second local");
            JsonObject stepParams = Json.object();
            stepParams.addProperty("kind", "over");
            debug.step(stepParams);
            JsonObject stepped = waitForEvent(sink.events, "debug.suspended",
                    d -> "step".equals(Json.stringOr(d, "reason", "")), 10000);
            check(stepped != null, "step over suspends");
            check(stepped.get("line").getAsInt() != 5, "stepped to a new line");
            debug.resume(Json.object());
            JsonObject terminated = waitForEvent(sink.events, "debug.terminated",
                    d -> true, 15000);
            check(terminated != null, "debuggee terminated");
        } finally {
            debug.close();
            cleanup(dir);
        }
    }

    private static void testDebugServiceEnvAndWorkingDir() throws Exception {
        Path dir = tempDir("rh-debug-env-");
        Path src = dir.resolve("EnvMain.java");
        Path classes = dir.resolve("classes");
        Path work = dir.resolve("run-here");
        Files.createDirectories(classes);
        Files.createDirectories(work);
        Files.writeString(src,
                "public class EnvMain {\n"
                + "    public static void main(String[] args) {\n"
                + "        System.out.println(\"ENV=\" + System.getenv(\"RH_TEST_VAR\"));\n"
                + "        System.out.println(\"CWD=\" + System.getProperty(\"user.dir\"));\n"
                + "        System.out.println(\"ARGS=\" + String.join(\",\", args));\n"
                + "    }\n"
                + "}\n");
        String javac = System.getProperty("java.home") + "/bin/javac";
        Process compile = new ProcessBuilder(javac, "-g", "-d", classes.toString(),
                src.toString()).redirectErrorStream(true).start();
        String compileOut = new String(compile.getInputStream().readAllBytes(),
                StandardCharsets.UTF_8);
        checkEq(compile.waitFor(), 0, "env debug program compiled: " + compileOut);
        CaptureSink sink = new CaptureSink();
        DebugService debug = new DebugService(sink);
        try {
            JsonObject params = Json.object();
            params.addProperty("workspace", dir.toString());
            params.addProperty("main_class", "EnvMain");
            params.addProperty("working_dir", work.toString());
            params.addProperty("args", "one two");
            JsonObject env = Json.object();
            env.addProperty("RH_TEST_VAR", "hello-env");
            params.add("env", env);
            JsonArray cp = new JsonArray();
            cp.add(classes.toString());
            params.add("classpath", cp);
            debug.launch(params);
            check(waitForEvent(sink.events, "debug.started", d -> true, 3000) != null,
                    "env debug.started emitted");
            check(waitForEvent(sink.events, "debug.terminated", d -> true, 15000) != null,
                    "env debuggee terminated");
            StringBuilder output = new StringBuilder();
            for (JsonObject ev : sink.events) {
                if ("debug.output".equals(Json.stringOr(ev, "event", ""))
                        && ev.has("data") && ev.get("data").isJsonObject()) {
                    output.append(Json.stringOr(
                            ev.getAsJsonObject("data"), "line", "")).append('\n');
                }
            }
            String text = output.toString();
            check(text.contains("ENV=hello-env"), "environment passed: " + text);
            check(text.contains("CWD=" + work.toRealPath()), "working dir honored: " + text);
            check(text.contains("ARGS=one,two"), "program args passed: " + text);
        } finally {
            debug.close();
            cleanup(dir);
        }
    }

    private static void testDebugServiceAttach() throws Exception {
        Path dir = tempDir("rh-debug-attach-");
        Path src = dir.resolve("DebugMain.java");
        Path classes = dir.resolve("classes");
        Files.createDirectories(classes);
        Files.writeString(src,
                "public class DebugMain {\n"
                + "    public static void main(String[] args) {\n"
                + "        int value = 7;\n"
                + "        value++;\n"
                + "        System.out.println(\"VALUE=\" + value);\n"
                + "    }\n"
                + "}\n");
        String javac = System.getProperty("java.home") + "/bin/javac";
        Process compile = new ProcessBuilder(javac, "-g", "-d", classes.toString(),
                src.toString()).redirectErrorStream(true).start();
        String compileOut = new String(compile.getInputStream().readAllBytes(),
                StandardCharsets.UTF_8);
        checkEq(compile.waitFor(), 0, "attach debug program compiled: " + compileOut);
        int port;
        try (java.net.ServerSocket socket = new java.net.ServerSocket(0)) {
            port = socket.getLocalPort();
        }
        String javaExe = System.getProperty("java.home") + "/bin/java";
        Process target = new ProcessBuilder(javaExe,
                "-agentlib:jdwp=transport=dt_socket,server=y,suspend=y,address=127.0.0.1:" + port,
                "-cp", classes.toString(), "DebugMain")
                .redirectErrorStream(true).start();
        CaptureSink sink = new CaptureSink();
        DebugService debug = new DebugService(sink);
        try {
            BufferedReader reader = new BufferedReader(new InputStreamReader(
                    target.getInputStream(), StandardCharsets.UTF_8));
            String listening = null;
            for (int i = 0; i < 10; i++) {
                String line = reader.readLine();
                if (line == null) {
                    break;
                }
                if (line.contains("Listening for transport dt_socket")) {
                    listening = line;
                    break;
                }
            }
            check(listening != null, "debuggee reported JDWP listening line");
            JsonObject attach = Json.object();
            attach.addProperty("host", "127.0.0.1");
            attach.addProperty("port", port);
            debug.attach(attach);
            JsonObject started = waitForEvent(sink.events, "debug.started",
                    d -> d.has("attached") && d.get("attached").getAsBoolean(), 3000);
            check(started != null, "debug.started attached event emitted");
            JsonObject bp = Json.object();
            bp.addProperty("class_name", "DebugMain");
            bp.addProperty("line", 4);
            debug.setBreakpoint(bp);
            JsonObject suspended = waitForEvent(sink.events, "debug.suspended",
                    d -> "breakpoint".equals(Json.stringOr(d, "reason", "")), 15000);
            check(suspended != null, "attached debugger hit breakpoint");
            boolean sawValue = false;
            for (JsonElement e : suspended.getAsJsonArray("variables")) {
                JsonObject v = e.getAsJsonObject();
                if ("value".equals(Json.stringOr(v, "name", ""))) {
                    sawValue = true;
                }
            }
            check(sawValue, "attached debugger exposes local value");
            JsonObject evalParams = Json.object();
            evalParams.addProperty("expression", "value");
            JsonObject eval = debug.evaluate(evalParams).getAsJsonObject();
            checkEq(Json.stringOr(eval, "value", ""), "7", "attached evaluate value");
            debug.disconnect(Json.object());
        } finally {
            debug.close();
            if (target.isAlive()) {
                target.destroyForcibly();
                target.waitFor(3, TimeUnit.SECONDS);
            }
            cleanup(dir);
        }
    }

    private static void testAcpFraming() throws Exception {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        String line = "{\"jsonrpc\":\"2.0\",\"text\":\"héllo\"}";
        AcpFraming.writeLine(out, line);
        checkEq(out.toByteArray()[out.size() - 1], (byte) '\n', "LF terminator");
        ByteArrayInputStream in = new ByteArrayInputStream(out.toByteArray());
        checkEq(AcpFraming.readLine(in), line, "UTF-8 line roundtrip");
        check(AcpFraming.readLine(in) == null, "clean EOF returns null");

        ByteArrayInputStream crlf = new ByteArrayInputStream(
                "one\r\ntwo\n\nthree".getBytes(StandardCharsets.UTF_8));
        checkEq(AcpFraming.readLine(crlf), "one", "CRLF stripped");
        checkEq(AcpFraming.readLine(crlf), "two", "LF stripped");
        checkEq(AcpFraming.readLine(crlf), "", "empty line preserved");
        checkEq(AcpFraming.readLine(crlf), "three", "unterminated last line");
        check(AcpFraming.readLine(crlf) == null, "EOF after last line");
    }

    private static JsonObject readAcpFrame(InputStream in) throws IOException {
        while (true) {
            String line = AcpFraming.readLine(in);
            if (line == null) {
                return null;
            }
            if (line.trim().isEmpty()) {
                continue;
            }
            return Json.parse(line).getAsJsonObject();
        }
    }

    private static void writeAcpFrame(OutputStream out, JsonObject message)
            throws IOException {
        AcpFraming.writeLine(out, Json.compact(message));
    }

    private static void testAcpConnection() throws Exception {
        PipedOutputStream clientOut = new PipedOutputStream();
        PipedInputStream serverIn = new PipedInputStream(clientOut, 65536);
        PipedOutputStream serverOut = new PipedOutputStream();
        PipedInputStream clientIn = new PipedInputStream(serverOut, 65536);

        CountDownLatch permissionRequested = new CountDownLatch(1);
        AtomicReference<AcpConnection.Responder> permissionResponder =
                new AtomicReference<>();
        BlockingQueue<String> notifications = new LinkedBlockingQueue<>();
        CopyOnWriteArrayList<String> logs = new CopyOnWriteArrayList<>();
        AtomicInteger closeCount = new AtomicInteger();
        AcpConnection conn = new AcpConnection(clientIn, clientOut,
                (method, id, params, responder) -> {
                    if ("session/request_permission".equals(method)) {
                        permissionResponder.set(responder);
                        permissionRequested.countDown();
                        return;
                    }
                    if ("ping".equals(method)) {
                        JsonObject res = Json.object();
                        res.addProperty("pong", true);
                        responder.result(res);
                        return;
                    }
                    responder.error(AcpException.METHOD_NOT_FOUND,
                            "unsupported " + method);
                },
                (method, params) -> notifications.add(method),
                logs::add, closeCount::incrementAndGet);
        conn.start();

        AtomicReference<Throwable> serverFailure = new AtomicReference<>();
        Thread server = new Thread(() -> {
            try {
                JsonObject m = readAcpFrame(serverIn);
                check(m != null && "initialize".equals(m.get("method").getAsString()),
                        "agent got initialize");
                JsonObject initResult = Json.object();
                initResult.addProperty("protocolVersion", 1);
                JsonObject resp = Json.object();
                resp.addProperty("jsonrpc", "2.0");
                resp.add("id", m.get("id"));
                resp.add("result", initResult);
                writeAcpFrame(serverOut, resp);

                m = readAcpFrame(serverIn);
                check(m != null && "startChecks".equals(m.get("method").getAsString())
                        && !m.has("id"), "agent got startChecks notification");

                JsonObject ping = Json.object();
                ping.addProperty("jsonrpc", "2.0");
                ping.addProperty("id", 42);
                ping.addProperty("method", "ping");
                ping.add("params", Json.object());
                writeAcpFrame(serverOut, ping);
                JsonObject r = readAcpFrame(serverIn);
                check(r != null && r.get("id").getAsLong() == 42L
                        && r.getAsJsonObject("result").get("pong").getAsBoolean(),
                        "ping answered by client");

                JsonObject unknown = Json.object();
                unknown.addProperty("jsonrpc", "2.0");
                unknown.addProperty("id", 43);
                unknown.addProperty("method", "nope");
                unknown.add("params", Json.object());
                writeAcpFrame(serverOut, unknown);
                r = readAcpFrame(serverIn);
                check(r != null && r.get("id").getAsLong() == 43L && r.has("error")
                        && r.getAsJsonObject("error").get("code").getAsInt()
                                == AcpException.METHOD_NOT_FOUND,
                        "unknown server request rejected");

                JsonObject checksDone = Json.object();
                checksDone.addProperty("jsonrpc", "2.0");
                checksDone.addProperty("method", "test/checksDone");
                checksDone.add("params", Json.object());
                writeAcpFrame(serverOut, checksDone);

                m = readAcpFrame(serverIn);
                check(m != null && "session/prompt".equals(m.get("method").getAsString()),
                        "agent got prompt request");
                JsonElement promptId = m.get("id");
                JsonObject perm = Json.object();
                perm.addProperty("jsonrpc", "2.0");
                perm.addProperty("id", "perm-1");
                perm.addProperty("method", "session/request_permission");
                perm.add("params", Json.object());
                writeAcpFrame(serverOut, perm);
                JsonObject update = Json.object();
                update.addProperty("jsonrpc", "2.0");
                update.addProperty("method", "session/update");
                JsonObject up = Json.object();
                up.addProperty("sessionId", "s1");
                JsonObject upd = Json.object();
                upd.addProperty("sessionUpdate", "agent_message_chunk");
                up.add("update", upd);
                update.add("params", up);
                writeAcpFrame(serverOut, update);

                // The client reader must keep delivering notifications while
                // the permission responder is outstanding.
                r = readAcpFrame(serverIn);
                check(r != null && "perm-1".equals(r.get("id").getAsString())
                        && r.has("result")
                        && "selected".equals(Json.stringOr(
                                r.getAsJsonObject("result")
                                        .getAsJsonObject("outcome"),
                                "outcome", ""))
                        && "allow".equals(Json.stringOr(
                                r.getAsJsonObject("result")
                                        .getAsJsonObject("outcome"),
                                "optionId", "")),
                        "async permission response received");
                JsonObject promptResult = Json.object();
                promptResult.addProperty("stopReason", "end_turn");
                JsonObject presp = Json.object();
                presp.addProperty("jsonrpc", "2.0");
                presp.add("id", promptId);
                presp.add("result", promptResult);
                writeAcpFrame(serverOut, presp);

                m = readAcpFrame(serverIn);
                check(m != null && "fail".equals(m.get("method").getAsString()),
                        "agent got fail request");
                JsonObject err = Json.object();
                err.addProperty("code", AcpException.INVALID_PARAMS);
                err.addProperty("message", "bad params");
                JsonObject eresp = Json.object();
                eresp.addProperty("jsonrpc", "2.0");
                eresp.add("id", m.get("id"));
                eresp.add("error", err);
                writeAcpFrame(serverOut, eresp);

                m = readAcpFrame(serverIn);
                check(m != null && "slow".equals(m.get("method").getAsString()),
                        "agent got slow request");
                while (readAcpFrame(serverIn) != null) {
                    // drain until EOF
                }
            } catch (Throwable t) {
                serverFailure.set(t);
            }
        }, "fake-acp-agent");
        server.setDaemon(true);
        server.start();
        try {
            JsonObject initParams = Json.object();
            initParams.addProperty("protocolVersion", 1);
            JsonElement initRes = conn.request("initialize", initParams)
                    .get(3, TimeUnit.SECONDS);
            checkEq(initRes.getAsJsonObject().get("protocolVersion").getAsInt(), 1,
                    "initialize result");

            conn.notify("startChecks", Json.object());
            boolean checksDone = false;
            String note;
            while (!checksDone && (note = notifications.poll(3, TimeUnit.SECONDS)) != null) {
                checksDone = "test/checksDone".equals(note);
            }
            check(checksDone, "client answered server requests");

            CompletableFuture<JsonElement> promptFuture =
                    conn.request("session/prompt", Json.object());
            check(permissionRequested.await(3, TimeUnit.SECONDS),
                    "permission handler invoked");
            checkEq(notifications.poll(3, TimeUnit.SECONDS), "session/update",
                    "notifications continue while permission pending");
            check(!promptFuture.isDone(), "prompt future waits for agent response");
            JsonObject outcome = Json.object();
            outcome.addProperty("outcome", "selected");
            outcome.addProperty("optionId", "allow");
            JsonObject permResult = Json.object();
            permResult.add("outcome", outcome);
            permissionResponder.get().result(permResult);
            JsonElement promptRes = promptFuture.get(3, TimeUnit.SECONDS);
            checkEq(promptRes.getAsJsonObject().get("stopReason").getAsString(),
                    "end_turn", "prompt completed after async permission");

            boolean errorPropagated = false;
            try {
                conn.request("fail", Json.object()).get(3, TimeUnit.SECONDS);
            } catch (ExecutionException e) {
                errorPropagated = e.getCause() instanceof AcpException acp
                        && acp.code() == AcpException.INVALID_PARAMS;
            }
            check(errorPropagated, "agent error response propagated");

            boolean timedOut = false;
            try {
                conn.requestBlocking("slow", Json.object(), 80);
            } catch (AcpException e) {
                timedOut = e.code() == AcpException.REQUEST_FAILED;
            }
            check(timedOut, "ACP timeout maps to REQUEST_FAILED");

            conn.close();
            conn.close();
            check(conn.isClosed(), "connection closed");
            checkEq(closeCount.get(), 1, "close handler runs once");
            boolean cancelled = false;
            try {
                conn.request("x", Json.object()).get(2, TimeUnit.SECONDS);
            } catch (ExecutionException e) {
                cancelled = e.getCause() instanceof AcpException acp
                        && acp.code() == AcpException.REQUEST_CANCELLED;
            }
            check(cancelled, "request after close fails cancelled");
            boolean notifyRejected = false;
            try {
                conn.notify("x", Json.object());
            } catch (AcpException e) {
                notifyRejected = e.code() == AcpException.REQUEST_CANCELLED;
            }
            check(notifyRejected, "notify after close throws");
            check(!logs.contains(null), "logs received strings");
        } finally {
            conn.close();
            serverIn.close();
            clientOut.close();
            clientIn.close();
            serverOut.close();
            server.join(2000);
        }
        if (serverFailure.get() != null) {
            throw new AssertionError("fake ACP agent failed: " + serverFailure.get(),
                    serverFailure.get());
        }
    }

    private static String shellQuote(String value) {
        return "'" + value.replace("'", "'\\''") + "'";
    }

    private static Path createFakeOpencode(Path dir) throws Exception {
        String javaExe = Paths.get(System.getProperty("java.home"), "bin", "java")
                .toString();
        // The fake process runs with cwd=workspace, so relative classpath
        // entries from the parent JVM must be made absolute.
        StringBuilder absCp = new StringBuilder();
        for (String entry : System.getProperty("java.class.path", "")
                .split(java.util.regex.Pattern.quote(File.pathSeparator))) {
            if (entry.isEmpty()) {
                continue;
            }
            if (absCp.length() > 0) {
                absCp.append(File.pathSeparator);
            }
            absCp.append(Paths.get(entry).toAbsolutePath().normalize());
        }
        String cp = absCp.toString();
        String script = "#!/bin/sh\n"
                + "if [ \"$1\" = \"--version\" ]; then echo 'opencode 9.9.9'; exit 0; fi\n"
                + "if [ \"$1\" = \"acp\" ]; then exec "
                + shellQuote(javaExe) + " -cp " + shellQuote(cp)
                + " org.reicharch.ide.engine.EngineTests --fake-acp; fi\n"
                + "exit 1\n";
        Path file = dir.resolve("opencode");
        Files.writeString(file, script, StandardCharsets.UTF_8);
        if (!file.toFile().setExecutable(true)) {
            throw new AssertionError("cannot mark fake opencode executable");
        }
        return file;
    }

    private static JsonObject chunk(String kind, String text) {
        JsonObject update = Json.object();
        update.addProperty("sessionUpdate", kind);
        JsonObject content = Json.object();
        content.addProperty("type", "text");
        content.addProperty("text", text);
        update.add("content", content);
        return update;
    }

    private static void fakeUpdate(String sessionId, JsonObject update)
            throws IOException {
        JsonObject note = Json.object();
        note.addProperty("jsonrpc", "2.0");
        note.addProperty("method", "session/update");
        JsonObject params = Json.object();
        params.addProperty("sessionId", sessionId);
        params.add("update", update);
        note.add("params", params);
        writeAcpFrame(System.out, note);
    }

    private static JsonArray fakeConfigOptions(String model, String mode) {
        JsonArray options = new JsonArray();
        JsonObject modelOpt = Json.object();
        modelOpt.addProperty("id", "model");
        modelOpt.addProperty("name", "Model");
        modelOpt.addProperty("category", "model");
        modelOpt.addProperty("type", "select");
        modelOpt.addProperty("currentValue", model);
        JsonArray modelValues = new JsonArray();
        for (String value : new String[]{"fake/model", "fake/default"}) {
            JsonObject opt = Json.object();
            opt.addProperty("value", value);
            opt.addProperty("name", value);
            modelValues.add(opt);
        }
        modelOpt.add("options", modelValues);
        options.add(modelOpt);
        JsonObject modeOpt = Json.object();
        modeOpt.addProperty("id", "mode");
        modeOpt.addProperty("name", "Mode");
        modeOpt.addProperty("category", "mode");
        modeOpt.addProperty("type", "select");
        modeOpt.addProperty("currentValue", mode);
        JsonArray modeValues = new JsonArray();
        for (String value : new String[]{"build", "plan"}) {
            JsonObject opt = Json.object();
            opt.addProperty("value", value);
            opt.addProperty("name", value);
            modeValues.add(opt);
        }
        modeOpt.add("options", modeValues);
        options.add(modeOpt);
        return options;
    }

    private static void fakeRespond(JsonElement id, JsonElement result)
            throws IOException {
        JsonObject msg = Json.object();
        msg.addProperty("jsonrpc", "2.0");
        msg.add("id", id);
        msg.add("result", result == null ? JsonNull.INSTANCE : result);
        writeAcpFrame(System.out, msg);
    }

    private static void fakeRespondError(JsonElement id, int code, String message)
            throws IOException {
        JsonObject error = Json.object();
        error.addProperty("code", code);
        error.addProperty("message", message);
        JsonObject msg = Json.object();
        msg.addProperty("jsonrpc", "2.0");
        msg.add("id", id);
        msg.add("error", error);
        writeAcpFrame(System.out, msg);
    }

    private static JsonObject fakeServerRequest(long id, String method) {
        JsonObject msg = Json.object();
        msg.addProperty("jsonrpc", "2.0");
        msg.addProperty("id", id);
        msg.addProperty("method", method);
        msg.add("params", Json.object());
        return msg;
    }

    private static void fakeSendPermission(JsonElement requestId,
                                           String sessionId, String toolCallId)
            throws IOException {
        JsonObject req = fakeServerRequest(0, "session/request_permission");
        req.add("id", requestId);
        JsonObject params = req.getAsJsonObject("params");
        params.addProperty("sessionId", sessionId);
        JsonObject tool = Json.object();
        tool.addProperty("toolCallId", toolCallId);
        tool.addProperty("title", "edit");
        tool.addProperty("kind", "edit");
        params.add("toolCall", tool);
        JsonArray options = new JsonArray();
        JsonObject allow = Json.object();
        allow.addProperty("optionId", "allow");
        allow.addProperty("name", "Allow");
        allow.addProperty("kind", "allow_once");
        options.add(allow);
        JsonObject reject = Json.object();
        reject.addProperty("optionId", "reject");
        reject.addProperty("name", "Reject");
        reject.addProperty("kind", "reject_once");
        options.add(reject);
        params.add("options", options);
        writeAcpFrame(System.out, req);
    }

    private static boolean fakeSelected(JsonObject response, long id, String optionId) {
        if (response == null || !response.has("result") || !response.has("id")
                || response.get("id").getAsLong() != id) {
            return false;
        }
        JsonObject result = response.getAsJsonObject("result");
        if (!result.has("outcome") || !result.get("outcome").isJsonObject()) {
            return false;
        }
        JsonObject outcome = result.getAsJsonObject("outcome");
        return "selected".equals(Json.stringOr(outcome, "outcome", ""))
                && optionId.equals(Json.stringOr(outcome, "optionId", ""));
    }

    /**
     * Minimal ACP agent used by the AcpService tests. Runs as the fake
     * `opencode acp` child process (EngineTests --fake-acp) and exercises
     * streaming updates, permission prompts, fs read/write sandboxing,
     * config options, busy/cancel and error paths.
     */
    private static void runFakeAcpServer() throws Exception {
        String modelValue = "fake/default";
        String modeValue = "build";
        String sessionId = "";
        int sessionSeq = 0;
        JsonElement slowPromptId = null;
        while (true) {
            JsonObject m = readAcpFrame(System.in);
            if (m == null) {
                return;
            }
            if (!m.has("method")) {
                continue; // stray response while no request outstanding
            }
            String method = m.get("method").getAsString();
            JsonElement id = m.has("id") ? m.get("id") : null;
            JsonObject params = m.has("params") && m.get("params").isJsonObject()
                    ? m.getAsJsonObject("params") : new JsonObject();
            switch (method) {
            case "initialize": {
                JsonObject res = Json.object();
                res.addProperty("protocolVersion", 1);
                JsonObject caps = Json.object();
                caps.addProperty("loadSession", true);
                res.add("agentCapabilities", caps);
                res.add("authMethods", new JsonArray());
                fakeRespond(id, res);
                break;
            }
            case "session/new": {
                sessionSeq++;
                sessionId = "ses_fake_" + sessionSeq;
                JsonObject res = Json.object();
                res.addProperty("sessionId", sessionId);
                res.add("configOptions", fakeConfigOptions(modelValue, modeValue));
                fakeRespond(id, res);
                break;
            }
            case "session/list": {
                String cursor = Json.stringOr(params, "cursor", "");
                JsonArray sessions = new JsonArray();
                if (cursor.isEmpty()) {
                    JsonObject first = Json.object();
                    first.addProperty("sessionId", "ses_fake_1");
                    first.addProperty("cwd", System.getProperty("user.dir"));
                    first.addProperty("title", "First session");
                    first.addProperty("updatedAt", "2026-12-16T00:00:00Z");
                    sessions.add(first);
                    JsonObject res = Json.object();
                    res.add("sessions", sessions);
                    res.addProperty("nextCursor", "page2");
                    fakeRespond(id, res);
                } else {
                    JsonObject second = Json.object();
                    second.addProperty("sessionId", "ses_fake_2");
                    second.addProperty("cwd", System.getProperty("user.dir"));
                    second.addProperty("title", "Second session");
                    second.addProperty("updatedAt", "2026-12-16T00:01:00Z");
                    sessions.add(second);
                    JsonObject res = Json.object();
                    res.add("sessions", sessions);
                    fakeRespond(id, res);
                }
                break;
            }
            case "session/load": {
                String requested = Json.stringOr(params, "sessionId", "");
                if (requested.isEmpty()) {
                    fakeRespondError(id, -32602, "sessionId required");
                    break;
                }
                if ("ses_missing".equals(requested)) {
                    fakeRespondError(id, -32000, "Invalid session ID");
                    break;
                }
                sessionId = requested;
                JsonObject ub = Json.object();
                ub.addProperty("sessionUpdate", "user_message_chunk");
                JsonObject ucontent = Json.object();
                ucontent.addProperty("type", "text");
                ucontent.addProperty("text", "previous question");
                ub.add("content", ucontent);
                fakeUpdate(sessionId, ub);
                fakeUpdate(sessionId, chunk("agent_message_chunk", "previous answer"));
                JsonObject res = Json.object();
                res.add("configOptions", fakeConfigOptions(modelValue, modeValue));
                fakeRespond(id, res);
                break;
            }
            case "session/set_config_option": {
                String configId = Json.stringOr(params, "configId", "");
                String value = Json.stringOr(params, "value", "");
                if ("model".equals(configId)) {
                    modelValue = value;
                } else if ("mode".equals(configId)) {
                    modeValue = value;
                }
                JsonObject res = Json.object();
                res.add("configOptions", fakeConfigOptions(modelValue, modeValue));
                fakeRespond(id, res);
                JsonObject upd = Json.object();
                upd.addProperty("sessionUpdate", "config_option_update");
                upd.add("configOptions", fakeConfigOptions(modelValue, modeValue));
                fakeUpdate(sessionId, upd);
                break;
            }
            case "session/prompt": {
                JsonArray prompt = params.has("prompt")
                        && params.get("prompt").isJsonArray()
                        ? params.getAsJsonArray("prompt") : new JsonArray();
                String text = "";
                boolean hasLink = false;
                boolean hasEmbedded = false;
                String embeddedText = "";
                for (JsonElement e : prompt) {
                    if (e == null || !e.isJsonObject()) {
                        continue;
                    }
                    JsonObject block = e.getAsJsonObject();
                    String type = Json.stringOr(block, "type", "");
                    if ("text".equals(type)) {
                        text = Json.stringOr(block, "text", "");
                    } else if ("resource_link".equals(type)) {
                        hasLink = Json.stringOr(block, "uri", "").startsWith("file:");
                    } else if ("resource".equals(type)
                            && block.has("resource")
                            && block.get("resource").isJsonObject()) {
                        JsonObject res = block.getAsJsonObject("resource");
                        if (Json.stringOr(res, "uri", "").startsWith("file:")) {
                            hasEmbedded = true;
                            embeddedText = Json.stringOr(res, "text", "");
                        }
                    }
                }
                if ("slow".equals(text)) {
                    fakeUpdate(sessionId, chunk("agent_thought_chunk", "thinking"));
                    fakeSendPermission(new com.google.gson.JsonPrimitive(1006), sessionId, "call_slow");
                    JsonObject resp = readAcpFrame(System.in);
                    if (resp == null) {
                        return;
                    }
                    boolean cancelled = resp.has("result")
                            && resp.getAsJsonObject("result").has("outcome")
                            && "cancelled".equals(Json.stringOr(
                                    resp.getAsJsonObject("result")
                                            .getAsJsonObject("outcome"),
                                    "outcome", ""));
                    if (!cancelled || resp.get("id").getAsLong() != 1006L) {
                        fakeRespondError(id, -32000, "slow permission not cancelled");
                        break;
                    }
                    slowPromptId = id;
                } else if ("hello".equals(text)) {
                    if (!hasLink) {
                        fakeRespondError(id, -32000, "missing resource_link context");
                        break;
                    }
                    if (!hasEmbedded || !"picked line".equals(embeddedText)) {
                        fakeRespondError(id, -32000,
                                "missing embedded resource context: "
                                        + embeddedText);
                        break;
                    }
                    fakeUpdate(sessionId, chunk("agent_message_chunk", "Working"));
                    JsonObject call = Json.object();
                    call.addProperty("sessionUpdate", "tool_call");
                    call.addProperty("toolCallId", "call_1");
                    call.addProperty("name", "edit");
                    call.addProperty("title", "edit");
                    call.addProperty("kind", "edit");
                    call.addProperty("status", "pending");
                    fakeUpdate(sessionId, call);
                    fakeSendPermission(new com.google.gson.JsonPrimitive(1001), sessionId, "call_1");
                    JsonObject resp = readAcpFrame(System.in);
                    if (resp == null) {
                        return;
                    }
                    if (!fakeSelected(resp, 1001L, "allow")) {
                        fakeRespondError(id, -32000, "permission response invalid: " + resp);
                        break;
                    }
                    JsonObject done = Json.object();
                    done.addProperty("sessionUpdate", "tool_call_update");
                    done.addProperty("toolCallId", "call_1");
                    done.addProperty("status", "completed");
                    fakeUpdate(sessionId, done);
                    String ws = System.getProperty("user.dir");
                    JsonObject wreq = fakeServerRequest(1002, "fs/write_text_file");
                    JsonObject wp = wreq.getAsJsonObject("params");
                    wp.addProperty("sessionId", sessionId);
                    wp.addProperty("path", ws + "/hello.txt");
                    wp.addProperty("content", "hi from fake");
                    writeAcpFrame(System.out, wreq);
                    JsonObject wr = readAcpFrame(System.in);
                    if (wr == null || !wr.has("result")) {
                        fakeRespondError(id, -32000, "fs write inside failed: " + wr);
                        break;
                    }
                    JsonObject rreq = fakeServerRequest(1003, "fs/read_text_file");
                    JsonObject rp = rreq.getAsJsonObject("params");
                    rp.addProperty("sessionId", sessionId);
                    rp.addProperty("path", "hello.txt");
                    writeAcpFrame(System.out, rreq);
                    JsonObject rr = readAcpFrame(System.in);
                    if (rr == null || !rr.has("result")
                            || !"hi from fake".equals(Json.stringOr(
                                    rr.getAsJsonObject("result"), "content", ""))) {
                        fakeRespondError(id, -32000, "fs read inside failed: " + rr);
                        break;
                    }
                    String outside = System.getProperty("java.io.tmpdir")
                            + "/rh-acp-outside-" + ProcessHandle.current().pid() + ".txt";
                    JsonObject oreq = fakeServerRequest(1004, "fs/write_text_file");
                    JsonObject op = oreq.getAsJsonObject("params");
                    op.addProperty("sessionId", sessionId);
                    op.addProperty("path", outside);
                    op.addProperty("content", "evil");
                    writeAcpFrame(System.out, oreq);
                    JsonObject or = readAcpFrame(System.in);
                    if (or == null || !or.has("error")
                            || or.getAsJsonObject("error").get("code").getAsInt() != -32602) {
                        fakeRespondError(id, -32000, "outside write not rejected: " + or);
                        break;
                    }
                    JsonObject ureq = fakeServerRequest(1005, "terminal/create");
                    writeAcpFrame(System.out, ureq);
                    JsonObject ur = readAcpFrame(System.in);
                    if (ur == null || !ur.has("error")
                            || ur.getAsJsonObject("error").get("code").getAsInt() != -32601) {
                        fakeRespondError(id, -32000, "unknown method not rejected: " + ur);
                        break;
                    }
                    JsonObject res = Json.object();
                    res.addProperty("stopReason", "end_turn");
                    JsonObject usage = Json.object();
                    usage.addProperty("totalTokens", 42);
                    res.add("usage", usage);
                    fakeRespond(id, res);
                } else {
                    fakeRespondError(id, -32000, "unknown prompt text: " + text);
                }
                break;
            }
            case "session/cancel": {
                if (slowPromptId != null) {
                    JsonObject res = Json.object();
                    res.addProperty("stopReason", "cancelled");
                    fakeRespond(slowPromptId, res);
                    slowPromptId = null;
                }
                break;
            }
            default:
                if (id != null) {
                    fakeRespondError(id, -32601, "fake: unknown method " + method);
                }
            }
        }
    }

    private static JsonObject waitForEvent(List<JsonObject> events, String name,
                                           Predicate<JsonObject> filter,
                                           long timeoutMs)
            throws InterruptedException {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (System.currentTimeMillis() < deadline) {
            JsonObject found = findEvent(events, name, filter);
            if (found != null) {
                return found;
            }
            Thread.sleep(50);
        }
        return null;
    }

    private static String configValue(JsonArray options, String id) {
        for (JsonElement element : options) {
            if (element == null || !element.isJsonObject()) {
                continue;
            }
            JsonObject obj = element.getAsJsonObject();
            if (id.equals(Json.stringOr(obj, "id", ""))) {
                return Json.stringOr(obj, "currentValue", "");
            }
        }
        return "";
    }

    private static void testAcpService() throws Exception {
        Path ws = tempDir("rh-acp-ws-");
        Path binDir = tempDir("rh-acp-bin-");
        try {
            Path fake = createFakeOpencode(binDir);
            String fakeReal = fake.toRealPath().toString();
            OpencodeDiscovery discovery = new OpencodeDiscovery(
                    Paths.get("/nonexistent-rh-home"), binDir.toString());
            List<OpencodeInstallation> found = discovery.discover();
            check(!found.isEmpty() && found.get(0).path().equals(fakeReal)
                    && "opencode 9.9.9".equals(found.get(0).version()),
                    "fake opencode discovered via PATH with version");
            checkEq(discovery.resolve("opencode").path(), fakeReal,
                    "bare command resolved from PATH");

            boolean threw = false;
            try {
                discovery.resolve("definitely-missing-rh-opencode");
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "missing custom command rejected");
            threw = false;
            try {
                discovery.resolve(fake.resolveSibling("missing").toString());
            } catch (RpcException e) {
                threw = e.code() == RpcError.INVALID_PARAMS;
            }
            check(threw, "missing explicit path rejected");

            CaptureSink sink = new CaptureSink();
            AcpService service = new AcpService(discovery, sink);
            try {
                JsonObject discovered = service.discover(Json.object())
                        .getAsJsonObject();
                check(discovered.get("found").getAsBoolean()
                        && discovered.getAsJsonArray("installations").size() >= 1,
                        "discover reports installations");
                JsonObject explicit = Json.object();
                explicit.addProperty("opencode_binary", fake.toString());
                JsonObject explicitRes = service.discover(explicit).getAsJsonObject();
                checkEq(explicitRes.getAsJsonObject("opencode").get("version")
                        .getAsString(), "opencode 9.9.9", "explicit discover version");

                threw = false;
                try {
                    service.start(Json.object());
                } catch (RpcException e) {
                    threw = e.code() == RpcError.INVALID_PARAMS;
                }
                check(threw, "start requires workspace");
                JsonObject badWs = Json.object();
                badWs.addProperty("workspace", ws.resolve("missing").toString());
                threw = false;
                try {
                    service.start(badWs);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.INVALID_PARAMS;
                }
                check(threw, "start rejects non-directory workspace");
                JsonObject badBin = Json.object();
                badBin.addProperty("workspace", ws.toString());
                badBin.addProperty("opencode_binary", ws.resolve("nope").toString());
                threw = false;
                try {
                    service.start(badBin);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.INVALID_PARAMS;
                }
                check(threw, "start rejects invalid binary");
                JsonObject earlyPrompt = Json.object();
                earlyPrompt.addProperty("text", "hello");
                threw = false;
                try {
                    service.prompt(earlyPrompt);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "prompt before start rejected");
                threw = false;
                try {
                    service.newSession(Json.object());
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "newSession before start rejected");
                threw = false;
                try {
                    service.listSessions(Json.object());
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "listSessions before start rejected");
                JsonObject earlyLoad = Json.object();
                earlyLoad.addProperty("session_id", "ses_fake_1");
                threw = false;
                try {
                    service.loadSession(earlyLoad);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "loadSession before start rejected");
                threw = false;
                try {
                    service.cancel(Json.object());
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "cancel before start rejected");
                JsonObject unknownPerm = Json.object();
                unknownPerm.addProperty("request_id", "missing");
                unknownPerm.addProperty("option_id", "allow");
                check(!service.permissionRespond(unknownPerm).getAsJsonObject()
                        .get("handled").getAsBoolean(),
                        "unknown permission response handled=false");

                JsonObject startParams = Json.object();
                startParams.addProperty("workspace", ws.toString());
                startParams.addProperty("opencode_binary", fake.toString());
                startParams.addProperty("model", "fake/model");
                startParams.addProperty("mode", "plan");
                JsonObject started = service.start(startParams).getAsJsonObject();
                checkEq(started.get("session_id").getAsString(), "ses_fake_1",
                        "initial session id");
                checkEq(started.get("protocol_version").getAsInt(), 1,
                        "protocol version reported");
                checkEq(started.getAsJsonObject("opencode").get("version")
                        .getAsString(), "opencode 9.9.9", "opencode descriptor");
                check(started.getAsJsonObject("agent_capabilities")
                        .get("loadSession").getAsBoolean(), "agent capabilities");
                checkEq(configValue(started.getAsJsonArray("config_options"), "mode"),
                        "plan", "mode applied on start");
                checkEq(configValue(started.getAsJsonArray("config_options"), "model"),
                        "fake/model", "model applied on start");

                JsonObject again = service.start(startParams).getAsJsonObject();
                checkEq(again.get("session_id").getAsString(), "ses_fake_1",
                        "second start reuses active session");

                JsonObject newSession = service.newSession(Json.object())
                        .getAsJsonObject();
                checkEq(newSession.get("session_id").getAsString(), "ses_fake_2",
                        "newSession creates a fresh session id");
                check(newSession.get("config_options").isJsonArray(),
                        "new session returns config options");

                JsonObject setConfig = Json.object();
                setConfig.addProperty("config_id", "mode");
                setConfig.addProperty("value", "build");
                JsonObject configRes = service.setConfig(setConfig).getAsJsonObject();
                checkEq(configValue(configRes.getAsJsonArray("config_options"), "mode"),
                        "build", "setConfig updates mode");
                threw = false;
                JsonObject badConfig = Json.object();
                badConfig.addProperty("value", "x");
                try {
                    service.setConfig(badConfig);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.INVALID_PARAMS;
                }
                check(threw, "setConfig requires config_id");

                Path attached = ws.resolve("Attached.java");
                Files.writeString(attached, "class Attached {}\n");
                JsonObject promptParams = Json.object();
                promptParams.addProperty("text", "hello");
                JsonArray context = new JsonArray();
                JsonObject ctx = Json.object();
                ctx.addProperty("path", attached.toString());
                ctx.addProperty("name", "Attached.java");
                context.add(ctx);
                JsonObject sel = Json.object();
                sel.addProperty("path", attached.toString());
                sel.addProperty("name", "Attached.java (selection)");
                sel.addProperty("text", "picked line");
                sel.addProperty("mime_type", "text/x-java-source");
                context.add(sel);
                promptParams.add("context", context);
                JsonObject promptStarted = service.prompt(promptParams)
                        .getAsJsonObject();
                check(promptStarted.get("started").getAsBoolean(),
                        "hello prompt started");

                JsonObject update = waitForEvent(sink.events, "agent.update", d -> {
                    if (!d.has("update") || !d.get("update").isJsonObject()) {
                        return false;
                    }
                    JsonObject upd = d.getAsJsonObject("update");
                    return "agent_message_chunk".equals(
                            Json.stringOr(upd, "sessionUpdate", ""))
                            && upd.has("content")
                            && "Working".equals(Json.stringOr(
                                    upd.getAsJsonObject("content"), "text", ""));
                }, 5000);
                check(update != null, "streaming agent_message_chunk received");

                JsonObject permission = waitForEvent(sink.events,
                        "agent.permission.request",
                        d -> "1001".equals(Json.stringOr(d, "request_id", "")),
                        5000);
                check(permission != null, "permission request event received");
                checkEq(permission.getAsJsonObject("tool_call")
                        .get("toolCallId").getAsString(), "call_1",
                        "permission tool call id");
                checkEq(permission.getAsJsonArray("options").size(), 2,
                        "permission options forwarded");
                JsonObject answer = Json.object();
                answer.addProperty("request_id", "1001");
                answer.addProperty("option_id", "allow");
                check(service.permissionRespond(answer).getAsJsonObject()
                        .get("handled").getAsBoolean(), "permission answered");
                check(!service.permissionRespond(answer).getAsJsonObject()
                        .get("handled").getAsBoolean(),
                        "duplicate permission answer handled=false");

                JsonObject written = waitForEvent(sink.events,
                        "agent.file.written",
                        d -> Json.stringOr(d, "path", "").endsWith("hello.txt"),
                        5000);
                check(written != null, "fs write emitted agent.file.written");
                checkEq(Files.readString(ws.resolve("hello.txt")), "hi from fake",
                        "fs write inside workspace succeeded");

                JsonObject finished = waitForEvent(sink.events,
                        "agent.prompt.finished",
                        d -> "ses_fake_2".equals(Json.stringOr(d, "session_id", ""))
                                && d.has("ok") && d.get("ok").getAsBoolean()
                                && "end_turn".equals(
                                        Json.stringOr(d, "stop_reason", "")),
                        5000);
                check(finished != null, "hello prompt finished end_turn");
                checkEq(finished.getAsJsonObject("usage").get("totalTokens")
                        .getAsInt(), 42, "usage propagated");

                JsonObject slowParams = Json.object();
                slowParams.addProperty("text", "slow");
                check(service.prompt(slowParams).getAsJsonObject()
                        .get("started").getAsBoolean(), "slow prompt started");
                JsonObject busyLoad = Json.object();
                busyLoad.addProperty("session_id", "ses_fake_1");
                threw = false;
                try {
                    service.loadSession(busyLoad);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.BUSY;
                }
                check(threw, "loadSession rejected while prompt running");
                JsonObject slowPermission = waitForEvent(sink.events,
                        "agent.permission.request",
                        d -> "1006".equals(Json.stringOr(d, "request_id", "")),
                        5000);
                check(slowPermission != null, "slow permission requested");
                JsonObject cancelPermission = Json.object();
                cancelPermission.addProperty("request_id", "1006");
                cancelPermission.addProperty("cancelled", true);
                check(service.permissionRespond(cancelPermission).getAsJsonObject()
                        .get("handled").getAsBoolean(),
                        "cancelled permission outcome sent");
                threw = false;
                try {
                    JsonObject busy = Json.object();
                    busy.addProperty("text", "again");
                    service.prompt(busy);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.BUSY;
                }
                check(threw, "second prompt rejected with BUSY");
                JsonObject cancel = service.cancel(Json.object()).getAsJsonObject();
                check(cancel.get("cancelling").getAsBoolean(), "cancel request sent");
                JsonObject slowFinished = waitForEvent(sink.events,
                        "agent.prompt.finished",
                        d -> "cancelled".equals(Json.stringOr(d, "stop_reason", "")),
                        5000);
                check(slowFinished != null
                        && slowFinished.get("ok").getAsBoolean(),
                        "slow prompt finished cancelled");

                JsonObject listed = service.listSessions(Json.object())
                        .getAsJsonObject();
                checkEq(listed.get("workspace").getAsString(),
                        ws.toAbsolutePath().normalize().toString(),
                        "listSessions reports workspace");
                JsonArray sessionArray = listed.getAsJsonArray("sessions");
                checkEq(sessionArray.size(), 2,
                        "listSessions merges cursor pages");
                checkEq(Json.stringOr(sessionArray.get(0).getAsJsonObject(),
                        "sessionId", ""), "ses_fake_1",
                        "first listed session id");
                checkEq(Json.stringOr(sessionArray.get(0).getAsJsonObject(),
                        "title", ""), "First session",
                        "first listed session title");
                checkEq(Json.stringOr(sessionArray.get(1).getAsJsonObject(),
                        "sessionId", ""), "ses_fake_2",
                        "second listed session id");
                JsonObject missingLoad = Json.object();
                threw = false;
                try {
                    service.loadSession(missingLoad);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.INVALID_PARAMS;
                }
                check(threw, "loadSession requires session_id");
                JsonObject loadParams = Json.object();
                loadParams.addProperty("session_id", "ses_fake_old");
                JsonObject loaded = service.loadSession(loadParams)
                        .getAsJsonObject();
                checkEq(loaded.get("session_id").getAsString(), "ses_fake_old",
                        "loaded session id");
                check(loaded.get("config_options").isJsonArray(),
                        "loaded session config options returned");
                JsonObject replayUser = waitForEvent(sink.events,
                        "agent.update", d -> {
                            if (!"ses_fake_old".equals(
                                    Json.stringOr(d, "session_id", ""))
                                    || !d.has("update")
                                    || !d.get("update").isJsonObject()) {
                                return false;
                            }
                            JsonObject upd = d.getAsJsonObject("update");
                            return "user_message_chunk".equals(
                                    Json.stringOr(upd, "sessionUpdate", ""))
                                    && upd.has("content")
                                    && "previous question".equals(Json.stringOr(
                                        upd.getAsJsonObject("content"),
                                        "text", ""));
                        }, 3000);
                check(replayUser != null,
                        "session/load replayed user_message_chunk");
                JsonObject replayAgent = waitForEvent(sink.events,
                        "agent.update", d -> {
                            if (!"ses_fake_old".equals(
                                    Json.stringOr(d, "session_id", ""))
                                    || !d.has("update")
                                    || !d.get("update").isJsonObject()) {
                                return false;
                            }
                            JsonObject upd = d.getAsJsonObject("update");
                            return "agent_message_chunk".equals(
                                    Json.stringOr(upd, "sessionUpdate", ""))
                                    && upd.has("content")
                                    && "previous answer".equals(Json.stringOr(
                                        upd.getAsJsonObject("content"),
                                        "text", ""));
                        }, 3000);
                check(replayAgent != null,
                        "session/load replayed agent_message_chunk");
                JsonObject badLoad = Json.object();
                badLoad.addProperty("session_id", "ses_missing");
                threw = false;
                try {
                    service.loadSession(badLoad);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR
                            && e.getMessage().contains("Invalid session ID");
                }
                check(threw, "session/load error propagates");
                JsonObject afterBadLoad = service.listSessions(Json.object())
                        .getAsJsonObject();
                checkEq(afterBadLoad.getAsJsonArray("sessions").size(), 2,
                        "session/list still works after failed load");

                JsonObject stop = service.stop(Json.object()).getAsJsonObject();
                check(stop.get("stopped").getAsBoolean(), "stop reports stopped=true");
                JsonObject stopAgain = service.stop(Json.object()).getAsJsonObject();
                check(!stopAgain.get("stopped").getAsBoolean(),
                        "second stop reports stopped=false");
                threw = false;
                try {
                    service.prompt(promptParams);
                } catch (RpcException e) {
                    threw = e.code() == RpcError.SERVER_ERROR;
                }
                check(threw, "prompt after stop rejected");
            } finally {
                service.close();
            }
        } finally {
            cleanup(ws);
            cleanup(binDir);
        }
    }

    private static void testAcpServiceWithOpencode() throws Exception {
        OpencodeDiscovery discovery = OpencodeDiscovery.fromEnvironment();
        List<OpencodeInstallation> installs = discovery.discover();
        if (installs.isEmpty()) {
            System.out.println("    (skipping opencode ACP integration: no opencode found)");
            return;
        }
        Path ws = tempDir("rh-acp-real-");
        CaptureSink sink = new CaptureSink();
        AcpService service = new AcpService(discovery, sink);
        try {
            JsonObject params = Json.object();
            params.addProperty("workspace", ws.toString());
            params.addProperty("opencode_binary", installs.get(0).path());
            JsonObject started = service.start(params).getAsJsonObject();
            check(started.has("session_id")
                    && !started.get("session_id").getAsString().isEmpty(),
                    "real opencode session created");
            check(started.get("config_options").isJsonArray(),
                    "real opencode config options returned");
            checkEq(started.get("protocol_version").getAsInt(), 1,
                    "real opencode protocol version");
            JsonObject setConfig = Json.object();
            setConfig.addProperty("config_id", "mode");
            setConfig.addProperty("value", "plan");
            JsonObject configRes = service.setConfig(setConfig).getAsJsonObject();
            checkEq(configValue(configRes.getAsJsonArray("config_options"), "mode"),
                    "plan", "real opencode mode switched to plan");
            JsonObject stop = service.stop(Json.object()).getAsJsonObject();
            check(stop.get("stopped").getAsBoolean(), "real opencode stopped");
        } finally {
            service.close();
            cleanup(ws);
        }
    }


    public static void main(String[] args) throws Exception {
        if (args.length > 0 && "--fake-acp".equals(args[0])) {
            runFakeAcpServer();
            return;
        }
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
        test("lsp connection cancel", EngineTests::testLspConnectionCancel);
        test("jdtls discovery", EngineTests::testJdtlsDiscovery);
        test("jdk discovery", EngineTests::testJdkDiscovery);
        test("jdk service", EngineTests::testJdkService);
        test("lsp service basics", EngineTests::testLspServiceBasics);
        test("lsp service with jdtls", EngineTests::testLspServiceWithJdtls);
        test("debug service", EngineTests::testDebugService);
        test("debug service env and working dir",
                EngineTests::testDebugServiceEnvAndWorkingDir);
        test("debug service attach", EngineTests::testDebugServiceAttach);
        test("acp framing", EngineTests::testAcpFraming);
        test("acp connection", EngineTests::testAcpConnection);
        test("acp service", EngineTests::testAcpService);
        test("acp service with opencode", EngineTests::testAcpServiceWithOpencode);
        System.out.println(testsRun + " run, " + testsFailed + " failed");
        if (testsFailed != 0) {
            System.exit(1);
        }
    }
}
