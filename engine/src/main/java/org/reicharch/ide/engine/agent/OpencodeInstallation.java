/*
 * reichide engine — immutable descriptor of an opencode binary.
 *
 * Responsibility: carry the validated executable path, detected version and
 * discovery source for an `opencode` installation and serialize it for
 * UI/settings diagnostics. OpencodeDiscovery owns validation.
 */
package org.reicharch.ide.engine.agent;

import com.google.gson.JsonObject;

/** One usable `opencode` executable (never bundled with the IDE). */
public record OpencodeInstallation(String path, String version, String source) {
    public JsonObject toJson() {
        JsonObject obj = new JsonObject();
        obj.addProperty("path", path);
        obj.addProperty("version", version);
        obj.addProperty("source", source);
        return obj;
    }
}
