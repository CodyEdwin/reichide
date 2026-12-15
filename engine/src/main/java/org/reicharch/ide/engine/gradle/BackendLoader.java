/*
 * reichide engine — isolated Tooling API loader.
 *
 * Responsibility: construct a ToolingGradleBackend instance whose class
 * loader can see the Tooling API jars of a discovered Gradle installation.
 * The engine's own classes are already on the parent classpath, so only the
 * `gradle.tooling` package is loaded child-first from the engine code-source
 * location; every other class (Gson, Json, RpcException, this interface)
 * delegates to the parent loader so types remain identical across the
 * boundary.
 */
package org.reicharch.ide.engine.gradle;

import org.reicharch.ide.engine.protocol.EventSink;
import org.reicharch.ide.engine.protocol.RpcError;
import org.reicharch.ide.engine.protocol.RpcException;

import java.io.IOException;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

/** Creates the Tooling API backend in a child-first class loader. */
final class BackendLoader {
    private static final String TOOLING_PACKAGE =
            "org.reicharch.ide.engine.gradle.tooling.";

    private BackendLoader() {
    }

    private static final class ChildFirstLoader extends URLClassLoader {
        ChildFirstLoader(URL[] urls, ClassLoader parent) {
            super(urls, parent);
        }

        @Override
        protected Class<?> loadClass(String name, boolean resolve)
                throws ClassNotFoundException {
            if (name.startsWith(TOOLING_PACKAGE)) {
                synchronized (getClassLoadingLock(name)) {
                    Class<?> loaded = findLoadedClass(name);
                    if (loaded == null) {
                        loaded = findClass(name);
                    }
                    if (resolve) {
                        resolveClass(loaded);
                    }
                    return loaded;
                }
            }
            return super.loadClass(name, resolve);
        }
    }

    private static void addJars(Path dir, List<URL> urls) throws IOException {
        if (!Files.isDirectory(dir)) {
            return;
        }
        try (DirectoryStream<Path> jars = Files.newDirectoryStream(dir, "*.jar")) {
            for (Path jar : jars) {
                urls.add(jar.toUri().toURL());
            }
        }
    }

    static GradleBackend load(GradleInstallation installation,
                              GradleDiscovery discovery, EventSink events)
            throws RpcException {
        try {
            List<URL> urls = new ArrayList<>();
            URL codeSource = GradleService.class.getProtectionDomain()
                    .getCodeSource().getLocation();
            if (codeSource != null) {
                urls.add(codeSource);
            }
            Path libDir = Paths.get(installation.home()).resolve("lib");
            if (!Files.isDirectory(libDir)) {
                throw RpcException.serverError(
                        "Gradle installation has no lib directory: " + installation.home());
            }
            addJars(libDir, urls);
            // Some model/failure types live in the plugins directory of a
            // full Gradle distribution; include them so Tooling API error
            // details and rich models can be deserialized.
            addJars(libDir.resolve("plugins"), urls);
            if (urls.size() <= 1) {
                throw RpcException.serverError(
                        "No Gradle Tooling API jars in " + libDir);
            }
            ChildFirstLoader loader = new ChildFirstLoader(
                    urls.toArray(new URL[0]),
                    GradleService.class.getClassLoader());
            Class<?> clazz = Class.forName(
                    TOOLING_PACKAGE + "ToolingGradleBackend", true, loader);
            Object instance = clazz
                    .getConstructor(GradleDiscovery.class, EventSink.class)
                    .newInstance(discovery, events);
            if (!(instance instanceof GradleBackend backend)) {
                throw new IllegalStateException("backend does not implement GradleBackend");
            }
            return backend;
        } catch (RpcException e) {
            throw e;
        } catch (IOException | ReflectiveOperationException | RuntimeException e) {
            throw new RpcException(RpcError.SERVER_ERROR,
                    "Cannot load Gradle Tooling API from " + installation.home()
                            + ": " + e.getMessage());
        }
    }
}
