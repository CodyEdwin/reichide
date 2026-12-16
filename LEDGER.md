# LEDGER — reichide

Append-only narrative of decisions, incidents and verified results.

- **2026-12-15** — Project initialized. Language decision after analysis:
  C first (GTK 4) for native UI/core, Python for dev/test tooling, Java only
  for the headless engine because Gradle Tooling API and OpenCode ACP are
  JVM/JSON-RPC integrations (no Rust/Electron/JavaFX; opencode and JDK are
  reused from the system, never bundled). Shared SemVer profile written in
  `VERSIONING.md`; reichide starts at 0.1.0. Repository scaffolded with
  `INTENT.md`, `AGENTS.md`, `CHANGELOG.md`, `docs/`.

- **2026-12-15 — 0.2.0 Temurin + jdtls LSP client.** Installed Eclipse Temurin
  JDK 21.0.13.1+2 and 25.0.5.1+2 under `/opt/temurin/jdk-{21,25}` (SHA-256
  verified tarballs) and codified the "always Temurin" rule in Makefile, C
  engine lookup and Java `JdkDiscovery`. Added `lsp/` (JdtlsDiscovery,
  JdtlsInstallation, LspFraming, LspConnection, LspService) and `jdk/`
  packages to the engine; jdtls runs on the newest runtime (Temurin 25) with
  `JAVA_HOME`/PATH/runtimes pointing at the full compiler JDK (Temurin 21).
  Added C `lsp_bridge` + `core/textpos` and editor semantic/diagnostic/popup
  APIs; wired Java menu/hover/definition/references/format/complete/rename/
  restart and LSP events. Verified live under Wayland: jdtls ready, semantic
  highlighting, hover popup for `System`, red squiggle + Output problem count
  after injecting an error. Fixed duplicate jdtls start with CLI workspace,
  Save As URI handling and graceful engine SIGTERM shutdown. `make test`
  passes: 34 C tests + 15 Java tests including piped LSP connection and real
  jdtls semantic/hover/diagnostic integration.
