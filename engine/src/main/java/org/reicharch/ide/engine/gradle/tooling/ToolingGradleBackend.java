/*
 * reichide engine — Gradle Tooling API service.
 *
 * Responsibility: own every interaction with Gradle through the official
 * Tooling API (never by scraping the gradle CLI):
 *   - sync(params)   load BuildEnvironment + GradleProject models -> JSON
 *   - run(params)    start a build asynchronously, stream output events
 *   - cancel(params) cancel the active build via CancellationTokenSource
 *   - discover()     list installed Gradle distributions
 *
 * Threading: only one build may be active at a time (ActiveBuild in an
 * AtomicReference), so cancel() has an unambiguous target. sync/run handlers
 * can be called from Dispatcher workers; builds run on their own daemon
 * thread and never hold the stdin reader. EventSink is thread-safe.
 */
package org.reicharch.ide.engine.gradle.tooling;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import org.gradle.tooling.BuildCancelledException;
import org.gradle.tooling.BuildLauncher;
import org.gradle.tooling.CancellationTokenSource;
import org.gradle.tooling.GradleConnector;
import org.gradle.tooling.LongRunningOperation;
import org.gradle.tooling.ModelBuilder;
import org.gradle.tooling.ProjectConnection;
import org.gradle.tooling.model.DomainObjectSet;
import org.gradle.tooling.model.GradleProject;
import org.gradle.tooling.model.GradleTask;
import org.gradle.tooling.model.UnsupportedMethodException;
import org.gradle.tooling.model.build.BuildEnvironment;

import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleInstallation;
import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.RpcError;
import org.reicharch.ide.engine.protocol.RpcException;
import org.reicharch.ide.engine.util.Argv;
import org.reicharch.ide.engine.util.Json;
import org.reicharch.ide.engine.util.LineOutputStream;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;

/** Gradle Tooling API wrapper exposed through JSON-RPC handlers. */
public final class ToolingGradleBackend implements org.reicharch.ide.engine.gradle.GradleBackend {
    private final GradleDiscovery discovery;
    private final EventSink events;
    private final AtomicReference<ActiveBuild> active = new AtomicReference<>();

    private static final class ActiveBuild {
        final CancellationTokenSource tokenSource;
        final String workspace;
        final List<String> tasks;

        ActiveBuild(CancellationTokenSource tokenSource, String workspace,
                    List<String> tasks) {
            this.tokenSource = tokenSource;
            this.workspace = workspace;
            this.tasks = List.copyOf(tasks);
        }
    }

    public ToolingGradleBackend(GradleDiscovery discovery, EventSink events) {
        this.discovery = discovery;
        this.events = events;
    }

    /**
     * Load project models and return a JSON description of the build.
     * Required params: workspace. Optional: gradle_home, java_home, offline,
     * jvm_args, args (array), gradle_user_home.
     */
    @Override
    public JsonElement sync(JsonObject params) throws RpcException {
        String workspace = requireWorkspace(params);
        GradleInstallation installation =
                discovery.resolve(Json.stringOr(params, "gradle_home", ""));
        try (ProjectConnection connection = openConnection(workspace, installation, params)) {
            ModelBuilder<BuildEnvironment> envBuilder =
                    configure(connection.model(BuildEnvironment.class), params);
            BuildEnvironment environment = envBuilder.get();
            ModelBuilder<GradleProject> projectBuilder =
                    configure(connection.model(GradleProject.class), params);
            GradleProject rootProject = projectBuilder.get();

            JsonObject result = Json.object();
            result.addProperty("workspace", workspace);

            JsonObject gradle = Json.object();
            gradle.addProperty("home", installation.home());
            gradle.addProperty("version", environment.getGradle().getGradleVersion());
            gradle.addProperty("user_home",
                    environment.getGradle().getGradleUserHome().getAbsolutePath());
            result.add("gradle", gradle);

            JsonObject java = Json.object();
            try {
                java.addProperty("home", environment.getJava().getJavaHome().getAbsolutePath());
                JsonArray jvmArguments = new JsonArray();
                for (String arg : environment.getJava().getJvmArguments()) {
                    jvmArguments.add(arg);
                }
                java.add("jvm_arguments", jvmArguments);
            } catch (UnsupportedMethodException ignored) {
                java.addProperty("home", "");
            }
            result.add("java", java);
            result.add("project", projectToJson(rootProject));
            return result;
        } catch (RpcException e) {
            throw e;
        } catch (Throwable t) {
            throw new RpcException(RpcError.SERVER_ERROR,
                    "Gradle sync failed: " + rootMessage(t));
        }
    }

