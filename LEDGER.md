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

- **2026-12-15 — 0.4.2 chat transcript scroll fix.** User reported being
  unable to scroll the OpenCode chat log. Root cause: `agent_panel` scheduled
  `transcript_scroll_bottom()` on every streaming chunk (20 ms debounce),
  overriding wheel/touch scrolling while an agent turn was active. Added
  auto-scroll state driven by vadjustment value changes (ignoring our own
  programmatic scrolls): scrolling away disables auto-follow, scrolling back
  to within 24 px re-enables it; new user message/clear resets auto-follow.
  Verified with a fake streaming ACP agent emitting 80 lines: wheel up during
  streaming stayed at rows 1–19 after all 80 arrived; idle wheel up/down scrolls
  normally. `make test` passes 19 C + 19 Java tests.

- **2026-12-15 — 0.5.0 Find & Replace, Go to Line, core search.** Added
  `core/search` (RhTextPattern literal/regex with $1/${1}/\1 expansion,
  forward/prev/count/replace, workspace search/replace respecting ignored dirs,
  symlinks, binary/size caps, atomic writes and changed-path stats) and
  `test_search` (5 tests). Added editor select-range/line-count/selection-text
  APIs and `ui/find_replace` popover (Ctrl+F/Ctrl+H, toggles, live count,
  Replace/Replace All, Escape/Ctrl+H/Ctrl+F handling) wired to Edit menu and
  Go to Line dialog (Ctrl+G). Fixed RH_VERSION to come from Makefile VERSION
  (reports 0.5.0). Live-verified on Wayland: Ctrl+F popover count/selection,
  Ctrl+H reveal, Replace All changed both matches with single edit, Go to Line
  moved to line 8. `make test` passes (24 C + 19 Java tests).

- **2026-12-15 — 0.6.0 sidebar Search/Problems.** Added `ui/search_panel`
  (GTask worker, result list, Replace All confirmation/dirty guard, changed
  path callback reloading clean editors) and `ui/problems_panel` (per-URI
  LSP diagnostics, sorted clickable rows, summary/severity CSS), refactored
  the sidebar into a compact Files/Search/Problems notebook, extended
  `lsp_bridge` with a diagnostics callback for all URIs and clear-on-exit,
  moved Format Document to Alt+Shift+F and bound Find in Files to
  Ctrl+Shift+F, updated docs. Live-verified: search results, result jump,
  Replace All confirmation rewrote App.java (TOTAL) and reloaded the open
  editor + Output summary, Problems listed Error.java errors and row click
  moved cursor to line 5 col 16. Fixed GTask result casting bug found live.
  `make test` passes 24 C + 19 Java tests; smoke clean; version 0.6.0.

- **2026-12-15 — 0.7.0 editor line actions.** Added `core/textedit.h/.c` +
  `test_textedit` (UTF-8 codepoint comment toggle/duplicate/move/indent,
  mixed-selection fix caught by tests), editor APIs `rh_editor_toggle_comment`,
  `rh_editor_duplicate`, `rh_editor_move_lines`, `rh_editor_indent_lines`
  wired to Edit menu and Ctrl+/ Ctrl+D Alt+Up/Alt+Down; Tab/Shift+Tab now
  indent/outdent multiline selections. Live-verified on Wayland: comment and
  uncomment line 9, Ctrl+D duplicate, Alt+Up/Down swap, multiline Tab then
  Shift+Tab restored disk after Ctrl+S, jdtls diagnostics live-updated.
  `make test` passes 28 C + 19 Java tests; smoke clean; version 0.7.0.

- **2026-12-15 — 0.8.0 Quick Open and Command Palette.** Added `core/fuzzy`
  + `test_fuzzy` (Unicode case-insensitive subsequence DP with consecutive,
  boundary, camelCase, basename, gap/length and prefix/exact-stem scoring),
  reusable `ui/quick_pick` modal picker (fuzzy filtering, title/detail rows,
  Up/Down/PageUp/PageDown selection with scroll-into-view, Enter activate,
  Escape close, status footer, self-freeing with destroy callback), async
  `ui/quick_open` (GTask workspace file index, hidden/ignored/symlink/binary
  filtering, 20k cap, basename+dir display, opens full path), and Command
  Palette table over 34 app actions. Wired File → Quick Open (Ctrl+P), View →
  Command Palette (Ctrl+Shift+P). Live-verified under Wayland: Quick Open
  listed App.java/build.gradle/settings.gradle, `gradle` filtered to two
  matches, Down selected settings.gradle, Enter opened it; palette filtered
  commands to Open Settings… and launched settings, and Show Problems switched
  the sidebar page. `make test` passes 32 C + 19 Java tests; smoke clean;
  version 0.8.0.

