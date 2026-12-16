/*
 * reichide engine — Eclipse JDT LS discovery and validation.
 *
 * Responsibility: find a runnable jdtls distribution without downloading or
 * bundling it, validate its layout (plugins/org.eclipse.equinox.launcher_*.jar,
 * config_linux[_arm]/config.ini, plugins/org.eclipse.jdt.ls.core_*.jar) and
 * select the right platform configuration directory for the current
 * architecture. Candidates: explicit setting path, $JDTLS_HOME, common system
 * locations, ~/.local/share/jdtls and `jdtls` on $PATH.
 */
package org.reicharch.ide.engine.lsp;

import org.reicharch.ide.engine.protocol.RpcException;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.stream.Stream;

/** Pure filesystem discovery of Eclipse JDT Language Server installs. */
public final class JdtlsDiscovery {
    private static final Pattern JDTLS_CORE_VERSION =
            Pattern.compile("org\\.eclipse\\.jdt\\.ls\\.core_(.+)\\.jar");

    private final Path userHome;
    private final String envHome;
    private final String pathEnv;
    private final String arch;

    public JdtlsDiscovery(Path userHome, String envHome, String pathEnv, String arch) {
        this.userHome = userHome;
        this.envHome = envHome == null ? "" : envHome;
        this.pathEnv = pathEnv == null ? "" : pathEnv;
        this.arch = arch == null ? "" : arch;
    }

    public static JdtlsDiscovery fromEnvironment() {
        String home = System.getProperty("user.home", "/home/reich");
        return new JdtlsDiscovery(Paths.get(home), System.getenv("JDTLS_HOME"),
                System.getenv("PATH"), System.getProperty("os.arch", ""));
    }

    /** List usable installations, explicit path first when provided. */
    public List<JdtlsInstallation> discover(String explicitPath)
            throws RpcException {
        Map<String, JdtlsInstallation> found = new LinkedHashMap<>();
        String explicit = explicitPath == null ? "" : explicitPath.trim();
        if (!explicit.isEmpty()) {
            JdtlsInstallation install = validate(explicit, "settings", arch);
            if (install == null) {
                throw RpcException.invalidParams(
                        "Not a jdtls installation directory: " + explicit);
            }
            found.put(install.home(), install);
            return new ArrayList<>(found.values());
        }
        addCandidate(found, envHome, "JDTLS_HOME");
        String[] fixed = {"/opt/jdtls", "/usr/share/jdtls", "/usr/share/java/jdtls",
                "/usr/lib/jvm/jdtls"};
        for (String candidate : fixed) {
            addCandidate(found, candidate, "system");
        }
        addCandidate(found, userHome.resolve(".local/share/jdtls").toString(),
                "user");
        addCandidate(found, userHome.resolve("jdtls").toString(), "user");
        for (Path executable : pathCandidates()) {
            try {
                Path real = executable.toRealPath();
                Path home = real.getParent() != null ? real.getParent().getParent()
                        : null;
                if (home != null) {
                    addCandidate(found, home.toString(), "PATH");
                }
            } catch (IOException ignored) {
                // dangling symlink or unreadable PATH entry
            }
        }
        return new ArrayList<>(found.values());
    }

    /** Resolve the installation to use, or throw a clear server error. */
    public JdtlsInstallation resolve(String explicitPath) throws RpcException {
        List<JdtlsInstallation> all = discover(explicitPath);
        if (all.isEmpty()) {
            throw RpcException.serverError(
                    "jdtls (Eclipse JDT Language Server) not found; install it "
                            + "or set its path in Settings → Language Server");
        }
        return all.get(0);
    }

    private void addCandidate(Map<String, JdtlsInstallation> found, String path,
                              String source) {
        JdtlsInstallation install = validate(path, source, arch);
        if (install != null) {
            found.putIfAbsent(install.home(), install);
        }
    }

    private List<Path> pathCandidates() {
        List<Path> result = new ArrayList<>();
        String sep = System.getProperty("path.separator", ":");
        for (String entry : pathEnv.split(Pattern.quote(sep))) {
            if (entry.isEmpty()) {
                continue;
            }
            Path candidate = Paths.get(entry, "jdtls");
            if (Files.isRegularFile(candidate)) {
                result.add(candidate);
            }
        }
        return result;
    }

    /**
     * Validate @path and return an installation, or null when unusable.
     * @arch is injectable for tests ("aarch64" selects config_linux_arm).
     */
    public static JdtlsInstallation validate(String path, String source,
                                             String arch) {
        if (path == null || path.trim().isEmpty()) {
            return null;
        }
        try {
            Path home = Paths.get(path.trim()).toAbsolutePath().normalize();
            Path plugins = home.resolve("plugins");
            if (!Files.isDirectory(home) || !Files.isDirectory(plugins)) {
                return null;
            }
            String configName = "config_linux";
            if ((arch.startsWith("aarch64") || arch.startsWith("arm64"))
                    && Files.isRegularFile(home.resolve("config_linux_arm")
                    .resolve("config.ini"))) {
                configName = "config_linux_arm";
            }
            Path config = home.resolve(configName);
            if (!Files.isRegularFile(config.resolve("config.ini"))) {
                return null;
            }
            Path launcher = null;
            String version = "unknown";
            try (Stream<Path> files = Files.list(plugins)) {
                List<Path> list = files.toList();
                for (Path file : list) {
                    String name = file.getFileName().toString();
                    if (name.startsWith("org.eclipse.equinox.launcher_")
                            && name.endsWith(".jar")) {
                        launcher = file;
                    }
                    Matcher matcher = JDTLS_CORE_VERSION.matcher(name);
                    if (matcher.matches()) {
                        version = matcher.group(1);
                    }
                }
            }
            if (launcher == null) {
                return null;
            }
            Path realHome = home.toRealPath();
            return new JdtlsInstallation(realHome.toString(),
                    realHome.resolve(configName).toString(),
                    realHome.resolve("plugins")
                            .resolve(launcher.getFileName()).toString(),
                    version, source);
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }
}
