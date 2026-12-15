# Changelog — reichide

SemVer; see `VERSIONING.md`.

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