- **2026-12-15 — 0.9.0 Gradle task chooser.** Added recursive task parsing
  from `gradle.sync` project/children JSON into app-owned `RhGradleTask`
  array (path/name/description/group) with cleanup on workspace switch and
  app free; changed Run Task… to a fuzzy quick-pick chooser over cached tasks
  plus a Custom task… row reopening the manual entry dialog; Run Task now
  auto-syncs when cache is empty and presents the chooser after success;
  added in-flight sync workspace tracking to ignore stale results and count
  all project tasks in sync completion output. Live-verified under Wayland:
  fresh workspace → command palette Run Task auto-synced, chooser listed 31
  tasks + Custom task, fuzzy `hello` selected `:hello`, Enter ran Gradle and
  Output finished successfully. `make test` passes 32 C + 19 Java tests;
  smoke clean; version 0.9.0.

- **2026-12-15 — 0.10.0 Settings Gradle/JDK selectors.** Added
  `jdk.JdkService` + `jdk.discover` RPC (JSON JDK list, recommended compiler
  and language-server runtime) with Java `jdk service` test; extended
  settings_dialog with detected Gradle/JDK dropdowns, custom-path model sync,
  discovery status line, closed callback + handler lifetime. Wired app
  discovery requests (`gradle.discover`/`jdk.discover`) with generation guard
  and sequential response handling after `ensure_engine`. Live-verified under
  Wayland: Settings detected 2 Gradle installations and 4 JDK runtimes;
  selecting Gradle 9.7.1 and Temurin 21 filled paths; Apply persisted,
  reopen restored selections, Auto cleared `settings.ini`. Fixed live window
  expansion by shortening dropdown labels to version/source/vendor instead of
  full paths. `make test` passes 32 C + 20 Java tests; smoke clean; version
  0.10.0.

- **2026-12-15 — 0.11.0 persisted Gradle rerun.** Added
  `gradle.last_task` setting (default, clone/free/load/save, roundtrip test),
  recorded in `start_gradle_task` with atomic settings save only on change;
  added Re-run: <task> `@last` row to the task picker, Gradle menu and command
  palette **Run Last Task** action with F9 accelerator, and explicit output
  hint when no prior task exists. Live-verified under Wayland: F9 without
  history printed hint; running :hello wrote `last_task=:hello`; chooser showed
  33 items with Re-run first; restart + F9 reran :hello and build finished
  successfully. `make test` passes 32 C + 20 Java tests; smoke clean; version
  0.11.0.

- **2026-12-15 — 0.12.0 Gradle run arguments.** Added `core/argv.h/.c` +
  `test_argv` (shell-like tokenizer with quote/escape and error tests),
  `settings.gradle.last_args` plus roundtrip assertions, refactored custom
  Gradle task dialog into validated Tasks + Gradle arguments fields with
  `rh-dialog-error` CSS, added **Run Task with Arguments…** menu/command
  action, extended `start_gradle_task` to tokenize tasks and args separately
  and send `args` array to `gradle.run`, persisted both last_task and
  last_args for Re-run row/F9. Extended Java `testGradleSyncAndRun` to pass
  `--info` and assert verbose output. Live-verified under Wayland: two-field
  dialog filled `hello` + `--info --offline`, Gradle emitted verbose --info
  lines and finished successfully; empty Tasks showed inline validation
  without closing; settings stored both fields. `make test` passes 35 C +
  20 Java tests; smoke clean; version 0.12.0.

