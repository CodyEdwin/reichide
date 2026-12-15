/*
 * reichide engine — static runtime information for the UI.
 *
 * Responsibility: describe this engine process and the host environment
 * (version, Java runtime, OS, discovered Gradle installations). Kept separate
 * from EngineMain so it can be unit-tested and reused by future status panels.
 */
package org.reicharch.ide.engine;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.gradle.GradleDiscovery;
import org.reicharch.ide.engine.gradle.GradleInstallation;
import org.reicharch.ide.engine.util.Json;

/** Build/runtime facts reported by the engine. */
public final class EngineInfo {
    public static final String VERSION = "0.1.0";

    private EngineInfo() {
    }

    /** Build the `engine.info` result object. */
    public static JsonObject collect(GradleDiscovery discovery) {
        JsonObject obj = Json.object();
        obj.addProperty("engine_version", VERSION);
        obj.addProperty("java_version", System.getProperty("java.version", ""));
        obj.addProperty("java_vendor", System.getProperty("java.vendor", ""));
        obj.addProperty("java_vm", System.getProperty("java.vm.name", ""));
        obj.addProperty("java_home", System.getProperty("java.home", ""));
        obj.addProperty("os_name", System.getProperty("os.name", ""));
        obj.addProperty("os_arch", System.getProperty("os.arch", ""));
        obj.addProperty("user_home", System.getProperty("user.home", ""));

        JsonArray gradle = new JsonArray();
        for (GradleInstallation install : discovery.discover()) {
            gradle.add(install.toJson());
        }
        obj.add("gradle_installations", gradle);
        return obj;
    }
}
