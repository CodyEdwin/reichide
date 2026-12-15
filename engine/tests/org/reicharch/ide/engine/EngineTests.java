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

import java.io.ByteArrayOutputStream;
import java.io.PrintStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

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
            checkEq(syncResult.getAsJsonObject("gradle").get("version").getAsString(),
                    "8.13", "gradle version from model");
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
        System.out.println(testsRun + " run, " + testsFailed + " failed");
        if (testsFailed != 0) {
            System.exit(1);
        }
    }
}