- **2026-12-15 — 0.13.0 Saved Gradle run configurations.** Added
  `core/run_configs.h/.c` + `test_run_configs` (name/tasks/args CRUD,
  case-insensitive duplicate/empty validation, atomic GKeyFile INI
  load/save, malformed-file handling, clone, default path),
  `ui/run_configs_dialog` modal manager (list + Name/Tasks/Gradle arguments
  form, New/Save/Delete, inline status/error, Apply/Cancel draft), app load/
  save hooks, **Run Configuration…** fuzzy picker plus **Manage Run
  Configurations…** actions/menu/command palette entries, and execution via
  shared start_gradle_task. Live-verified under Wayland: created “Say Hello”
  (`hello`, `--info --offline`), saved to run-configs.ini, ran from picker
  with verbose `--info` output and successful finish. `make test` passes
  38 C + 20 Java tests; smoke clean; version 0.13.0.

- **2026-12-15 — 0.14.0 Project tree file management.** Added
  `core/fileops.h/.c` + `test_fileops` (name validation, lexical containment,
  create file/dir, no-overwrite rename, symlink-safe recursive delete),
  project_tree callbacks/right-click overlay context menu (New File/Folder,
  Rename, Delete, Refresh) and preserve-root/expand APIs, app name prompt and
  delete confirmation dialogs, open-tab/LSP path repathing on rename,
  tab-close and Output notice on delete, safe tree refresh. Fixed live GTK
  popover/ListBox parenting refresh loop by wrapping list in GtkOverlay.
  Live-verified under Wayland: created Notes.txt (auto-opened), created
  src/components and expanded parent, renamed open Notes.txt to Renamed.txt
  (tab title/path updated), deleted Renamed.txt after confirmation (tab
  closed, tree updated, Output notice). `make test` passes 39 C + 20 Java
  tests; smoke clean; version 0.14.0.

- **2026-12-16 — 0.15.0 Embedded terminal.** Added `core/pty.h/.c` +
  `test_pty` (forkpty spawn, non-blocking read/write, resize, exit polling),
  `ui/terminal_panel.h/.c` (lazy shell, libvterm screen/scrollback/alt screen,
  custom Cairo/Pango widget, key encoding incl Ctrl/Alt/function keys, wheel
  scrollback, resize propagation, status + Restart, focus callbacks), bottom
  Output/Terminal notebook integration, View menu/command palette Toggle
  Terminal with Ctrl+grave, and app accelerator suppression while terminal
  focused. Fixed live issues: double-width cell metric, scroll direction,
  and Ctrl+P stealing by Quick Open. Live-verified under Wayland: colored
  bash prompt, echo, Ctrl+C interrupt, Ctrl+P history without Quick Open,
  `stty size`, `seq 1 40` scrollback, Restart, exit status report.
  `make test` passes 44 C + 20 Java tests; smoke clean; version 0.15.0.

- **2026-12-16 — 0.16.0 Workspaces, projects and portal-free chooser.** Added
  `core/projects` (workspace registry `.reichide/projects.ini`, atomic
  load/save, relative/absolute paths, active project, discovery of Gradle/
  Eclipse/Maven child projects and root-as-project) with `test_projects`;
  `rh_project_import` symlink-safe recursive copy helper with
  `test_project` import tests (binary/executable/symlink copy, overwrite/
  self-nesting/invalid source errors). Added `ui/file_chooser` (modal
  folder/open/save chooser with navigation, path entry, Home/Projects/Root,
  hidden toggle, overwrite Replace confirmation) and replaced every
  `GtkFileDialog` in app/settings. Added `ui/workspace_launcher`,
  `ui/new_project_dialog`, `ui/import_project_dialog`, `ui/project_selector`;
  `general.show_startup_launcher` setting (default true, Settings General
  checkbox) + tests. Wired app: startup workspace chooser/restore, sidebar
  project selector, active project context for tree/LSP/Gradle/terminal/
  search/problems/Quick Open/agent, auto-sync new/open/import Gradle projects,
  open sample file after New Project, registry path containment; Gradle sync
  requests now carry per-request project contexts/stale guards. Live-verified
  under Wayland with isolated config: launcher; New Project DemoApp created
  with sample Main.java auto-opened, Gradle 9.7.1 sync 36 tasks, jdtls ready;
  custom Open File and Save As (incl. Replace prompt); Import Project copied
  and auto-synced 30 tasks; Open Project linked external folder and synced;
  project selector switched active project/tree/status; Open Workspace opened
  a root Gradle project (registry `.reichide` hidden); Settings General showed
  startup checkbox and Gradle Browse opened the custom chooser; startup with
  `show_startup_launcher=false` restored the last workspace and active project.
  Final QA: project-selector switching no longer rebuilds the dropdown model during selection (fixes a g_object_notify critical); root-project registry stores '.' relative; Settings Apply persisted show_startup_launcher=true. `make test` passes 53 C + 20 Java tests (73 total); `make smoke` clean; version 0.16.0.

