# AGENTS — reichide

## Scope

`reichide` is the native desktop Java IDE. It owns the GTK 4/C UI process, the
headless Java engine (Gradle Tooling API, compiler integration, OpenCode ACP
client), packaging and its tests. It does not own the Android app
(`ReichArch`), the desktop shell (`reichdesk`) or OS tooling (`reich-os`).

## Quality bar (standing user requirement)

**HIGHEST QUALITY. NO CORNER CUTTING. NO KNOWN BUGS. FULL TESTS.**

- **ALWAYS BE AS MODULAR AS POSSIBLE — everywhere, without exception.**
  Split code by responsibility into small modules/classes; one public job per
  module; narrow interfaces; real encapsulation (opaque structs in C, private
  fields in Java, no reach-through); prefer new focused files over growing
  existing ones; refactor when a module starts doing too much. Do not wait to
  be asked.
- **COMMENT EVERYTHING that matters.** Every file has a header comment stating
  its responsibility and ownership rules; every public function/type documents
  what it does, parameters, return/ownership and thread assumptions; every
  non-trivial block explains *why*, not just what. No noise comments and no
  commented-out code.
- **Package cleanly.** C modules live in `src/core/`, `src/protocol/`,
  `src/engine/`, `src/ui/`, with matching headers under `include/reichide/`
  and `rh_` namespaced symbols; Java code lives in responsibility-based
  packages under `org.reicharch.ide.engine.*`; install assets live under
  `packaging/` and are installed into standard FHS locations
  (`/usr/local/bin`, `/usr/local/lib/reichide`, `/usr/share/applications`,
  `/usr/share/icons`) by `make install`. Keep packaging metadata versioned
  from one source of truth (`Makefile` VERSION).
- UI thread never blocks on filesystem scans, network, Gradle or agent I/O.
- Checked allocations and file descriptors; every callback has a clear owner
  and lifetime; no use-after-free/dangling pointers; compile with
  `-Wall -Wextra` and zero warnings.
- Every behavior is covered by a test that runs in `make test`; tests must be
  deterministic and pass 100% before commit.
- Document limitations honestly in `INTENT.md`, `STATE`-like notes and
  `CHANGELOG.md`; never claim a feature is done before its test passes.

## Language profile

- **C first** (GTK 4, GLib, Cairo, Pango) for the native UI and core logic:
  smallest memory/disk footprint, consistent with `reich-comp`.
- **Python** when it is the best tool for developer scripts, build/test
  automation and tooling helpers; do not add Python as a runtime dependency of
  the IDE.
- **Java only where the JVM is required**: the headless engine for Gradle
  Tooling API / javac / LSP / ACP client (Gradle and Eclipse JDT LS are
  JVM-only). Never Kotlin. No Rust, Electron, Node, JavaFX.
- **Always use Eclipse Temurin JDKs when a JDK is needed.** Install the pinned
  Temurin JDK 21 (`/opt/temurin/jdk-21`, full JDK for the engine/Gradle and
  Java projects) and JDK 25 (`/opt/temurin/jdk-25`, runtime for jdtls 1.64)
  with `packaging/install-temurin.sh`. `Makefile`, `rh_engine_find_java()` and
  `JdkDiscovery` prefer Temurin over `/usr/lib/jvm` system runtimes.

## Versioning and release standards

- Follow `VERSIONING.md` (shared ReichArch SemVer profile): PATCH for fixes and
  internal work only; MINOR (reset PATCH to 0) for new user-visible capability
  or milestone; MAJOR for breaking changes or 1.0. Start at `0.1.0`.
- Every shipped change updates `CHANGELOG.md` and appends to `LEDGER.md`
  (narrative, append-only). Architectural choices go in `docs/DECISIONS.md`.
- Update `INTENT.md` when a milestone or a non-negotiable changes.

## Hard rules

1. Never touch DRM/SurfaceFlinger or Android's shared mounts; the IDE is a
   normal desktop app.
