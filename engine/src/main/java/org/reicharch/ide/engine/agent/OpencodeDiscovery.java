/*
 * reichide engine — OpenCode binary discovery and validation.
 *
 * Responsibility: locate the external `opencode` executable without bundling
 * it. A requested value from Settings may be an absolute/relative path
 * containing a separator, or a bare command name resolved through $PATH and
 * common install locations. Validation checks the executable bit and reads
 * the version via `opencode --version` with a strict timeout so a broken or
 * hanging binary never stalls the engine. Pure helper; no process lifecycle
 * ownership beyond that short version probe.
 */
package org.reicharch.ide.engine.agent;

import org.reicharch.ide.engine.protocol.RpcException;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/** Filesystem discovery of the system `opencode` executable. */
public final class OpencodeDiscovery {
    private static final int VERSION_TIMEOUT_MS = 1500;
    private static final int VERSION_MAX_BYTES = 4096;

    private final Path userHome;
    private final String pathEnv;

    public OpencodeDiscovery(Path userHome, String pathEnv) {
        this.userHome = userHome == null ? Paths.get("/nonexistent") : userHome;
        this.pathEnv = pathEnv == null ? "" : pathEnv;
    }

    public static OpencodeDiscovery fromEnvironment() {
        String home = System.getProperty("user.home", "/home/reich");
        return new OpencodeDiscovery(Paths.get(home), System.getenv("PATH"));
    }

    /**
     * Resolve the executable to use. @requested may be empty (auto-detect),
     * a bare command name, or a path. Throws INVALID_PARAMS when an explicit
     * path/name is unusable and SERVER_ERROR when auto-detection finds none.
     */
    public OpencodeInstallation resolve(String requested) throws RpcException {
        String wanted = requested == null ? "" : requested.trim();
        if (!wanted.isEmpty()) {
            if (wanted.contains("/") || wanted.contains(File.separator)) {
                OpencodeInstallation explicit = validate(wanted, "settings");
                if (explicit == null) {
                    throw RpcException.invalidParams(
                            "Not an executable opencode binary: " + wanted);
                }
                return explicit;
            }
            // Bare command name from Settings ("opencode" by default):
            // search $PATH and the standard locations before failing.
            OpencodeInstallation found = findByCommandName(wanted, "settings");
            if (found == null) {
                throw RpcException.invalidParams(
                        "opencode executable not found on PATH: " + wanted);
            }
            return found;
        }
        OpencodeInstallation found = findByCommandName("opencode", "auto");
        if (found == null) {
            throw RpcException.serverError(
                    "opencode not found; install it or set its path in Settings → Agent");
        }
        return found;
    }

    /** List all usable installations discovered from PATH and fixed dirs. */
    public List<OpencodeInstallation> discover() {
        Map<String, OpencodeInstallation> found = new LinkedHashMap<>();
        for (String dir : candidateDirs()) {
            addCandidate(found, Paths.get(dir).resolve("opencode"), "PATH");
        }
        for (String fixed : fixedPaths()) {
            addCandidate(found, Paths.get(fixed), "system");
        }
        return new ArrayList<>(found.values());
    }

    private OpencodeInstallation findByCommandName(String command, String source)
            throws RpcException {
        for (String dir : candidateDirs()) {
            OpencodeInstallation found = validate(
                    Paths.get(dir).resolve(command).toString(), source);
            if (found != null) {
                return found;
            }
        }
        // Fixed locations are only fallbacks for the default command name;
        // an explicitly configured custom command must come from $PATH.
        if ("opencode".equals(command)) {
            for (String fixed : fixedPaths()) {
                OpencodeInstallation found = validate(fixed, source);
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }

    private void addCandidate(Map<String, OpencodeInstallation> found, Path path,
                              String source) {
        if (found.size() >= 8) {
            return;
        }
        OpencodeInstallation install = validate(path.toString(), source);
        if (install != null) {
            found.putIfAbsent(install.path(), install);
        }
    }

    private List<String> candidateDirs() {
        List<String> dirs = new ArrayList<>();
        for (String entry : pathEnv.split(java.util.regex.Pattern.quote(
                System.getProperty("path.separator", ":")))) {
            if (!entry.isEmpty()) {
                dirs.add(entry);
            }
        }
        return dirs;
    }

    private List<String> fixedPaths() {
        return List.of(
                "/usr/local/bin/opencode",
                "/usr/bin/opencode",
                userHome.resolve(".opencode/bin/opencode").toString(),
                userHome.resolve(".local/bin/opencode").toString(),
                userHome.resolve("bin/opencode").toString());
    }

    /**
     * Validate @path and read its version. Returns null when not an
     * executable regular file. Version probing is best-effort: an execution
     * failure yields "unknown" but does not reject the binary.
     */
    public static OpencodeInstallation validate(String path, String source) {
        if (path == null || path.trim().isEmpty()) {
            return null;
        }
        try {
            Path candidate = Paths.get(path.trim()).toAbsolutePath().normalize();
            if (!Files.isRegularFile(candidate) || !Files.isExecutable(candidate)) {
                return null;
            }
            Path real = candidate.toRealPath();
            String version = probeVersion(real);
            return new OpencodeInstallation(real.toString(), version, source);
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** Run `opencode --version` with a hard timeout and bounded output. */
    private static String probeVersion(Path executable) {
        Process process = null;
        try {
            ProcessBuilder builder = new ProcessBuilder(
                    executable.toString(), "--version");
            builder.redirectErrorStream(true);
            process = builder.start();
            if (!process.waitFor(VERSION_TIMEOUT_MS, TimeUnit.MILLISECONDS)) {
                return "unknown";
            }
            try (InputStream in = process.getInputStream()) {
                byte[] bytes = in.readNBytes(VERSION_MAX_BYTES);
                String text = new String(bytes, StandardCharsets.UTF_8).trim();
                int newline = text.indexOf('\n');
                if (newline >= 0) {
                    text = text.substring(0, newline).trim();
                }
                if (!text.isEmpty() && process.exitValue() == 0) {
                    return text;
                }
            }
        } catch (IOException e) {
            return "unknown";
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return "unknown";
        } finally {
            if (process != null && process.isAlive()) {
                process.destroyForcibly();
            }
        }
        return "unknown";
    }
}
