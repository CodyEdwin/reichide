/*
 * reichide engine — discovery of installed Java runtimes/JDKs.
 *
 * Responsibility: inspect /usr/lib/jvm (or a test directory), parse the
 * `release` file for JAVA_VERSION, and classify each entry as a full JDK
 * (bin/javac present) or a JRE. This separates two concerns:
 *   - jdtls itself may need the newest runtime (Eclipse 4.42 requires Java 25)
 *   - Gradle/Java projects need a full JDK with a compiler
 * Results are deduplicated by canonical path and sorted by major version.
 */
package org.reicharch.ide.engine.jdk;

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

/** Pure filesystem discovery of Java installations. */
public final class JdkDiscovery {
    private static final Pattern RELEASE_VERSION =
            Pattern.compile("JAVA_VERSION=\"([^\"]+)\"");
    private static final Pattern NAME_VERSION =
            Pattern.compile("(?:java-|jdk-)?(?:1\\.)?(\\d+)");

    private JdkDiscovery() {
    }

    public static List<JdkInfo> discover(Path jvmDir) {
        return discover(jvmDir, false);
    }

    public static List<JdkInfo> discover(Path jvmDir, boolean temurin) {
        Map<String, JdkInfo> found = new LinkedHashMap<>();
        if (jvmDir == null || !Files.isDirectory(jvmDir)) {
            return new ArrayList<>();
        }
        try (Stream<Path> stream = Files.list(jvmDir)) {
            for (Path dir : stream.toList()) {
                if (!Files.isDirectory(dir) || !Files.isExecutable(dir.resolve("bin/java"))) {
                    continue;
                }
                try {
                    Path real = dir.toRealPath();
                    String home = real.toString();
                    if (found.containsKey(home)) {
                        continue;
                    }
                    String version = readReleaseVersion(real);
                    int major = parseMajor(version);
                    if (major < 0) {
                        major = parseMajor(dir.getFileName().toString());
                    }
                    if (major < 0) {
                        continue;
                    }
                    boolean compiler = Files.isExecutable(real.resolve("bin/javac"));
                    found.put(home, new JdkInfo(home, major, version, compiler, temurin));
                } catch (IOException ignored) {
                    // unreadable/broken entry: skip
                }
            }
        } catch (IOException ignored) {
            return new ArrayList<>();
        }
        List<JdkInfo> result = new ArrayList<>(found.values());
        result.sort(Comparator.comparingInt(JdkInfo::major).thenComparing(JdkInfo::home));
        return result;
    }

    /** Temurin installs under /opt/temurin plus system /usr/lib/jvm. */
    public static List<JdkInfo> discoverDefault() {
        Map<String, JdkInfo> merged = new LinkedHashMap<>();
        // Temurin first so duplicate canonical paths keep the temurin flag.
        for (JdkInfo info : discover(Paths.get("/opt/temurin"), true)) {
            merged.put(info.home(), info);
        }
        for (JdkInfo info : discover(Paths.get("/usr/lib/jvm"), false)) {
            merged.putIfAbsent(info.home(), info);
        }
        List<JdkInfo> result = new ArrayList<>(merged.values());
        result.sort(Comparator.comparingInt(JdkInfo::major)
                .thenComparing(JdkInfo::temurin)
                .thenComparing(JdkInfo::home));
        return result;
    }

    /**
     * Full JDK (has javac) for Gradle/projects. Prefers a Gradle-compatible
     * major (<= 23) because Gradle 8.x cannot compile build scripts on newer
     * runtimes; among candidates picks the highest compatible major, then
     * Eclipse Temurin, then a stable path. Falls back to the highest compiled
     * runtime when no compatible JDK is installed.
     */
    public static JdkInfo bestCompilerJdk(List<JdkInfo> all) {
        JdkInfo best = null;
        for (JdkInfo info : all) {
            if (!info.hasCompiler() || info.major() < 17) {
                continue;
            }
            if (best == null || compareForCompiler(info, best) < 0) {
                best = info;
            }
        }
        return best;
    }

    /** Negative when @a is a better Gradle/project JDK than @b. */
    private static int compareForCompiler(JdkInfo a, JdkInfo b) {
        int aCompat = a.major() <= 23 ? 0 : 1;
        int bCompat = b.major() <= 23 ? 0 : 1;
        if (aCompat != bCompat) {
            return Integer.compare(aCompat, bCompat);
        }
        if (a.major() != b.major()) {
            return Integer.compare(b.major(), a.major());
        }
        if (a.temurin() != b.temurin()) {
            return a.temurin() ? -1 : 1;
        }
        return a.home().compareTo(b.home());
    }

    /**
     * Newest runtime for jdtls itself (Eclipse 4.42 requires Java 25). On a
     * major tie prefers Temurin, then the lexicographically smallest path so
     * selection is deterministic regardless of filesystem ordering.
     */
    public static JdkInfo newestRuntime(List<JdkInfo> all) {
        JdkInfo best = null;
        for (JdkInfo info : all) {
            if (info.major() < 17) {
                continue;
            }
            if (best == null) {
                best = info;
                continue;
            }
            if (info.major() != best.major()) {
                if (info.major() > best.major()) {
                    best = info;
                }
            } else if (info.temurin() != best.temurin()) {
                if (info.temurin()) {
                    best = info;
                }
            } else if (info.home().compareTo(best.home()) < 0) {
                best = info;
            }
        }
        return best;
    }

    private static String readReleaseVersion(Path home) {
        Path release = home.resolve("release");
        if (!Files.isRegularFile(release)) {
            return "";
        }
        try {
            for (String line : Files.readAllLines(release)) {
                Matcher m = RELEASE_VERSION.matcher(line);
                if (m.find()) {
                    return m.group(1);
                }
            }
        } catch (IOException ignored) {
            // fall back to directory name parsing
        }
        return "";
    }

    private static int parseMajor(String text) {
        if (text == null || text.isEmpty()) {
            return -1;
        }
        Matcher m = NAME_VERSION.matcher(text);
        if (!m.find()) {
            return -1;
        }
        try {
            return Integer.parseInt(m.group(1));
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