2. Bind any local sockets/IPC to loopback/stdio; validate paths; don't follow
   workspace symlinks outside the workspace for agent file writes.
3. Never bundle `opencode`, `jdtls`, the JDK, or Gradle; locate them at
   runtime, with settings overrides. Only Eclipse Temurin JDKs are used for
   building/running the IDE and jdtls (install script is pinned by SHA-256).
4. Do not add heavyweight runtimes/libraries. Gson (Apache-2.0, ~280 KB) is
   vendored in `engine/lib/` for JSON-RPC because writing a JSON parser is
   riskier than the space saving; everything else in C uses system GLib/
   json-glib/GTK 4.
5. Keep the default Java engine heap bounded (`-Xms16m -Xmx256m`) and one
   Gradle daemon per configured Gradle home.
6. After installing/updating the Android app for integration testing, use
   `../reicharch/scripts/restart-app.sh` so the app is relaunched automatically.
7. All tests must pass (`make test`) before every commit. Do not commit
   generated `.class`/object binaries; only source, assets, docs and tests.

## Layout

```
src/ include/reichide/   C GTK4 UI + core modules
engine/src/              headless Java engine (Gradle Tooling API + ACP)
engine/tests/            Java test runner
tests/                   C unit tests
scripts/                 build/test/install helpers
docs/                    ARCHITECTURE.md, DECISIONS.md
assets/                  icons, .desktop templates
```

## Build / test / run

```sh
make                 # build C binary + Java engine
make test            # build and run all C + Java tests (must be 0 failures)
make smoke           # launch the GTK app in smoke mode (needs a display)
make install         # install to /usr/local (+ .desktop entry)
scripts/run-tests.sh # same as make test
```

Eclipse Temurin JDK 21/25 are installed under `/opt/temurin` by
`packaging/install-temurin.sh`; `make` prefers them. jdtls is installed by
`packaging/install-jdtls.sh` into `/opt/jdtls`. Gradle comes from the wrapper
cache or `GRADLE_HOME`; no network is needed once those are present.

## Essential integrations

- **Eclipse JDT LS (jdtls)** is a first-class requirement: implement a real
  LSP client in the Java engine (Content-Length framed JSON-RPC over stdio),
  feed it Gradle's classpath/source roots, and surface diagnostics,
  completion, hover, definition, references, formatting, code actions,
  rename and symbols in the editor. Discover jdtls from settings/PATH/common
  locations; keep its workspace data under `~/.cache/reichide/jdtls`.
- **OpenCode ACP** (`opencode acp`) is a first-class requirement: agent panel
  with sessions, streaming, permissions, diffs and context attach.
- **Gradle Tooling API** is the source of truth for project/build models,
  never shell-parsing `gradle` output for build semantics.

## History

- 0.1.0 — initial foundation: SemVer profile, C GTK4 shell/editor/tree/settings,
  Java engine IPC with Gradle discovery/sync/run, unit tests and smoke mode.
- 0.2.0 — Temurin JDK 21/25 policy, jdtls discovery/lifecycle/LSP engine
  (`lsp.*`), semantic highlighting, diagnostics, hover/definition/references/
  completion/format/rename in the editor, LSP bridge + UTF-16 position tests,
  real jdtls integration test.
- 0.3.0 — OpenCode ACP engine client (`agent.*`, async permissions, fs
  sandbox), GTK agent chat panel (streaming bubbles, tool/plan/permission
  cards, config popover, attach file, lazy lifecycle), fake-agent + real
  opencode tests.
- 0.4.0 — jdtls advanced language features: completion chooser/insertion,
  signature help, code actions, organize imports, document/workspace symbols,
  workspace edits to open editors and closed files, Java menu actions.
- 0.5.0 — core/search pattern + workspace search/replace with tests;
  in-editor Find & Replace popover and Go to Line; Makefile-driven version.
- 0.6.0 — sidebar Files/Search/Problems notebook; async project search and
  Replace All with confirmation and editor reload; jdtls problems panel.
