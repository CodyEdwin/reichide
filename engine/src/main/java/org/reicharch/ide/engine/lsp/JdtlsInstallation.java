/*
 * reichide engine — immutable descriptor of an Eclipse JDT LS installation.
 *
 * Responsibility: carry the validated paths needed to launch jdtls (home,
 * platform config directory, Equinox launcher jar, detected version) and
 * serialize them for the UI/settings diagnostics. JdtlsDiscovery owns
 * validation.
 */
package org.reicharch.ide.engine.lsp;

import com.google.gson.JsonObject;

/** One usable jdtls installation. */
public record JdtlsInstallation(String home, String configDir,
                                String launcherJar, String version,
                                String source) {
    public JsonObject toJson() {
        JsonObject obj = new JsonObject();
        obj.addProperty("home", home);
        obj.addProperty("config_dir", configDir);
        obj.addProperty("launcher_jar", launcherJar);
        obj.addProperty("version", version);
        obj.addProperty("source", source);
        return obj;
    }
}
