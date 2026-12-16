/*
 * reichide engine — immutable JDK/JRE installation descriptor.
 *
 * Responsibility: represent one runtime discovered under /usr/lib/jvm (home
 * path, major version, whether a compiler is present) and serialize it for
 * UI/settings diagnostics. Discovery lives in JdkDiscovery.
 */
package org.reicharch.ide.engine.jdk;

import com.google.gson.JsonObject;

/** One discovered Java runtime/development kit. */
public record JdkInfo(String home, int major, String version,
                      boolean hasCompiler, boolean temurin) {
    public JsonObject toJson() {
        JsonObject obj = new JsonObject();
        obj.addProperty("home", home);
        obj.addProperty("major", major);
        obj.addProperty("version", version);
        obj.addProperty("has_compiler", hasCompiler);
        obj.addProperty("temurin", temurin);
        return obj;
    }
}
