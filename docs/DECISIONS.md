# Decisions (ADR log)

## ADR-001: C/GTK4 UI + Java headless engine (2026-12-15)

**Decision:** Implement the IDE UI/core in C with GTK4/GLib/Cairo/Pango, keep a
headless Java engine only where the JVM is mandatory (Gradle Tooling API,
jdtls/ACP process management and later compiler APIs), and use Python only for
developer/test scripts.

**Why:** Reuses the already-installed GTK4 and JDK/Gradle (no Rust toolchain,
no Electron/Node, no JavaFX), keeps UI memory/startup low and native on
Wayland/X11, while Gradle's Tooling API and the Java ecosystem stay available
in one small engine process. opencode and jdtls are external binaries reused at
runtime, never bundled.

**Consequences:** Engine is a child process with a line-JSON JSON-RPC protocol;
C UI uses GIOChannel watch (no threads); Tooling API jars are isolated via a
child-first class loader so the engine still starts without Gradle.

## ADR-002: Gson vendored for JSON-RPC (2026-12-15)

**Decision:** Vendor gson-2.10.jar (~286 KB, Apache-2.0) in `engine/lib/`.

**Why:** JSON parsing/serialisation is security-sensitive and pervasive
(protocol, Gradle events, LSP, ACP); a well-tested library is lower risk than a
hand-written parser and small enough to fit the space budget.

## ADR-003: jdtls as the Java language server (2026-12-15)

**Decision:** Use Eclipse JDT LS (`jdtls`) as the Java language server,
discovered from settings or auto-discovery; never bundle it.

**Why:** It provides Eclipse-grade semantic highlighting, diagnostics,
completion, hover, navigation, references, formatting, code actions, symbols
and rename, and is the same engine behind VS Code/Eclipse Java tooling.
Indexes live under `~/.cache/reichide/jdtls`. Fallback regex highlighting
remains for when jdtls is unavailable.

## ADR-004: SemVer profile (2026-12-15)

Adopted `VERSIONING.md` shared across ReichArch projects: PATCH for fixes,
MINOR for new capabilities/milestones, MAJOR for breaking changes/1.0.