    /**
     * Start a Gradle build. Returns immediately with {started:true}; output
     * and completion arrive as gradle.build.* events.
     * Required params: workspace, tasks (array). Optional as for sync().
     */
    @Override
    public JsonElement run(JsonObject params) throws RpcException {
        String workspace = requireWorkspace(params);
        List<String> tasks = Json.stringList(params, "tasks");
        if (tasks.isEmpty()) {
            throw RpcException.invalidParams("tasks must contain at least one task");
        }
        for (String task : tasks) {
            if (task.trim().isEmpty()) {
                throw RpcException.invalidParams("task names must not be empty");
            }
        }
        GradleInstallation installation =
                discovery.resolve(Json.stringOr(params, "gradle_home", ""));
        validateCommonParams(params);
        CancellationTokenSource tokenSource = GradleConnector.newCancellationTokenSource();
        ActiveBuild build = new ActiveBuild(tokenSource, workspace, tasks);
        if (!active.compareAndSet(null, build)) {
            tokenSource.cancel();
            throw new RpcException(RpcError.BUSY, "A Gradle build is already running");
        }
        Thread thread = new Thread(() -> executeBuild(build, params, installation),
                "reichide-gradle-build");
        thread.setDaemon(true);
        thread.start();
        JsonObject result = Json.object();
        result.addProperty("started", true);
        return result;
    }

    /** Request cancellation of the active build (idempotent). */
    @Override
    public JsonElement cancel(JsonObject params) {
        ActiveBuild build = active.get();
        JsonObject result = Json.object();
        if (build == null) {
            result.addProperty("cancelling", false);
            return result;
        }
        build.tokenSource.cancel();
        result.addProperty("cancelling", true);
        return result;
    }

    /** True while a build thread is registered (used by tests/diagnostics). */
    @Override
    public boolean isBuildRunning() {
        return active.get() != null;
    }

    private void executeBuild(ActiveBuild build, JsonObject params,
                              GradleInstallation installation) {
        JsonObject started = Json.object();
        started.addProperty("workspace", build.workspace);
        JsonArray tasks = new JsonArray();
        for (String task : build.tasks) {
            tasks.add(task);
        }
        started.add("tasks", tasks);
        events.event("gradle.build.started", started);

        boolean success = false;
        boolean cancelled = false;
        String message = "";
        try (ProjectConnection connection =
                     openConnection(build.workspace, installation, params)) {
            BuildLauncher launcher = connection.newBuild();
            launcher.forTasks(build.tasks.toArray(new String[0]));
            configure(launcher, params);
            launcher.withCancellationToken(build.tokenSource.token());
            try (LineOutputStream out = new LineOutputStream(
                         line -> emitOutput("stdout", line));
                 LineOutputStream err = new LineOutputStream(
                         line -> emitOutput("stderr", line))) {
                launcher.setStandardOutput(out);
                launcher.setStandardError(err);
                launcher.run();
            }
            success = true;
        } catch (BuildCancelledException e) {
            cancelled = true;
            message = "Build cancelled";
        } catch (Throwable t) {
            message = rootMessage(t);
        } finally {
            active.compareAndSet(build, null);
            JsonObject finished = Json.object();
            finished.addProperty("workspace", build.workspace);
            finished.addProperty("success", success);
            finished.addProperty("cancelled", cancelled);
            finished.addProperty("message", message);
            events.event("gradle.build.finished", finished);
        }
    }

    private void emitOutput(String stream, String line) {
        JsonObject output = Json.object();
        output.addProperty("stream", stream);
        output.addProperty("line", line);
        events.event("gradle.output", output);
    }

    private String requireWorkspace(JsonObject params) throws RpcException {
        String workspace = Json.stringOr(params, "workspace", "").trim();
        if (workspace.isEmpty()) {
            throw RpcException.invalidParams("workspace is required");
        }
        Path path = Paths.get(workspace).toAbsolutePath().normalize();
        if (!Files.isDirectory(path)) {
            throw RpcException.invalidParams("Workspace is not a directory: " + workspace);
        }
        boolean gradleProject = Files.isRegularFile(path.resolve("settings.gradle"))
                || Files.isRegularFile(path.resolve("settings.gradle.kts"))
                || Files.isRegularFile(path.resolve("build.gradle"))
                || Files.isRegularFile(path.resolve("build.gradle.kts"));
        if (!gradleProject) {
            throw RpcException.invalidParams(
                    "Not a Gradle project (no settings.gradle or build.gradle in "
                            + path + ")");
        }
        return path.toString();
    }

    private void validateCommonParams(JsonObject params) throws RpcException {
        String javaHome = Json.stringOr(params, "java_home", "").trim();
        if (!javaHome.isEmpty() && !Files.isDirectory(Paths.get(javaHome))) {
            throw RpcException.invalidParams("java_home is not a directory: " + javaHome);
        }
        String userHome = Json.stringOr(params, "gradle_user_home", "").trim();
        if (!userHome.isEmpty() && !Files.isDirectory(Paths.get(userHome))) {
            throw RpcException.invalidParams(
                    "gradle_user_home is not a directory: " + userHome);
        }
        try {
            Argv.split(Json.stringOr(params, "jvm_args", ""));
        } catch (IllegalArgumentException e) {
            throw RpcException.invalidParams("jvm_args: " + e.getMessage());
        }
    }