- **2026-12-16 — 0.17.0 File chooser New Folder + default `~/reichide-workspace`.**
  Added `rh_default_workspace_dir` / `rh_ensure_default_workspace_dir` to
  `core/util` (and tests), replaced the old `~/projects` fallback across
  settings/file chooser/new-project/import/launcher: workspace chooser now has
  an **Open Default Workspace** row showing `~/reichide-workspace` and creates
  it on demand; Open Workspace defaults there; file chooser has a
  **Workspace** shortcut, Home/Workspace/Root buttons and starts in the default
  workspace when no initial folder exists; New Project/Import defaults use it.
  `ui/file_chooser` gained a right-click popover over the list plus a footer
  **New Folder…** button opening an inline name prompt; validation uses
  `rh_fileops_validate_name`/`rh_fileops_create_dir`, errors display inline,
  success rescans and selects the new folder, Escape dismisses prompt/menu
  before closing. Live-verified under Wayland (isolated HOME): launcher shows
  `~/reichide-workspace`, Open Workspace opens at it, right-click New Folder
  rejects `bad/name`, creates `Playground`, selects it and opens it as a
  workspace; Open Default Workspace creates and opens the default folder.
  `make test` passes 53 C + 20 Java tests (73 total); smoke clean; version 0.17.0.

- **2026-12-16 — 0.18.0 OpenCode sessions/resume, selection context, richer review cards.**
  Extended `AcpService` with `listSessions` (ACP `session/list`, bounded cursor
  merge with dedupe) and `loadSession` (ACP `session/load`, CAS prompt-busy
  guard, config-option refresh, replay updates forwarded as `agent.update`)
  and `EngineMain` dispatch; `agent.prompt` context entries with `text` now
  emit embedded ACP `resource` blocks (optional `mime_type`) while link-only
  entries emit `resource_link`. Agent panel adds a **Sessions** button and
  history-replay mode that renders replayed `user_message_chunk` bubbles,
  sets session titles, and shares one bounded detail builder (locations,
  content, trimmed `oldText`/`newText` diff excerpts, `rawInput`) between tool
  cards and permission cards. App adds idempotent quick-pick session list/
  resume, generation-tagged async callbacks + session-id update filtering,
  selection-aware context attach (file resource link + embedded selection +
  project-relative line-range header), project tree refresh and dirty-tab
  warning on `agent.file.written`, and clean-tab reload. Engine fake ACP tests
  cover pagination, replay, failure propagation and embedded context; real
  opencode handshake still passes. Live-verified under Wayland (isolated
  config/HOME, deterministic ACP agent): lines 4-5 selection produced header +
  resource_link + embedded resource, permission card reviewed diff/rawInput,
  file writes created/refreshed tree entries, dirty tab warned without reload,
  and Sessions resumed `Fix greeting bug` with title and replayed messages.
  `make test` passes 53 C + 20 Java tests (73 total); smoke clean; version 0.18.0.

- **2026-12-16 — 0.18.1 Fix engine startup from arbitrary CWD + restart after exit.**
  Diagnosed live "Agent start failed: engine unavailable" / Output "Engine
  process exited" + "Cannot start engine: Engine already started": launching
  build/reichide from CWD `/home/reich/projects` made
  `rh_engine_default_classpath()` miss the dev build tree and fall back to
  missing `/usr/local/lib/reichide` jars, so Java exited immediately; the C
  client then kept the stale exited GSubprocess and refused all restarts.
  `engine.c` now discovers the dev classpath relative to
  `/proc/self/exe` (plus CWD/installed fallbacks), validates each classpath
  entry before spawn, fails pending callbacks when the child exits, and
  clears stale process/channel state in `rh_engine_start` for clean restart.
  Extended `test_engine_client` with exe-relative discovery from `/tmp` with
  env unset and a fake dying Java then restart+ping test. Live-verified
  `build/reichide` launched from `/tmp` with no classpath env: Engine ready
  and agent Sessions started/list completed. `make test` passes 55 C + 20 Java
  tests (75 total); smoke clean; version 0.18.1.

