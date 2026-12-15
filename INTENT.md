# ReichIDE — Intent

ReichIDE is the long-lived, first-party desktop Java IDE for ReichArch and for
any Linux desktop. It exists to make Java development on desktop fast, native
and pleasant without Electron, Rust or a second language runtime that wastes
space and memory.

## Non-negotiables

1. **Smallest reasonable footprint.** Reuse what the system already has:
   GTK 4 / GLib / Cairo / Pango for the native UI, the installed JDK and
   Gradle for Java tooling, Python only for developer/test scripts, and the
   already-installed `opencode` binary for the agent (never bundled).
2. **Native everywhere.** A normal `.desktop` application that follows the
   desktop theme, works on Wayland and X11/XWayland, supports CSD/SSD,
   clipboard, drag-and-drop, native file dialogs, notifications and
   single-instance file opening.
3. **Full Gradle integration.** Real Tooling API: project sync, task
   listing/running with streaming output and cancellation, dependency model,
   Gradle wrapper/installation selection and per-project JVM selection.
4. **OpenCode agent built in like Zed.** Agent Client Protocol (`opencode acp`)
   panel with sessions, streaming chat, tool-call cards, permission dialogs,
   model/mode selection, selection/file context attach, live diffs into open
   editors and an integrated terminal/command view.
5. **Java language intelligence with Eclipse JDT LS.** Essential, not
   optional: a full LSP client for jdtls (diagnostics, completion, hover,
   signature help, go-to-definition, references, document/workspace symbols,
   rename, code actions, formatting, organize imports) wired to the build
   classpath from Gradle, plus syntax highlighting, indentation, bracket
   matching, find/replace, go-to-line, run configurations, test runner and
   debugger (JDWP). jdtls is auto-discovered (settings override) and its
   indexes live in `~/.cache/reichide/jdtls`; it is never bundled.
6. **Settings for everything.** A complete, searchable settings window
   (appearance, editor, files, build/Gradle, JVM, run configurations, agent,
   keybindings, terminal) persisted atomically and applied live.
7. **Quality without shortcuts.** Every module has a clear responsibility,
   documented contracts, no hidden global state, no unbounded work on the UI
   thread, explicit lifetimes, and tests. Maximum modularity everywhere:
   opaque C objects per module, small Java classes in responsibility-based
   packages, narrow interfaces, commented contracts, clean packaging metadata.
   Every release has a passing test suite, changelog entry, ledger entry and
   updated docs.
8. **Memory discipline.** C UI with no per-frame allocations where avoidable;
   Java engine runs with a bounded heap (`-Xms16m -Xmx256m`) and shares one
   Gradle daemon; lazy loading for trees/projects; idle work is debounced.
9. **Longevity.** Versioned settings/session/protocol formats with migration,
   stable module boundaries, so this IDE can be maintained and extended for
   years.

## Product definition (what “done” means)

- Start ReichIDE from the app menu, a terminal, or by opening a file/folder.
- Open a Gradle Java project; ReichIDE discovers Gradle/JDK, syncs the project
  model (sources, modules, classpath, tasks, dependencies) and shows it in the
  sidebar/status bar.
- Edit Java files with a first-class editor (tabs, line numbers, syntax
  highlighting, undo/redo, find/replace, go-to-line, auto-indent, bracket
  matching, encoding/EOL, session restore).
- Run Gradle tasks and Java run configurations with a readable streaming
  console, stop button and error navigation.
- Use the OpenCode agent panel to ask for changes; review diffs, approve or
  reject tool actions, attach files/selections/lines, resume sessions and pick
  model/mode.
- Configure every behavior in Settings; everything persists across restarts.
- Install/uninstall without leaving junk; live comfortably alongside other
  desktop IDEs.

## Milestones (see VERSIONING.md for version mapping)

- **M0 / 0.1.0 Foundation**: docs + repo standards, C GTK4 shell, workspace
  tree, editor tabs + Java syntax + save/open, settings foundation, Java engine
  IPC, unit tests, smoke test.
- **M1 / 0.2.0 Gradle**: Tooling API discovery/sync/project model/tasks,
  streaming build console, cancel, Gradle version selection.
- **M2 / 0.3.0 JVM + run configs + jdtls**: JVM discovery/selection, **jdtls
  LSP client** (diagnostics/completion/hover/definition/references/format/code
  actions/rename/symbols) with classpath from Gradle, run/debug configs,
  compiler/fallback diagnostics, test runner, problems panel.
- **M3 / 0.4.0 Agent (ACP)**: managed `opencode acp`, chat panel, permissions,
  diffs, context attach, sessions, model/mode selector.
- **M4 / 0.5.0 Editor power**: search/replace across project, go-to-symbol,
  refactoring basics, keymap editor, command palette.
- **M5 / 0.6.0 Terminal + debugger**: integrated terminal (PTY + VTE/vterm),
  JDWP debugger, watches/evaluate.
- **0.9.0 beta → 1.0.0 stable**: migration-safe formats, polish, docs, release
  packaging.

## Space / memory budgets

- New bytes on disk for the IDE itself: target < 15 MB excluding the JDK,
  Gradle, GTK and opencode already required by the system (C binary + small
  jars + icons/docs).
- UI process idle RSS: target < 80 MB.
- Engine process heap: `-Xmx256m`; one Gradle daemon reused across builds.
- No Electron/Node/Chromium, no Rust toolchain, no JavaFX, no bundled JRE,
  no bundled opencode.
