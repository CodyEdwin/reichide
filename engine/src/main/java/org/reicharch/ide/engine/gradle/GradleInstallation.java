/*
 * reichide engine — immutable Gradle installation descriptor.
 *
 * Responsibility: represent one discovered Gradle distribution (home path,
 * detected version, where it was discovered) and serialize it to JSON for
 * the UI. No filesystem operations here beyond toString(); GradleDiscovery
 * owns validation.
 */
package org.reicharch.ide.engine.gradle;

import com.google.gson.JsonObject;

/** One usable Gradle installation. */
public record GradleInstallation(String home, String version, String source) {
    public JsonObject toJson() {
        JsonObject obj = new JsonObject();
        obj.addProperty("home", home);
        obj.addProperty("version", version);
        obj.addProperty("source", source);
        return obj;
    }
}