- **2026-12-16 — 0.18.1 build dependency + live restart verification.**
  Added `Makefile` as an object-file prerequisite so version-only bumps
  recompile C objects with the new `RH_VERSION`. Restarted the live user
  ReichIDE with the fixed build from the original CWD `/home/reich/projects`
  (no classpath env): reopened default workspace `Java Game`, Engine ready,
  clicking Sessions started real `opencode acp` and listed the existing
  session. `make test` passes 55 C + 20 Java tests (75 total); smoke clean;
  version 0.18.1.

- **2026-12-16 — 0.19.0 Eclipse-style inline completion + mouse hover.**
  Added automatic inline LSP completion popup in `ui/editor` + `ui/app`:
  editor root is now a `GtkOverlay` hosting completion/hover panels so
  keyboard focus stays in `GtkTextView`; typing `.`/identifier characters
  schedules `textDocument/completion` (trigger kind 2 for `.`, 3 while open),
  popup filters rows via `core/fuzzy`, Up/Down/PageUp/PageDown/Enter/Tab/Esc
  and row clicks work, `Ctrl+Space` reuses inline popup, stale responses/tabs
  are ignored, and `rh_lsp_bridge_apply_completion` extends/shrinks textEdit
  range over the current word prefix. Added mouse dwell hover (`GtkEventControllerMotion`
  450 ms) in editor -> `rh_lsp_bridge_hover_at`, in-editor bounded hover panel
  positioned at offset; hover hides on leave/whitespace/click/edit/key and F1
  still uses cursor offset. `lsp_bridge` now flushes debounced didChange
  immediately and queues dependent requests behind its response (`DeferredRequest`
  queue per doc), fixing stale completions while the 220 ms debounce was pending;
  applies to hover/completion/format/code actions/doc symbols/position requests.
  Theme CSS for completion rows; Makefile object dependencies include headers.
  Live-verified real jdtls (isolated Wayland/X11 app): `System.` showed members
  (class/err/in/out/...), typing `o` filtered/selected `out`, Enter accepted to
  `System.out` without duplication, hovering `out` after ready showed
  `PrintStream out` docs, manual Ctrl+Space worked, focus stayed in editor.
  `make test` passes 55 C + 20 Java tests (75 total); smoke clean; version 0.19.0.

- **2026-12-16 — 0.20.0 Eclipse parameterized completion templates + smart typing.**
  Added `core/snippet` (snippet parser with placeholders/choices/escapes/varargs
  omission and UTF-8-safe selection; Java default-literal generator and
  completion-label parameter-type parser) with `test_snippet` (4 tests).
  LspService now advertises `snippetSupport=true` and enables postfix/overwrite/
  smart-semicolon settings. `lsp_bridge_apply_completion` expands snippet
  `textEdit.newText`, maps placeholders to type-aware defaults (`String`->`""`
  caret inside quotes, `char`->`''`, booleans/numbers/arrays/refs), preserves
  additionalTextEdits offset math and applies selection/caret after edits.
  Completion overload groups reorder String-first signatures first in app.
  Editor smart typing added pair insert (`() [] {} "" ''`), selection wrapping,
  closing-delimiter skip, pair-aware Backspace and indented brace Enter.
  Added dedicated overlay signature popup with auto signature-help request after
  `(`/`,` and Ctrl+Shift+Space fallback. Live-verified real jdtls under X11:
  `System.out.printl` popup selected `println(String x)`; accepting inserted
  `println("");` with caret between quotes; typed `hello` + saved produced
  `System.out.println("hello");`; smart typing produced `("x")` from `(` + `"x"`
  + skip-over; tests `make test` passes 59 C + 20 Java (79 total); smoke clean;
  version 0.20.0.

