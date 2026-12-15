/*
 * reichide engine — Gradle facade used by RPC handlers.
 *
 * Responsibility: discover Gradle installations without loading Tooling API
 * classes, and lazily create the Tooling API backend on the first sync/run.
 * Keeps engine startup fast and independent of whether Gradle is installed;
 * gradle.discover/ping/engine.info work everywhere.
 */
package org.reicharch.ide.engine.gradle;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.RpcException;
import org.reicharch.ide.engine.util.Json;

/** Public Gradle operations; delegates to an isolated Tooling backend. */
public final class GradleService {
    private final GradleDiscovery discovery;
    private final EventSink events;
    private GradleBackend backend;
    private String backendHome;

    public GradleService(GradleDiscovery discovery, EventSink events) {
        this.discovery = discovery;
        this.events = events;
    }

    /** Return all discovered Gradle installations (explicit setting first). */
    public JsonElement discover(JsonObject params) throws RpcException {
        JsonArray array = new JsonArray();
        String explicit = Json.stringOr(params, "gradle_home", "").trim();
        String explicitHome = null;
        if (!explicit.isEmpty()) {
            GradleInstallation install = GradleDiscovery.validate(explicit, "settings");
            if (install == null) {
                throw RpcException.invalidParams(
                        "Not a Gradle installation directory: " + explicit);
            }
            explicitHome = install.home();
            array.add(install.toJson());
        }
        for (GradleInstallation install : discovery.discover()) {
            if (!install.home().equals(explicitHome)) {
                array.add(install.toJson());
            }
        }
        JsonObject result = Json.object();
        result.add("installations", array);
        return result;
    }

    public JsonElement sync(JsonObject params) throws RpcException {
        return backend(params).sync(params);
    }

    public JsonElement run(JsonObject params) throws RpcException {
        return backend(params).run(params);
    }

    public JsonElement cancel(JsonObject params) {
        GradleBackend current;
        synchronized (this) {
            current = backend;
        }
        if (current == null) {
            JsonObject result = Json.object();
            result.addProperty("cancelling", false);
            return result;
        }
        return current.cancel(params);
    }

    public boolean isBuildRunning() {
        GradleBackend current;
        synchronized (this) {
            current = backend;
        }
        return current != null && current.isBuildRunning();
    }

    private synchronized GradleBackend backend(JsonObject params) throws RpcException {
        GradleInstallation installation =
                discovery.resolve(Json.stringOr(params, "gradle_home", ""));
        if (backend != null && installation.home().equals(backendHome)) {
            return backend;
        }
        if (backend != null && backend.isBuildRunning()) {
            throw RpcException.serverError("Cannot switch Gradle installation during a build");
        }
        backend = BackendLoader.load(installation, discovery, events);
        backendHome = installation.home();
        return backend;
    }
}
