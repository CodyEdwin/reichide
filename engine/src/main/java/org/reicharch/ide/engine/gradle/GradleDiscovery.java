/*
 * reichide engine — Gradle installation discovery.
 *
 * Responsibility: find usable Gradle distributions without downloading or
 * executing Gradle:
 *   1. an explicit path from settings (validated by resolve())
 *   2. $GRADLE_HOME
 *   3. `gradle` on $PATH (resolved through symlinks)
 *   4. ~/.gradle/wrapper/dists/gradle-*-bin/<hash>/gradle-*
 * Results are deduplicated by canonical path and sorted newest version first.
 * The constructor takes userHome/env/path as plain strings so tests can run
 * against a temporary directory without touching the process environment.
 */
package org.reicharch.ide.engine.gradle;

import org.reicharch.ide.engine.protocol.RpcException;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.stream.Stream;

/** Pure filesystem discovery of installed Gradle distributions. */
public final class GradleDiscovery {
    private static final Pattern TOOLING_JAR =
            Pattern.compile("gradle-tooling-api-(\\d[^/]*)\\.jar");

    private final Path userHome;
    private final String gradleHomeEnv;
    private final String pathEnv;

    public GradleDiscovery(Path userHome, String gradleHomeEnv, String pathEnv) {
        this.userHome = userHome;
        this.gradleHomeEnv = gradleHomeEnv == null ? "" : gradleHomeEnv;
        this.pathEnv = pathEnv == null ? "" : pathEnv;
    }

    public static GradleDiscovery fromEnvironment() {
        String home = System.getProperty("user.home", "/home/reich");
        return new GradleDiscovery(Paths.get(home), System.getenv("GRADLE_HOME"),
                System.getenv("PATH"));
    }

    /** Auto-discover installations (no explicit settings path). */
    public List<GradleInstallation> discover() {
        Map<String, GradleInstallation> found = new LinkedHashMap<>();
        addCandidate(found, gradleHomeEnv, "GRADLE_HOME");
        for (Path executable : findPathExecutables()) {
            try {
                Path real = executable.toRealPath();
                Path home = real.getParent() != null ? real.getParent().getParent() : null;
                if (home != null) {
                    addCandidate(found, home.toString(), "PATH");
                }
            } catch (IOException ignored) {
                // dangling symlink or unreadable PATH entry: skip
            }
        }
        Path dists = userHome.resolve(".gradle").resolve("wrapper").resolve("dists");
        if (Files.isDirectory(dists)) {
            try (Stream<Path> stream = Files.walk(dists, 4)) {
                stream.filter(Files::isDirectory)
                        .filter(p -> p.getFileName().toString().startsWith("gradle-"))
                        .filter(p -> Files.isRegularFile(p.resolve("bin").resolve("gradle")))
                        .forEach(p -> addCandidate(found, p.toString(), "wrapper"));
            } catch (IOException ignored) {
                // unreadable wrapper cache: ignore, other sources still usable
            }
        }
        List<GradleInstallation> list = new ArrayList<>(found.values());
        list.sort((a, b) -> {
            int cmp = compareVersions(b.version(), a.version()); // newest first
            if (cmp != 0) {
                return cmp;
            }
            return a.home().compareTo(b.home());
        });
        return list;
    }

    /**
     * Resolve an explicit gradle_home parameter: empty means auto (first
     * discovered installation); non-empty must be a valid Gradle home.
     */
    public GradleInstallation resolve(String requestedHome) throws RpcException {
        String wanted = requestedHome == null ? "" : requestedHome.trim();
        if (!wanted.isEmpty()) {
            GradleInstallation explicit = validate(wanted, "settings");
            if (explicit == null) {
                throw RpcException.invalidParams(
                        "Not a Gradle installation directory: " + wanted);
            }
            return explicit;
        }
        List<GradleInstallation> all = discover();
        if (all.isEmpty()) {
            throw RpcException.serverError(
                    "No Gradle installation found (set Gradle home in Settings)");
        }
        return all.get(0);
    }

    private List<Path> findPathExecutables() {
        List<Path> result = new ArrayList<>();
        for (String entry : pathEnv.split(Pattern.quote(System.getProperty("path.separator", ":")))) {
            if (entry.isEmpty()) {
                continue;
            }
            Path candidate = Paths.get(entry, "gradle");
            if (Files.isRegularFile(candidate)) {
                result.add(candidate);
            }
        }
        return result;
    }

    private void addCandidate(Map<String, GradleInstallation> found, String path,
                              String source) {
        GradleInstallation install = validate(path, source);
        if (install != null) {
            found.putIfAbsent(install.home(), install);
        }
    }

    /** Validate @path and return an installation, or null if not usable. */
    public static GradleInstallation validate(String path, String source) {
        if (path == null || path.trim().isEmpty()) {
            return null;
        }
        try {
            Path home = Paths.get(path.trim()).toAbsolutePath().normalize();
            if (!Files.isDirectory(home)) {
                return null;
            }
            boolean hasLauncher = Files.isDirectory(home.resolve("lib"))
                    && Files.isRegularFile(home.resolve("bin").resolve("gradle"));
            if (!hasLauncher) {
                return null;
            }
            Path real = home.toRealPath();
            String version = detectVersion(real);
            return new GradleInstallation(real.toString(), version, source);
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }


    /** Numeric-aware version comparison: 8.13 > 8.5 > 7.6; qualifiers fall back to lexical. */
    static int compareVersions(String a, String b) {
        String[] left = a.split("[.\\-+]");
        String[] right = b.split("[.\\-+]");
        int count = Math.max(left.length, right.length);
        for (int i = 0; i < count; i++) {
            String l = i < left.length ? left[i] : "0";
            String r = i < right.length ? right[i] : "0";
            Long ln = tryParseLong(l);
            Long rn = tryParseLong(r);
            int cmp;
            if (ln != null && rn != null) {
                cmp = Long.compare(ln, rn);
            } else {
                cmp = l.compareTo(r);
            }
            if (cmp != 0) {
                return cmp;
            }
        }
        return 0;
    }

    private static Long tryParseLong(String value) {
        try {
            return Long.parseLong(value);
        } catch (NumberFormatException e) {
            return null;
        }
    }

    private static String detectVersion(Path home) {
        Path lib = home.resolve("lib");
        if (Files.isDirectory(lib)) {
            try (Stream<Path> jars = Files.list(lib)) {
                List<String> versions = jars.map(p -> p.getFileName().toString())
                        .map(TOOLING_JAR::matcher)
                        .filter(Matcher::matches)
                        .map(m -> m.group(1))
                        .sorted()
                        .toList();
                if (!versions.isEmpty()) {
                    return versions.get(versions.size() - 1);
                }
            } catch (IOException ignored) {
                // fall through to directory-name detection
            }
        }
        String name = home.getFileName() == null ? "" : home.getFileName().toString();
        if (name.startsWith("gradle-")) {
            return name.substring("gradle-".length());
        }
        return "unknown";
    }
}