- **2026-12-16 — 0.21.0 Snippet tabstop navigation.**
  Extended `core/snippet` with `RhSnippetStop` arrays and `exit_pos`; parser
  now records all unique positive tabstops sorted by index plus `$0`/end exit
  (quotes collapse caret; final extra-prefix behavior unchanged). Added
  `rh_editor_begin_snippet`/`rh_editor_end_snippet` using GtkTextMarks for each
  stop range and an exit mark; Tab/Shift+Tab cycle stops and exit, Escape/
  click/navigation/new snippet end the session; marks track edits after
  insertion. `lsp_bridge_apply_completion` converts relative snippet stops to
  absolute offsets using the additionalTextEdits delta and begins the editor
  session; non-snippet completions end stale sessions. Live-verified real jdtls
  (isolated X11): `System.out.prin` → typing `t`, `l` selected
  `println(String)`; Enter inserted `println("");` caret between quotes;
  typed `hello`, Tab moved after `;`, Enter opened new indented line, typed
  `//done`, saved file contained `System.out.println("hello");` and
  `//done` on the next line. `make test` passes 59 C + 20 Java (79 total);
  smoke clean; version 0.21.0.

- **2026-12-16 — 0.21.1 Faster typing/completion list.**
  Reduced UI/LSP work while typing: completion requests are no longer sent per
  identifier key when the popup is already open (local fuzzy filtering handles
  it; new request only on `.` after 30 ms or when closed + identifier pause
  180 ms, and timeout re-checks visibility); completion rows capped at 200;
  editor only calls `gtk_widget_set_visible` when state changes, caches popup
  width/height so `gtk_widget_set_size_request` is skipped when unchanged, and
  `mark-set` only repositions the filtered popup instead of re-filtering.
  `make test` passes 59 C + 20 Java (79 total); smoke clean; version 0.21.1.

- **2026-12-16 — 0.22.0 Eclipse features integration.** Added pure core modules
  `markdown`, `word_completion`, `javasource`, `javagen`, `tasks`, `cleanup`,
  `diff`, `session`, `history` with 8 new C test binaries; expanded
  `core/settings` with Java assistance/save actions/formatter/JDK/null-analysis
  fields and Settings dialog Java page. LSP bridge/engine gained cancelable
  requests (`$/cancelRequest` + `lsp.cancelRequest`), generic notify,
  richer client capabilities, restart/refresh/capabilities handling, completion
  resolve/cancel/commit/tags/label-details/preselect, signature docs,
  document highlight/linked editing/selection range, folding ranges, inlay
  hints, code lens resolve+click, diagnostics pull, call/type hierarchy,
  peek, on-type/range formatting, format/organize on save, diagnostic-targeted
  code actions, file-operation notifications, settings forwarding. Editor now
  has markdown hover with action buttons, breadcrumbs, fold gutter/tag-based
  folding, overlay inlay hints/code lenses, diagnostic tags and marker rail,
  breakpoint dots, smart Javadoc/block-comment Enter. App added sidebar
  Outline/Tasks/Tests panels, Issues quick fix actions, context menu, new
  navigation/code action/fold/history/compare/zoom actions and shortcuts,
  Open Type/Resource, session save/restore, local history + Compare dialog,
  Java wizards, Build Path dialog, Java Run/Debug and Debug bottom panel.
  Engine added JDI `DebugService` (`debug.*`) tested with a real compiled
  debuggee: conditional breakpoint hit, locals/evaluate, step over and
  termination. `make test` passes 101 C + 22 Java tests (123 total); smoke
  clean under Wayland env.

- **2026-12-16 — 0.23.0 follow-up integration.** Added `core/keymap` +
  Keyboard Shortcuts dialog (accelerators now driven by persisted keymap),
  `core/zip` + JAR/ZIP viewer with filter/text/hex preview, symbol query-kind
  filtering (`rh_symbol_query_parse`/`rh_symbol_kind_matches`), search file
  pattern globs for search/replace, selection-range code actions, signature
  overload cycling (PageUp/PageDown), Ctrl+Click definition, on-type newline
  formatting, line-ending conversion actions, Markdown preview dialog,
  clickable output stack traces, toast notifications, jdtls error dialog with
  Restart/Settings, Java/build/test status labels, Output Clear/Copy toolbar,
  and Eclipse `.settings/org.eclipse.jdt.core.prefs` generation for plain
  projects. `make test` passes 105 C + 22 Java tests (127 total); smoke clean.

