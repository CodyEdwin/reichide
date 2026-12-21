# ReichIDE

Native desktop Java IDE for ReichArch and Linux desktops: C/GTK 4 UI, a
headless Java engine for Gradle Tooling API / compiler / language-server /
OpenCode ACP integration, and zero heavyweight runtimes.

- **Workspaces & projects**: Eclipse-style workspace chooser on startup
  (Open/Reopen Workspace, New Project, Open Project), `.reichide/projects.ini`
  project registry, sidebar active-project selector, New Project wizard
  (Gradle Java Application/Library or plain Eclipse-style Java project with
  sample source), Import Project wizard (copy an existing project into the
  workspace), Open Project (linked external folder) and Open/Switch Workspace.
  Project tree, Quick Open, Search/Replace, Problems, Gradle sync/run, jdtls
  root, terminal cwd and agent workspace follow the active project; new/opened
  Gradle projects auto-sync. All file/folder pickers use a built-in portal-free
  chooser (no xdg-desktop-portal dependency) with a **Workspace** shortcut,
  **New Folder…** via right-click or footer button, and the default workspace
  `~/reichide-workspace` available from the workspace chooser and on demand.
- **Editing**: in-file Find & Replace (Ctrl+F / Ctrl+H) with regex and
  case toggles, match count and Replace All; Go to Line (Ctrl+G);
  project-wide Search/Replace in the sidebar (Ctrl+Shift+F) with clickable
  results and confirmation-guarded Replace All; Toggle Comment (Ctrl+/),
  Duplicate Line/Selection (Ctrl+D), Move Lines Up/Down (Alt+Up/Down), and
  Tab/Shift+Tab block indent/outdent for selections.
- **Problems panel**: jdtls diagnostics for open and unopened files, sorted by
  file/line, clickable to jump to the error, plus severity-colored messages.
- **Navigation**: Quick Open (Ctrl+P) scans the workspace asynchronously and
  fuzzy-ranks files by name/path with keyboard selection; Command Palette
  (Ctrl+Shift+P) fuzzy-searches and runs IDE actions across File/Edit/View/
  Gradle/Java/Help.
- **Editor**: tabs, line numbers, Java syntax highlighting plus jdtls
  semantic tokens, diagnostic squiggles, current-line and bracket highlight,
  auto-indent, undo/redo, atomic save, dirty tracking, workspace tree.
- **Project files**: right-click the tree for New File/Folder, Rename, Delete
  and Refresh. Creation/rename validate names inline; rename updates open tabs
  and LSP document URIs; delete confirms, closes affected tabs and never
  follows symlinks; refresh rescans atomically while keeping branches open.
