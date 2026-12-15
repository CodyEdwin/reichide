# ReichIDE

Native desktop Java IDE for ReichArch and Linux desktops: C/GTK 4 UI, a
headless Java engine for Gradle Tooling API / compiler / language-server /
OpenCode ACP integration, and zero heavyweight runtimes.

- **Editor**: tabs, line numbers, Java syntax highlighting, current-line and
  bracket highlight, auto-indent, undo/redo, atomic save, dirty tracking,
  workspace tree.
- **Settings**: all preferences persisted atomically in
  `~/.config/reichide/settings.ini` (General, Editor, Gradle, Agent,
  Language Server pages).
- **Engine**: newline-delimited JSON-RPC over stdio; Gradle installation
  discovery, Tooling API project sync and async task execution with streaming
  output/cancel. Tooling API jars are loaded in an isolated child class loader
  from the selected Gradle installation, so the engine starts without Gradle.
- **Roadmap**: Gradle version/JVM management, jdtls LSP integration (in
  progress), OpenCode ACP agent panel, terminal, debugger; see `INTENT.md`,
  `VERSIONING.md`, `docs/ARCHITECTURE.md`.

## Build, test, run

```sh
make                 # build build/reichide + build/reichide-engine.jar
make test            # all C + Java tests (must pass 100%)
make smoke           # launch the window and exit automatically (display needed)
make install         # install to /usr/local + desktop entry/icon (may need sudo/doas)
./build/reichide [folder] [file.java]
```

Requirements: GTK 4, json-glib, gio-unix, GLib (dev packages), a JDK 17+
(`JAVA_HOME` or `/usr/lib/jvm/java-21-openjdk-arm64`) and an installed Gradle
distribution (for the Tooling API compile-time jar; runtime uses the Gradle
selected in Settings).

## Repository standards

Read `AGENTS.md` (quality bar, modularity, comments, packaging, testing),
`INTENT.md` (vision/milestones/budgets), `VERSIONING.md` (SemVer profile),
`CHANGELOG.md`, `LEDGER.md`, `docs/ARCHITECTURE.md`, `docs/DECISIONS.md`.