- **2026-12-16 — 0.24.0 debugging/testing/editor wave.** Added JDI
  `debug.attach` with real JDWP target integration test and Attach Debugger
  dialog; `core/junit_results` XML parser with tests and Test Failures dialog
  (expected/actual diff + Re-run Failed Tests); Test panel Debug via Gradle
  `--debug-jvm` auto-attach; engine `workspace/executeClientCommand` event
  handling; `codeAction/resolve` + isPreferred/disabled UI; hover range
  highlight; `core/multicursor` pure edit planner + Alt+Click multi-cursor
  editing in the editor. `make test` passes 109 C + 23 Java tests (132 total);
  smoke clean.

- **2026-12-16 — 0.24.1 status bar visibility fix.** Screenshot review showed
  the bottom status bar drawing its background but no label text (appearing
  as a blank black strip at the bottom of the window). Root cause: `.rh-status`
  set `color` on the box, but GTK4 labels need an explicit styled color; added
  `.rh-status label { color: dim }` in `theme.c`. Live Wayland screenshot
  confirmed workspace path, cursor/encoding/build/Java/tests/Java server/engine
  statuses render above the desktop dock. `make test` passes 109 C + 23 Java
  (132 total); smoke clean.

- **2026-12-16 — 0.25.0 workspace edit undo/version checks and panel filters.**
  Bridge now notifies app before/after workspace edits; app snapshots all
  affected open editors/closed files and exposes Undo Last Refactoring
  (restores editors/files and notifies LSP), with documentChanges version
  mismatch rejection. Added live filter entries to Problems and Tasks panels.
  `make test` passes 109 C + 23 Java tests (132 total); smoke clean.

- **2026-12-16 — 0.25.1 popup overlay host, window maximize sync and panel layout.**
  Editor completion/signature/hover popups parented to the window overlay host
  so they draw above the bottom and agent panels; completion doc wraps and popup
  measurement/clamping fixed. Maximize is deferred until after map so titlebar
  maximize/restore works with the wlroots compositor; sidebar tabs compact to
  fit 270 px, Agent pane pinned from the right (~360 px), debug panel min width
  reduced. Verified via live screenshots and IPC geometry (maximize/restore).
  `make test` passes 109 C + 23 Java tests (132 total); smoke clean.

- **2026-12-16 — 0.26.0 Surround With, variable suggestions, diagnostic hover.**
  Added `core/templates` (10 surround templates with indentation + snippet
  placeholders) wired to Java menu / command palette / context menu quick
  picker; extended `core/javasource` with `rh_java_variables()` scoped
  parameter/local/field discovery merged into word and LSP completion; added
  diagnostic hover popup with source/code/related info and Quick Fix button
  backed by an app diagnostic cache. `make test` passes 91 C + 23 Java = 114
  test cases (0 failed; C suite count corrected from earlier mislabeled notes);
  smoke clean. Live-verified picker filtering/apply on Main.java and error hover
  → Quick Fix → Code Actions dialog.

- **2026-12-16 — 0.26.1 clickable Quick Fix link + hover popup interaction.**
  Replaced hover action buttons with Pango hyperlink label (Quick Fix… /
  Go to Definition / Open Declaration); link activation calls hover_action_cb.
  Added hover hide timeout that is cancelled on popup enter/motion so pointer
  can travel from squiggle to link and click; editor leave schedules hide rather
  than instant dismissal. Fixed repeated-show placement drift by zeroing popup
  margins before gtk_widget_measure (margins are included in GTK4 measurement).
  `make test` 91 C + 23 Java = 114 tests, 0 failed; smoke clean; live-verified
  hover → move to link → click opens Code Actions dialog.

- **2026-12-16 — 0.27.0 Run/Debug JUnit at cursor, project-tree Run Tests, Clean Up profiles.**
  Added `rh_java_test_method_at` (javasource) with tests; Run menu/context
  menu/command palette Run/Debug JUnit Test at Cursor; project tree Run Tests
  for Java file/package folder/project root using Gradle `test --tests` filters;
  core/cleanup named profiles + `rh_cleanup_apply_profile` wired to Settings
  dropdown, Clean Up action, and Clean Up on Save. `make test` passes 93 C + 23
  Java = 116 test cases (0 failed); smoke clean.

- **2026-12-16 — 0.28.0 LSP progress/actionable notifications + multi-location chooser.**
  Added progress/actionable callbacks to RhLspBridge parsing `$/progress`
  values and `language/actionableNotification`; app tracks concurrent progress
  tokens in `lsp_progress` and renders a hidden-when-idle status-bar label with
  title/message/percentage and tooltip, clearing on ready/stop; actionable
  messages toast. Replaced first-location-only navigation with a filterable
  Locations chooser dialog for multi-result references/hierarchy requests.
  `make test` 93 C + 23 Java = 116 tests, 0 failed; smoke clean.