- **Terminal**: bottom-panel Terminal tab (View → Toggle Terminal, Ctrl+`),
  lazily spawned interactive shell with PTY resize, libvterm color/attribute
  rendering (256/truecolor, bold/italic/underline/reverse, alt screen),
  scrollback, full key encoding, exit-status reporting and restart. Global
  accelerators yield while the terminal has focus so Ctrl+P/F/C reach the
  shell.
- **Java language intelligence**: Eclipse JDT LS via the engine LSP client —
  semantic highlighting, diagnostics, automatic inline member completion on
  `.` and identifiers plus manual Ctrl+Space (fuzzy filtered, Up/Down/Enter/Tab/
  Escape, click to accept), parameterized completion templates
  (`println(String x)` inserts `println("");` with caret between quotes,
  type-aware argument defaults, varargs, Tab/Shift+Tab between argument
  placeholders then out after the semicolon, String-first overload selection,
  postfix completions), smart typing (auto-closing `() [] {} "" ''`,
  selection wrapping, delimiter skip, pair backspace, indented brace Enter),
  automatic mouse-hover docs plus F1 hover, automatic parameter/signature hints
  on `(`/`,` plus Ctrl+Shift+Space, go to definition (F12), find references
  (Shift+F12), code actions (Ctrl+.), organize imports (Shift+Alt+O), document
  symbols (Ctrl+Shift+L), workspace symbols (Ctrl+T), format document
  (Alt+Shift+F), rename (F2), restart server; Java menu and status-bar
  indicator; fallback regex highlighting when jdtls is absent.
- **Settings**: all preferences persisted atomically in
  `~/.config/reichide/settings.ini` (General, Editor, Java, Gradle, Agent,
  Language Server pages). The Java page configures completion/word completion,
  signature hints, hover delay, inlay hints, code lens, folding, breadcrumbs,
  save actions (format/organize imports/trim/final newline/clean up), Eclipse
  formatter XML/profile, import order, Java compliance, project JDK,
  annotation processing and null analysis. The Gradle page asynchronously
  detects installed Gradle distributions and JDK/JRE runtimes into compact
  selectors (with recommended JDK marker) while still allowing custom
  typed/browsed paths.
- **Eclipse/JDT feature surface**: go to declaration/implementation/type
  definition, call/type hierarchy, peek definition/references, document
  highlights, selection range expansion, linked-editing highlights, matching
  bracket, breadcrumbs, Outline/Tasks/Tests sidebar panels, navigation
  history, Open Type/Resource, lazy completion resolve docs with commit
  characters/deprecated tags/label details/preselect, completion cancellation,
  constructor `new ` trigger, offline word completion, signature parameter
  docs and generic `<` trigger, diagnostic related info/tags/quick fixes from
  Problems, pull diagnostics, filtered Source/Refactor/Quick Assist actions,
  generic `workspace/executeCommand`, range/on-type formatting, format/
  organize-imports on save, local file history + Compare dialog, session
  restore of tabs/cursors, New Java Type/Package/JUnit/Source Folder wizards,
  JUnit discovery + run via Gradle, Java Build Path dialog, folding/inlay
  hints/code lenses, and a JDI JDWP debugger (breakpoints with conditions,
  step/resume/suspend, stack, locals, evaluate, threads) with a Debug bottom
  panel plus Run/Debug Java File (`main` detection), Ctrl+Click navigation,
  signature overload cycling, symbol kind queries (`type:`, `method:`),
  Search file-pattern filters, JAR/ZIP archive viewer, Markdown preview,
  Line Endings LF/CRLF conversion, Keyboard Shortcuts dialog, clickable
  console stack traces, toast notifications and jdtls failure recovery dialog,
  remote JDWP attach, JUnit failure XML browser with expected/actual diff and
  re-run failed tests, Test panel debug via Gradle `--debug-jvm`, lazy
  `codeAction/resolve`, hover range highlight, `workspace/executeClientCommand`
  handling, Alt+Click multi-cursor editing, refactoring undo snapshots for
  multi-file workspace edits with stale-version guards, live Problems/Tasks
  filtering, window-level popup overlays above all panels, reliable
  maximized startup/titlebar maximize-restore with resizable side panels,
  Surround With code templates, local/field/parameter completion suggestions,
  interactive diagnostic hover popovers with source/code and clickable
  Eclipse-style Quick Fix text links, JUnit test run/debug at cursor, project
  tree test runs, selectable Clean Up profiles with JDT `source.cleanUp` on
  save, snippet template variables, LSP progress/actionable notifications in
  the status bar, a filterable multi-location navigation chooser, and workspace
  search inside JAR/ZIP archives with entry previews, project-tree filtering,
  one-click plain-project conversion to Gradle, Javadoc location settings,
  `java.project.import` synchronization after LSP startup/Gradle sync, and
  saved Java run/debug configurations with environment variables, working
  directory, VM/program arguments, and re-run last launch, Eclipse formatter
  profile import (`.epf`/XML), changed-files + diff preview before applying
  refactor/source actions, resolved Gradle classpath/dependency/source
  attachment display in the Java Build Path, whole-word workspace search, and
  column multi-cursor editing (`Ctrl+Alt+↑/↓`, Alt+Click).
- **Engine**: newline-delimited JSON-RPC over stdio; Gradle installation
  discovery, Tooling API project sync and async task execution with streaming
  output/cancel. Tooling API jars are loaded in an isolated child class loader
  from the selected Gradle installation, so the engine starts without Gradle.
- **Gradle tasks**: Run Task… opens a fuzzy chooser over tasks discovered by
  the last sync (name/path/group/description, multi-project supported) with a
  custom task/arguments entry for arbitrary tasks and Gradle CLI arguments;
  the first Run Task auto-syncs the project when no task cache exists yet, and
  stale sync results after a workspace switch are ignored. **Run Task with
  Arguments…** opens a two-field form where Tasks (`build test`) and Gradle
  arguments (`--info --stacktrace -Pkey=value`, quotes supported without shell
  execution) are validated and passed to Gradle as tasks + `withArguments`.
  The last launched task and its arguments are persisted and shown as a Re-run
  row plus **Run Last Task (F9)** in the Gradle menu and command palette.
  Saved **Run Configurations** (named task/argument presets stored atomically
  in `~/.config/reichide/run-configs.ini`) can be created, edited and deleted
  in the Run Configurations manager and launched from a fuzzy picker via
  Gradle → Run Configuration… / Manage Run Configurations….
- **OpenCode agent (ACP)**: integrated right-hand chat panel talking to
  `opencode acp` through the engine's ACP client — lazy start, streaming
  messages/thoughts, tool-call and plan cards with bounded diff excerpts,
  permission prompts showing review details (diff/rawInput), model / effort /
  mode selectors, token usage, **Attach context** (active file link plus
  selected text embedded with its file/line-range header), **Sessions** picker
  to list and resume saved sessions with replayed transcripts, New Chat, Stop;
  agent file writes refresh the project tree and warn instead of overwriting
  dirty open tabs.
- **JDKs**: always Eclipse Temurin — JDK 21 (`/opt/temurin/jdk-21`) for the
  engine, Gradle and projects, JDK 25 (`/opt/temurin/jdk-25`) as the jdtls
  runtime.
- **Roadmap**: run configurations, terminal, debugger, further editor
  polish; see `INTENT.md`, `VERSIONING.md`, `docs/ARCHITECTURE.md`.

## Build, test, run

```sh
make                 # build build/reichide + build/reichide-engine.jar
make test            # all C + Java tests (must pass 100%)
make smoke           # launch the window and exit automatically (display needed)
make install         # install to /usr/local + desktop entry/icon (may need sudo/doas)
./build/reichide [folder] [file.java]
```

Requirements: GTK 4, json-glib, gio-unix, GLib (dev packages), Eclipse
Temurin JDK 21 and 25 (`packaging/install-temurin.sh`, installed under
`/opt/temurin`), jdtls (`packaging/install-jdtls.sh`, auto-discovered from
`/opt/jdtls` or Settings), `opencode` on `PATH` or configured in Settings,
and an installed Gradle distribution (for the Tooling API compile-time jar;
runtime uses the Gradle selected in Settings).

## Repository standards

Read `AGENTS.md` (quality bar, modularity, comments, packaging, testing),
`INTENT.md` (vision/milestones/budgets), `VERSIONING.md` (SemVer profile),
`CHANGELOG.md`, `LEDGER.md`, `docs/ARCHITECTURE.md`, `docs/DECISIONS.md`.
