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

- **2026-12-15 — 0.3.0 OpenCode ACP agent.** Added engine `agent/`
  (OpencodeDiscovery, AcpFraming, AcpConnection with async responder,
  AcpService with session/config/prompt/cancel/permission/fs-sandbox and
  `agent.*` RPC/events) and C `ui/agent_panel` + app integration: right-hand
  toggleable chat panel, streaming updates, tool cards, plan card, permission
  cards, config popover, token usage, attach active file, context propagation,
  lazy start, auto-approve, workspace reset and clean shutdown. Probed live
  `opencode acp` (protocol v1, model/mode/effort config options, permission
  semantics) and verified UI end-to-end: prompt/response streaming, config
  mode switch Build→Plan, permission Allowed flow with recorded outcome, and
  clean child termination on quit. Fixed Gson dropping explicit JSON null
  members (ACP result:null). `make test` passes 19 C tests + 19 Java tests
  (38 total; ACP framing/connection/service fake-agent + real opencode
  handshake).

- **2026-12-15 — 0.4.0 jdtls advanced features.** Added LSP bridge support
  for signature help, code actions, organize imports (`java.edit.
  organizeImports` workspace edit), document/workspace symbols and
  completion application (including additionalTextEdits), with unified
  WorkspaceEdit application to open editors and closed files (UTF-16 ↔ UTF-8
  byte offsets, descending-order edits). Added filtered GTK chooser dialogs
  and Java actions/accelerators; fixed chooser Escape handling and centered
  query/rename dialog layouts. Live-verified organize imports (unused imports
  removed in buffer), completion insertion, document/workspace symbol
  search/navigation and code-action listing against real jdtls. `make test`
  passes 19 C + 19 Java tests.

- **2026-12-15 — 0.4.1 diagnostics detail.** `lsp_bridge` now logs each
  jdtls diagnostic to Output as `file:line:col: severity: message` alongside
  the existing per-file problem count. `make test` passes 19 C + 19 Java
  tests; smoke test clean.
