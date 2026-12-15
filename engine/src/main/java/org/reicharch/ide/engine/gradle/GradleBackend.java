/*
 * reichide engine — Tooling API backend abstraction.
 *
 * Responsibility: decouple the always-loaded GradleService facade from the
 * Gradle Tooling API classes. The real implementation lives in the `tooling`
 * subpackage and is loaded by BackendLoader in a child class loader that has
 * the discovered Gradle installation's lib/*.jar on its classpath. This lets
 * the engine start (ping/info/discovery) even on machines without Gradle and
 * keeps Gradle jars out of the engine's own runtime classpath.
 */
package org.reicharch.ide.engine.gradle;

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;

import org.reicharch.ide.engine.protocol.RpcException;

/** Operations that require Gradle Tooling API classes. */
public interface GradleBackend {
    /** Load the build model for params.workspace. */
    JsonElement sync(JsonObject params) throws RpcException;

    /** Start an async build; events are delivered through the EventSink. */
    JsonElement run(JsonObject params) throws RpcException;

    /** Cancel the active build if any. */
    JsonElement cancel(JsonObject params);

    /** True while an async build is running. */
    boolean isBuildRunning();
}
