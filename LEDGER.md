# LEDGER — reichide

Append-only narrative of decisions, incidents and verified results.

- **2026-12-15** — Project initialized. Language decision after analysis:
  C first (GTK 4) for native UI/core, Python for dev/test tooling, Java only
  for the headless engine because Gradle Tooling API and OpenCode ACP are
  JVM/JSON-RPC integrations (no Rust/Electron/JavaFX; opencode and JDK are
  reused from the system, never bundled). Shared SemVer profile written in
  `VERSIONING.md`; reichide starts at 0.1.0. Repository scaffolded with
  `INTENT.md`, `AGENTS.md`, `CHANGELOG.md`, `docs/`.