    private ProjectConnection openConnection(String workspace,
                                             GradleInstallation installation,
                                             JsonObject params)
            throws RpcException {
        validateCommonParams(params);
        GradleConnector connector = GradleConnector.newConnector()
                .forProjectDirectory(new File(workspace))
                .useInstallation(new File(installation.home()));
        String userHome = Json.stringOr(params, "gradle_user_home", "").trim();
        if (!userHome.isEmpty()) {
            connector.useGradleUserHomeDir(new File(userHome));
        }
        return connector.connect();
    }

    /** Apply common Gradle arguments/JVM settings to any Tooling operation. */
    private <T extends LongRunningOperation> T configure(T operation,
                                                         JsonObject params)
            throws RpcException {
        validateCommonParams(params);
        List<String> buildArgs = new ArrayList<>();
        if (Json.boolOr(params, "offline", false)) {
            buildArgs.add("--offline");
        }
        buildArgs.addAll(Json.stringList(params, "args"));
        if (!buildArgs.isEmpty()) {
            operation.withArguments(buildArgs);
        }
        String javaHome = Json.stringOr(params, "java_home", "").trim();
        if (!javaHome.isEmpty()) {
            operation.setJavaHome(new File(javaHome));
        }
        String jvmArgs = Json.stringOr(params, "jvm_args", "").trim();
        if (!jvmArgs.isEmpty()) {
            operation.setJvmArguments(Argv.split(jvmArgs));
        }
        return operation;
    }

    private JsonObject projectToJson(GradleProject project) {
        JsonObject obj = Json.object();
        String name = project.getName();
        obj.addProperty("name", name == null ? "" : name);
        obj.addProperty("path", project.getPath());
        String description = project.getDescription();
        obj.addProperty("description", description == null ? "" : description);
        try {
            File dir = project.getProjectDirectory();
            obj.addProperty("project_dir", dir == null ? "" : dir.getAbsolutePath());
        } catch (UnsupportedMethodException e) {
            obj.addProperty("project_dir", "");
        }
        try {
            File dir = project.getBuildDirectory();
            obj.addProperty("build_dir", dir == null ? "" : dir.getAbsolutePath());
        } catch (UnsupportedMethodException e) {
            obj.addProperty("build_dir", "");
        }

        List<GradleTask> taskList = new ArrayList<>();
        DomainObjectSet<? extends GradleTask> tasks = project.getTasks();
        if (tasks != null) {
            for (GradleTask task : tasks) {
                taskList.add(task);
            }
        }
        taskList.sort(Comparator.comparing(GradleTask::getPath,
                Comparator.nullsFirst(Comparator.naturalOrder())));
        JsonArray taskArray = new JsonArray();
        for (GradleTask task : taskList) {
            JsonObject t = Json.object();
            t.addProperty("name", task.getName());
            t.addProperty("path", task.getPath());
            t.addProperty("description", task.getDescription() == null ? ""
                    : task.getDescription());
            t.addProperty("group", task.getGroup() == null ? "" : task.getGroup());
            taskArray.add(t);
        }
        obj.add("tasks", taskArray);

        JsonArray children = new JsonArray();
        DomainObjectSet<? extends GradleProject> subprojects = project.getChildren();
        if (subprojects != null) {
            List<GradleProject> childList = new ArrayList<>();
            for (GradleProject child : subprojects) {
                childList.add(child);
            }
            childList.sort(Comparator.comparing(GradleProject::getPath,
                    Comparator.nullsFirst(Comparator.naturalOrder())));
            for (GradleProject child : childList) {
                children.add(projectToJson(child));
            }
        }
        obj.add("children", children);
        return obj;
    }

    /** Collect the most useful message from a nested Tooling exception chain. */
    private static String rootMessage(Throwable throwable) {
        List<String> parts = new ArrayList<>();
        Throwable current = throwable;
        for (int depth = 0; current != null && depth < 8; depth++) {
            String msg = current.getMessage();
            if (msg != null && !msg.isBlank()) {
                String cleaned = msg.replace('\n', ' ').trim();
                if (parts.isEmpty() || !parts.get(parts.size() - 1).contains(cleaned)) {
                    parts.add(cleaned);
                }
            }
            if (current.getCause() == current) {
                break;
            }
            current = current.getCause();
        }
        if (parts.isEmpty()) {
            return throwable.getClass().getSimpleName();
        }
        return String.join(": ", parts);
    }
}