- 0.7.0 — core/textedit line editing + editor actions (toggle comment,
  duplicate, move lines, selection indent/outdent) with shortcuts and tests.
- 0.8.0 — core/fuzzy scorer, reusable ui/quick_pick, async workspace Quick
  Open (Ctrl+P) and action Command Palette (Ctrl+Shift+P).
- 0.9.0 — cached multi-project Gradle task chooser with auto-sync on first
  Run Task, custom task entry, stale-sync workspace guard.
- 0.10.0 — jdk.discover RPC + async detected Gradle/JDK selectors in Settings
  with recommended-JDK marker, custom path sync, generation-guarded callbacks.
- 0.11.0 — persisted last Gradle task, Re-run chooser row, Run Last Task
  action/command (F9), no-op writes when unchanged.
- 0.12.0 — core/argv tokenizer, two-field Tasks/Gradle arguments run dialog,
  Run Task with Arguments action, persisted last_args and rerun of args,
  engine test passing --info to real Gradle.
- 0.13.0 — core/run_configs + atomic run-configs.ini, Run Configurations
  manager dialog, saved config fuzzy picker and menu/command actions.
- 0.14.0 — core/fileops + project tree right-click New File/Folder, Rename
  (updates open tabs/LSP URIs), Delete confirmation/closes tabs, Refresh
  preserving expanded branches; overlay-parented context popover.
- 0.15.0 — core/pty + libvterm terminal panel in bottom notebook, scrollback,
  resize, restart/exit status, focus-aware accelerator suppression.
- 0.16.0 — Eclipse-style workspace/project model: core/projects registry in
  `.reichide/projects.ini`, project import copy helper, startup/switch workspace
  launcher, New/Import Project wizards, sidebar active-project selector, active
  project targeting for tree/LSP/Gradle/terminal/search/problems/agent,
  portal-free file chooser replacing all GtkFileDialog uses, and
  `show_startup_launcher` setting.
- 0.17.0 — file chooser New Folder via right-click context menu / footer
  button (inline validated creation + rescan/selection); default workspace
  `~/reichide-workspace` created on demand with launcher default row,
  Workspace shortcut and default project/workspace starts.
- 0.18.0 — OpenCode session history/resume (paginated `session/list`,
  `session/load` transcript replay, Sessions fuzzy picker, generation-guarded
  async agent callbacks + session-filtered updates), selection-aware attach
  context (resource link + embedded selection resource + line-range header),
  shared permission/tool detail cards with bounded trimmed diffs and rawInput,
  tree refresh/dirty-tab warning on agent file writes.
- 0.18.1 — engine client exe-relative dev classpath discovery, classpath entry
  validation before spawn, pending callback failure on engine exit, and clean
  restart of the Java engine after an exit.
- 0.19.0 — Eclipse-style inline Java completion popup (auto `.`/identifier
  trigger, fuzzy filtering, keyboard/mouse accept, word-prefix edit adjustment,
  stale response guards), automatic 450 ms mouse-dwell hover popup, in-editor
  overlay popups that keep focus in the text view, ordered didChange flushing
  before dependent LSP requests, header-aware incremental builds.
- 0.20.0 — JDT snippet support and `core/snippet` expansion with type-aware
  parameter defaults (`println("")` caret in quotes, `max(0, 0)` selection,
  varargs omission), String-first overload ordering, smart typing pairs/wrap/
  skip/backspace/brace-Enter, and automatic signature-help overlay popup.
- 0.21.0 — snippet tabstop navigation (Tab/Shift+Tab through GtkTextMark
  placeholder stops to exit after `);`), with `RhSnippetStop[]`/`exit_pos`
  metadata from `core/snippet` and session cleanup on navigation/click/new
  completion.
- 0.21.1 — completion typing performance: local filtering while popup open (no
  per-keystroke LSP RPC), debounced identifier requests (180 ms) / fast dot
  (30 ms), 200-row cap and reduced GTK visibility/size-request churn.
