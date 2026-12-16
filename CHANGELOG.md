# Changelog — reichide

SemVer; see `VERSIONING.md`.

## 0.2.0 — 2026-12-15

- **Eclipse Temurin JDK policy**: pinned `packaging/install-temurin.sh`
  installs Temurin JDK 21 (`/opt/temurin/jdk-21`) and JDK 25
  (`/opt/temurin/jdk-25`). Makefile, C engine launcher and Java `JdkDiscovery`
  prefer Temurin. Engine/Gradle run on Temurin 21; jdtls 1.64 runs on Temurin
  25 while projects/Gradle get the full Temurin 21 `JAVA_HOME`/runtimes.
- **jdtls LSP engine** (`engine/.../lsp`, `jdk`): JDT LS discovery and
  validation (config_linux/config_linux_arm), per-workspace data directories,
  Content-Length framing + JSON-RPC connection with server-request handling,
  lifecycle (initialize/initialized/didChangeConfiguration/shutdown), document
  sync (`lsp.didOpen/didChange/didSave/didClose`) and generic `lsp.request`,
  diagnostics/configurable runtimes with one full JDK per major, semantic
  token legend export, `lsp.status`/`lsp.progress`/`lsp.diagnostics`/`lsp.log`/
  `lsp.exited` events.
- **C editor language features**: `lsp_bridge` module driving document
  lifecycle/debounce, semantic token tags (types/methods/parameters/
  variables/...), diagnostic squiggles, UTF-8↔UTF-16 position helpers
  (`core/textpos`), hover/completion popover, go-to-definition (F12),
  find-references (Shift+F12), format document, rename dialog, restart server,
  Java menu and status-bar indicator. Choosing an explicit CLI path no longer
  starts jdtls twice; Save As re-opens the new URI; engine shutdown sends
  SIGTERM so jdtls and daemons exit cleanly.
- Tests: LSP framing/connection (piped fake server), jdtls and JDK discovery,
  LspService error paths and real jdtls integration (semantic tokens, hover,
  diagnostics), UTF-16 position C tests; Gradle version test now follows the
  selected installation.

## 0.1.0 — 2026-12-15

- Initial foundation release.
- C/GTK 4 native UI shell: application window, menus, sidebar project tree,
  tabbed editor with line numbers, Java syntax highlighting, save/open folder,
  status bar and settings dialog foundation.
- Headless Java engine (`reichide-engine`) spoken to over newline-delimited
  JSON-RPC on stdio: ping/info, Gradle installation discovery, Gradle Tooling
  API project sync and task execution with streaming output/cancel.
- Core C modules: `util`, `settings`, `workspace`, `syntax`, `engine`,
  `editor`, `project_tree`, `settings_dialog`.
- Tests: C unit tests for core modules, Java tests for JSON-RPC/dispatcher/
  Gradle discovery + real Tooling API sync on a temp project, GTK smoke test.