- **2026-12-16 — 0.29.0 snippet variables + JDT LS source.cleanUp on save.**
  Added RhSnippetContext/rh_snippet_expand_ex with date/time/user/filename/
  directory/filepath/workspace/enclosing-type variables and nested placeholder
  support; lsp_bridge builds context from editor path/workspace/enclosing Java
  type. Added rh_lsp_bridge_cleanup (source.cleanUp codeAction) and wired save
  pipeline stage 3 after format/organize imports. `make test` passes 94 C + 23
  Java = 117 test cases (0 failed); smoke clean.

- **2026-12-16 — 0.30.0 Search in JAR/ZIP archives + Quick Assist kinds.**
  Added include_archives/RhSearchMatch.entry to core/search (zip member
  scanning, previews, entry glob filtering; replace skips archives), Search
  panel JARs toggle, archive!/entry result opening into JAR viewer preview
  scrolled to line; filtered code actions accept comma-separated only kinds and
  Quick Assist requests quickfix+quickassist. `make test` passes 95 C + 23 Java
  = 118 test cases (0 failed); smoke clean.

- **2026-12-16 — 0.31.0 project filter, Gradle conversion, Javadoc setting, project import.**
  Added project tree live path filter entry + rh_project_tree_set_filter;
  core/project rh_project_convert_to_gradle with tests + tree/File action and
  sync trigger; settings javadoc_location persisted/UI/Build Path display;
  lsp_bridge import_projects command on ServiceReady and Gradle sync. `make
  test` passes 96 C + 23 Java = 119 test cases (0 failed); smoke clean.

- **2026-12-20 — 0.32.0 Java run configurations, debugger env/workdir, run-config lifetime fix.**
  Added core/java_runs (INI persistence, env validation, tests), Java Run
  Configurations dialog, Run/Debug Java Configuration pickers, Manage dialog
  and Run Last Launch. Engine DebugService now spawns java with JDWP and
  attaches, honoring working_dir/env/args with delayed resume; new engine test
  covers env/workdir/args. Fixed settings open/close freeing RhRunConfigs and
  free run configs with app. `make test` passes 100 C + 24 Java = 124 cases
  (0 failed); smoke clean.

- **2026-12-20 — 0.33.0 Eclipse formatter profile import + refactoring preview dialog.**
  Added core/formatter_profile (EPF/prefs→JDT XML, XML validation/name
  extraction, atomic import) and Java → Import Eclipse Formatter Profile…
  action restarting jdtls with the new settings. Added core/textpatch (UTF-16
  LSP patch application with overlap validation) + lsp_bridge preview API +
  refactor_preview dialog invoked for refactor/source code actions with Apply
  Changes/Cancel. Tests: test_formatter_profile, test_textpatch. `make test`
  passes 105 C + 24 Java = 129 cases (0 failed); smoke clean.

- **2026-12-20 — 0.34.0 Gradle Eclipse classpath model in Build Path + whole-word search.**
  Engine ToolingGradleBackend sync adds project.eclipse from EclipseProject
  (source dirs/output/includes/excludes, libraries with resolved modules,
  source/javadoc attachments, access rules, containers, project deps,
  natures, Java settings); test extended with java plugin + libs/extra.jar.
  App stores last project_model and Build Path renders resolved classpath.
  core/search gained whole_word + rh_text_pattern_new_ex + Search panel Word
  toggle. `make test` passes 106 C + 24 Java = 130 cases (0 failed); smoke
  clean. (Also fixed Code-tab Android IME typing duplication in ReichArch
  0.0.108: capture-phase composition/input handling in terminal asset.)

- **2026-12-20 — 0.35.0 column multi-cursor + checklist audit.**
  Editor gained add cursor above/below/clear APIs, Edit menu + palette
  actions, and Ctrl+Alt+Up/Down default keybindings; checklist audited for
  on-type formatting, compliance, multi-JDK runtimes and wizard notes. `make
  test` passes 106 C + 24 Java = 130 cases (0 failed); smoke clean.
