/*
 * reichide engine — JDK discovery service exposed to the UI.
 *
 * Responsibility: wrap JdkDiscovery.discoverDefault() as a JSON-RPC result
 * for the Settings dialog's JVM selector. summarize() is a pure helper so
 * tests can assert the response shape without depending on host JVMs.
 */
package org.reicharch.ide.engine.jdk;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import java.util.List;

/** JSON-RPC handlers and serialization for installed Java runtimes. */
public final class JdkService {
    /** Return discovered JDKs/JREs plus the engine's automatic choices. */
    public JsonElement discover(JsonObject params) {
        return summarize(JdkDiscovery.discoverDefault());
    }

    /** Serialize @jdks sorted by discovery order with recommended defaults. */
    public static JsonObject summarize(List<JdkInfo> jdks) {
        JsonObject result = new JsonObject();
        JsonArray array = new JsonArray();
        for (JdkInfo jdk : jdks) {
            array.add(jdk.toJson());
        }
        result.add("jdks", array);
        JdkInfo compiler = JdkDiscovery.bestCompilerJdk(jdks);
        if (compiler != null) {
            result.addProperty("recommended_compiler", compiler.home());
        }
        JdkInfo runtime = JdkDiscovery.newestRuntime(jdks);
        if (runtime != null) {
            result.addProperty("language_server_runtime", runtime.home());
        }
        return result;
    }
}
