# Decisions (ADR log)

## ADR-001: C/GTK4 UI + Java headless engine (2026-12-15)

**Decision:** Implement the IDE UI/core in C with GTK4/GLib/Cairo/Pango, keep a
headless Java engine only where the JVM is mandatory (Gradle Tooling API,
jdtls/ACP process management and later compiler APIs), and use Python only for
developer/test scripts.

**Why:** Reuses the already-installed GTK4 and JDK/Gradle (no Rust toolchain,
no Electron/Node, no JavaFX), keeps UI memory/startup low and native on
Wayland/X11, while Gradle's Tooling API and the Java ecosystem stay available
in one small engine process. opencode and jdtls are external binaries reused at
runtime, never bundled.

**Consequences:** Engine is a child process with a line-JSON JSON-RPC protocol;
C UI uses GIOChannel watch (no threads); Tooling API jars are isolated via a
child-first class loader so the engine still starts without Gradle.

## ADR-002: Gson vendored for JSON-RPC (2026-12-15)

**Decision:** Vendor gson-2.10.jar (~286 KB, Apache-2.0) in `engine/lib/`.

**Why:** JSON parsing/serialisation is security-sensitive and pervasive
(protocol, Gradle events, LSP, ACP); a well-tested library is lower risk than a
hand-written parser and small enough to fit the space budget.

## ADR-003: jdtls as the Java language server (2026-12-15)

**Decision:** Use Eclipse JDT LS (`jdtls`) as the Java language server,
discovered from settings or auto-discovery; never bundle it.

**Why:** It provides Eclipse-grade semantic highlighting, diagnostics,
completion, hover, navigation, references, formatting, code actions, symbols
and rename, and is the same engine behind VS Code/Eclipse Java tooling.
Indexes live under `~/.cache/reichide/jdtls`. Fallback regex highlighting
remains for when jdtls is unavailable.

## ADR-004: SemVer profile (2026-12-15)

Adopted `VERSIONING.md` shared across ReichArch projects: PATCH for fixes,
MINOR for new capabilities/milestones, MAJOR for breaking changes/1.0.

## ADR-005: Separate JVM for jdtls and project/Gradle (2026-12-15)

**Decision:** `JdkDiscovery` classifies runtimes as full JDK (javac) or JRE.
jdtls 1.64 runs on the newest installed runtime (JDK 25) because Eclipse
4.42 requires it, while `JAVA_HOME`, `PATH` and `java.configuration.runtimes`
for Buildship/Gradle projects use the best full compiler JDK compatible with
Gradle (JDK 21, preferring Eclipse Temurin). Runtime names are deduplicated
per major and the chosen project JDK is marked `default`.

**Why:** A newer JRE-only system runtime lacks `javac`, which made Buildship
fail with missing `JAVA_COMPILER` capability; conversely old Gradle 8.x cannot
compile scripts on Java 25. Separating the two concerns makes both work.

## ADR-006: Eclipse Temurin JDKs are mandatory (2026-12-15)

**Decision:** Pin Temurin JDK 21 and 25 in `packaging/install-temurin.sh`
(SHA-256 verified) installed to `/opt/temurin/jdk-{21,25}`; Makefile, C
`rh_engine_find_java()` and Java `JdkDiscovery` prefer these over system
`/usr/lib/jvm` runtimes.

**Why:** User requirement: always use Temurin JDKs when a JDK is needed.
Temurin is a consistent, well-maintained LTS distribution with both runtime and
full compiler tooling, avoided Debian's split JRE-only JDK 25.

## ADR-007: LSP bridge owns document sync and position mapping (2026-12-15)

**Decision:** The GTK UI gets a dedicated `ui/lsp_bridge` module that tracks
open Java editors as LSP documents, debounces didChange, parses the semantic
token legend, maps relative token data to editor tags, applies diagnostics and
edits, and routes hover/locations results through app callbacks. UTF-16 ↔ UTF-8
position math lives in pure `core/textpos` (unit-tested) with editor helpers
converting LSP positions to buffer character offsets. Byte-offset requests
time out safely and callbacks are tracked so late replies cannot touch closed
editors; `lsp.*` engine events reach the bridge via the app's engine event
dispatcher.

**Why:** Keeps GTK widgets free of protocol details, makes edge cases (emoji,
surrogate pairs) testable without a display, and prevents async callbacks from
outliving editors or the bridge.

## ADR-008: OpenCode ACP over newline JSON with async responders (2026-12-15)

**Decision:** `opencode acp` (ACP protocol version 1) runs as a child of the
headless engine. `AcpConnection` speaks newline-delimited JSON-RPC with
bounded line reads and an asynchronous `Responder` for agent->client requests:
`session/request_permission` is held open and surfaced as
`agent.permission.request` until the UI answers or the run stops, while
streaming `session/update` notifications keep flowing on the reader thread.
Prompts are fire-and-forget from the RPC worker (`agent.prompt` returns
`started`) with `agent.prompt.finished` delivered as an event; only one prompt
may be in flight (`BUSY`). Client-side `fs/read_text_file` /
`fs/write_text_file` resolve real paths and reject anything escaping the
workspace, including symlinked ancestors; terminal capability is not
advertised so `terminal/*` returns `METHOD_NOT_FOUND`.

**Why:** Permission prompts must not block the ACP reader, long agent turns
must not occupy RPC workers indefinitely, and agent file writes must obey the
standalone rule that workspace symlinks may not escape the project.

**Consequences:** The engine forwards raw ACP updates (`agent.update`) and
keeps only session id + configOptions; the GTK `agent_panel` owns all chat
rendering and user intents. The agent starts lazily on the first prompt or
New Chat to keep idle memory low, and stops on workspace switch, settings
apply or app quit (`agent.stop` cancels a running prompt, closes stdin and
waits with a kill fallback; shutdown watchdog prevents orphans).

## ADR-009: WorkspaceEdit application and chooser dialogs (2026-12-15)

**Decision:** All jdtls edits (formatting TextEdit[], rename, code actions,
organize imports, completion additionalTextEdits) funnel through one
`lsp_bridge` edit applier: edits are collected as (start, end, text) spans and
applied in descending start order so earlier offsets remain valid. Open
documents convert LSP (line, UTF-16) positions through
`rh_editor_offset_from_lsp()`; unopened files convert to UTF-8 byte offsets
via `core/textpos` and are written atomically with `g_file_set_contents`.
Organize Imports invokes the jdtls delegate command
`java.edit.organizeImports` with `[uri]`, which returns a WorkspaceEdit.
Language features use one shared filtered chooser dialog (completion, code
actions, symbols) and the workspace-symbol query dialog; Escape always closes.

**Why:** One edit pipeline removes duplicated per-feature parsing, correctly
handles UTF-16 positions and multi-edit ordering, and makes code actions that
touch unopened files work. jdtls exposes organize imports through its delegate
command (`java.edit.organizeImports`), not `java.action.organizeImports`
(which is a client-command id and returns "No delegateCommandHandler").

## ADR-010: Shared core search patterns and byte-offset matching (2026-12-15)

**Decision:** All pattern matching (editor Find/Replace and workspace
search/replace) uses `core/search`'s `RhTextPattern` over UTF-8 byte offsets.
Literal queries are regex-escaped; literal replacements are inserted verbatim;
regex replacements support `$1`/`${1}` (translated to GLib `\1`) and GLib
backreferences. Matches are enumerated from offset 0 and empty matches are
ignored so next/prev/count/replace share identical semantics and always
advance. Workspace traversal reuses `rh_workspace_scan`, skips symlinks,
binary and oversized files, and writes replacements atomically. The editor
find popover converts between byte offsets and GtkTextBuffer character offsets
and edits only through undoable editor APIs; Go to Line uses line-indexed LSP
offset conversion.

## ADR-011: Sidebar search workers and per-URI problems model (2026-12-15)

**Decision:** Project-wide search/replace runs `core/search` on a GTask
worker thread; the panel keeps a small manual reference count so in-flight
tasks hold the panel alive while widget teardown only detaches widget
pointers. A generation counter drops results after workspace changes and
before Replace All confirmation. Replace All is gated by an app callback that
refuses when any editor has unsaved changes, then confirms in a dialog; after
completion changed paths reload clean open editors and notify jdtls.
`lsp_bridge` forwards every `publishDiagnostics` payload (including empty
arrays and URIs with no open editor) to a `problems_panel` keyed by URI,
sorted by path/line/column, and cleared on `lsp.exited` or workspace change.

## ADR-012: Pure line-edit operations and whole-buffer editor application (2026-12-15)

**Decision:** Line editing (toggle comment, duplicate lines, move lines,
indent/outdent) lives in `core/textedit` as pure functions over UTF-8
codepoint offsets, returning the new text plus remapped selection/cursor
offsets; comment prefix is chosen by the editor (`//` for Java, `#` otherwise)
and mixed comment selections only add comments to uncommented lines.
`ui/editor` applies a changed result as one undoable user action through
`rh_editor_replace_range` and restores the selection via
`rh_editor_select_range`, so undo and LSP `didChange` work identically to
typing. Tab on a multiline selection indents touched lines, Shift+Tab
outdents (one tab or up to one indent width of spaces), and Tab with no
selection keeps the existing space-insertion behavior.

## ADR-013: Fuzzy scoring for quick navigation and async file index (2026-12-15)

**Decision:** Quick navigation uses a pure `core/fuzzy` subsequence scorer over
Unicode codepoints with O(query × candidate) dynamic programming. Scores
reward consecutive runs, path/word boundaries, camelCase humps and basename
matches, penalize gaps linearly and long candidates slightly, and add
prefix/exact-stem basename bonuses; equal scores preserve insertion order.
`ui/quick_pick` is a reusable modal picker (search entry, ranked title/detail
rows, keyboard selection/activation, status footer) that takes ownership of
itself on presentation and calls a destroy callback first so async producers
can clear their pointer safely. `ui/quick_open` scans the workspace for files
on a GTask worker using `core/workspace` (hidden/ignored dirs skipped,
symlinks and known binary extensions omitted, 20k cap), then adds relative-path
items on the main thread with the absolute path as the activation id. The
Command Palette reuses the same picker with a static table of parameterless
application actions and invokes them through `GActionGroup`.

## ADR-014: Cached Gradle tasks and stale-sync guard (2026-12-15)

**Decision:** `ui/app.c` recursively collects tasks from the `project` tree
of a successful `gradle.sync` response (path, name, description, group) into
a workspace-scoped cache cleared whenever the workspace changes. Gradle → Run
Task… presents a `ui/quick_pick` chooser over that cache plus a “Custom task…”
row that opens the original free-form task/arguments entry dialog. When the
cache is empty, Run Task starts a sync and shows the chooser on success. Each
sync request records the workspace it was issued for; the response callback
drops results whose recorded workspace no longer matches the active
workspace so switching folders mid-sync cannot populate the wrong task list.

## ADR-015: Asynchronously discovered Gradle/JDK choices in Settings (2026-12-15)

**Decision:** JDK discovery is exposed through a new `jdk.discover` RPC
(`JdkService`) that wraps `JdkDiscovery.discoverDefault()` and reports the
engine's `recommended_compiler` and `language_server_runtime` selections.
The settings dialog returns an opaque handle from
`rh_settings_dialog_present` and exposes copy-in `set_gradle_choices` /
`set_jdk_choices` / `set_discovery_status` calls; the app requests
`gradle.discover` (auto list) and `jdk.discover` when the dialog opens and
guards responses with the dialog pointer plus a generation counter, so a
closed or reopened dialog never receives stale results. Dropdown selections
write into the existing path entries (Auto clears them); entry edits rebuild
the model with a “Custom path” item when needed; dropdown labels omit long
home paths to avoid expanding the dialog while the path remains visible in
the entry and is used for RPC params. Engines remain the single source of
truth for discovery; C never parses filesystem installation metadata itself.

## ADR-016: Persisted last Gradle task with rerun entry points (2026-12-15)

**Decision:** `RhSettings` stores the full last task text (`gradle.last_task`,
default empty) so arbitrary custom multi-token invocations rerun identically,
and `start_gradle_task` updates and atomically saves it only when the text
changes. Three entry points share the same path: **Run Last Task** action
(Gradle menu, command palette, F9), a top “Re-run: <task>” row in the task
chooser (`@last` sentinel id alongside `@custom`), and the chooser/custom
dialog themselves. With no recorded task the action prints guidance instead
of guessing or triggering a sync; rerun still respects the current
workspace/build settings through the normal `gradle.run` request.

## ADR-017: Explicit Gradle task and argument fields with argv tokenization (2026-12-15)

**Decision:** Gradle CLI arguments (for example `--info`, `--stacktrace`,
`-Pkey=value`, `-x test`) are a first-class per-run input rather than being
guessed from task text, because options such as `-x test` take separate
values and cannot be classified safely by leading `-`. `core/argv` provides
a pure shell-like tokenizer matching the Java engine's `util.Argv` semantics
(whitespace, single quotes, double quotes with `\"`/`\\`, backslash outside
quotes; no expansion/execution) and errors on unterminated quotes. The
custom task dialog has separate Tasks and Gradle arguments entries with
inline validation; tasks and args are tokenized separately and sent as
`tasks` and optional `args` arrays to `gradle.run`. The Tooling backend
already forwards `args` (plus `--offline` when enabled) to
`LongRunningOperation.withArguments`, so Gradle semantics remain authoritative.
Settings persist `gradle.last_task` and `gradle.last_args`; the picker Re-run
row and F9 replay both. Engine tests assert a real Gradle run with
`args: ["--info"]` emits verbose output.

## ADR-018: Named saved Gradle run configurations in their own INI file (2026-12-15)

**Decision:** Saved run configurations live in a dedicated
`~/.config/reichide/run-configs.ini` managed by pure `core/run_configs`
(GKeyFile `[meta] count` plus `[configN]` groups with name/tasks/args) so the
list can grow without bloating settings and remains atomically written.
Validation trims fields, requires non-empty name and tasks, rejects
case-insensitive duplicate names, and rejects malformed files with a clear
error while leaving the in-memory list empty. The modal
`ui/run_configs_dialog` edits a clone and only calls back on Apply; the app
replaces its list with a clone, saves atomically, and exposes **Run
Configuration…** (fuzzy picker via `ui/quick_pick`, opening the manager
directly when empty) plus **Manage Run Configurations…**. Running a saved
configuration feeds its tasks/args through the same `start_gradle_task` path
as one-off runs, so tokenization, validation, `--info`-style arguments and
last_task/last_args persistence stay identical.

## ADR-019: Workspace-contained tree mutations and symlink-safe delete (2026-12-15)

**Decision:** Tree file operations live in pure `core/fileops` (O_EXCL file
creation, single-directory mkdir, no-overwrite rename, recursive delete via
lstat that unlinks symlinks instead of following them, name validation and
lexical workspace containment), keeping filesystem policy unit-testable and
mapping errno to G_IO_ERROR. `ui/project_tree` exposes a right-click popover
with New File/New Folder/Rename/Delete/Refresh and routes every action through
callbacks; the popover is parented to a GtkOverlay wrapping the scrolled list
so the GtkListBox never contains non-row children. `ui/app.c` guards every
target with `rh_fileops_path_within(workspace, path)` and refuses to mutate the
workspace root, prompts for names with inline validation, confirms deletion
with dirty-tab notice, repaths open editors/LSP documents on rename (prefix
match for folders), closes affected tabs on delete, then rescans with
`rh_project_tree_set_root_preserve` so expanded branches survive refresh.

## ADR-020: Embedded libvterm terminal over a dedicated PTY layer (2026-12-16)

**Decision:** Process/PTY mechanics live in `core/pty` (forkpty spawn with
initial winsize, non-blocking master reads, EAGAIN-safe writes, TIOCSWINSZ
resize, WNOHANG exit polling) and are integration-tested independently of GTK.
`ui/terminal_panel` lazily spawns the user's shell in the workspace cwd and
feeds master output to libvterm; a custom GTK4 widget renders the screen or
scrollback rows via grouped styled runs in a single Cairo/Pango snapshot, with
cursor overlay, colors/attributes, alt screen and a 1000-line scrollback ring.
Wheel and key input reset scroll offset; `vterm_keyboard_unichar/key` encode
keys including Ctrl/Alt and special keys, and output is flushed to the PTY.
The terminal is a second page in the bottom notebook with a status/restart
header; focus enter/leave callbacks let the app temporarily clear global
application accelerators (except Ctrl+grave) so shell chords like Ctrl+P and
Ctrl+C are not stolen by Quick Open/menus, restoring them when the editor or
other pages regain focus.


## ADR-021: Eclipse-style workspace registry + portal-free chooser (2026-12-16)

**Decision:** Separate the workspace root from the active project. A workspace
is a folder with a `.reichide/projects.ini` registry (`core/projects`) holding
paths (relative inside the workspace, absolute for linked external projects),
an active project and deterministic discovery of direct child Gradle/Eclipse/
Maven project roots; if the workspace folder itself is a project it is
registered as the root project. `core/project.c` validates/scaffolds Gradle
Application, Gradle Library and plain Eclipse Java projects; `rh_project_import`
copies an external project tree into the workspace (no-overwrite, symlink
preserving, cleanup on failure). `ui/app.c` resolves every project-scoped
operation through `project_root()` (active project, else workspace), so Gradle
sync/run, jdtls root, tree containment, Quick Open, search/problems, terminal
cwd and the agent sandbox all follow the selected project while the registry
stays in the workspace. Startup shows `ui/workspace_launcher` when
`general.show_startup_launcher` (default true) is enabled; otherwise
`restore_session` reopens the last workspace. New/Open/Import Project wizards
and Open/Switch Workspace use the same launcher/registry callbacks; new,
opened and imported Gradle projects auto-sync and newly created sample files
open in the editor.

All file/folder pickers use the new `ui/file_chooser` instead of
`GtkFileDialog`: GTK4's file dialog relies on xdg-desktop-portal's
`org.freedesktop.portal.FileChooser`, which is absent in the ReichArch/minimal
desktop and made the File menu actions silently fail. The custom modal chooser
offers folder/open/save modes, directory list + path entry, Home/Projects/Root
shortcuts, hidden-file toggle, filename entry for files/saves and two-step
Replace confirmation for existing save targets. Settings General exposes the
startup chooser toggle; Settings path Browse buttons reuse the chooser.


## ADR-022: In-chooser folder creation and default `~/reichide-workspace` (2026-12-16)

**Decision:** `ui/file_chooser` owns folder creation while browsing instead of
asking users to leave the dialog: the list overlay hosts a right-click popover
with **New Folder…** and the footer exposes the same action as a button. The
inline prompt validates names with `core/fileops`, creates the directory in the
current folder, reloads the listing and selects the new entry; Escape cancels
the prompt before closing the chooser. The default workspace path is
`$HOME/reichide-workspace` (pure path helper + `mkdir -p` ensure helper in
`core/util`), created on demand; the workspace launcher shows an
**Open Default Workspace** row and uses it as the default widget, the file
chooser's **Workspace** shortcut and fallback start there, and New Project /
Open Workspace / Import Project defaults use it when no current/recent folder
applies. No new runtime dependencies; behavior remains fully unit-testable via
`core/util` and live-verifiable through the native bridge.


## ADR-023: OpenCode sessions/resume, selection context and review cards (2026-12-16)

**Decision:** Keep opencode's own session store as the source of truth, but
make it first-class in the IDE. `AcpService.listSessions` wraps ACP
`session/list` for the active workspace and merges cursor pages (max 10,
deduplicated by `sessionId`, server order preserved). `AcpService.loadSession`
wraps `session/load` under the same active-process lock, claims the prompt-busy
CAS slot so a prompt cannot race session switching, updates the active session
id/configOptions and resets the slot in `finally`; ACP replay notifications are
forwarded as ordinary `agent.update` events before the response. The app's
Sessions button opens a fuzzy picker (`ui/quick_pick`), clears the panel, sets
history-replay mode so replayed `user_message_chunk` updates render as user
bubbles (live prompts still show one local bubble), and sets the title from the
list then `session_info_update`. Async agent callbacks are generation-tagged
and ignored after stop/exit/workspace switch; `agent.update` events are
filtered to the active or pending-load session id to avoid stale transcript
bleed.

Context attach remains opt-in per prompt: with a selection, the app sends the
file as a `resource_link` plus an embedded ACP `resource` block containing the
selected text and an optional MIME type; a preceding text block names the
project-relative file and 1-based selected line range (the range trims a
selection ending at column 0 of the next line). Selection without an active
path still includes the line-range header. The engine maps context entries with
`text` to embedded `resource` blocks and others to `resource_link` blocks.

Tool and permission cards share one bounded detail builder for locations,
content, diff `oldText`/`newText` excerpts (common prefix/suffix trimmed,
bounded `-`/`+` lines with overflow counts) and compact `rawInput`, truncated
per card. Permission cards include the details before decision buttons. Agent
`fs/write_text_file` events refresh the project tree for paths inside the
active project; clean open tabs reload through the editor/LSP bridge, while
dirty tabs are never overwritten and produce an explicit warning note.


## ADR-024: Engine discovery by executable path and safe restart after exit (2026-12-16)

**Decision:** Development builds must not depend on the caller's working
directory. `rh_engine_default_classpath` resolves `build/engine-classes` and
`build/../engine/lib/gson-2.10.jar` from `/proc/self/exe`, with CWD-relative
dev layout and `/usr/local/lib/reichide` installed layout as fallbacks; env
`REICHIDE_ENGINE_CLASSPATH` still overrides. Before spawning, every non-empty
classpath entry must exist or startup fails with the missing path.

The GC process wrapper owns an exited child until the next start: on stdout
EOF the client sets running false, emits `engine.exited`, and fails every
in-flight callback with `Engine process exited` from a snapshot (callbacks may
issue new requests). `rh_engine_start` treats a not-running/exited
GSubprocess as stale and clears its watch, channel, reaped child and partial
read buffer before spawning; a live process still returns "Engine already
started". This lets the UI and agent retry automatically instead of looping on
`Agent start failed: engine unavailable`.


## ADR-025: In-editor overlay completion/hover and ordered didChange requests (2026-12-16)

**Decision:** Java completion and hover are in-editor `GtkOverlay` children,
not separate windows or focus-grabbing popovers. The editor root is a
`GtkOverlay` containing the gutter/text-view box; completion is a scrolled
`GtkListBox` positioned by overlay margins relative to the caret, hover is a
wrapped label box positioned by the hovered character offset. Keyboard focus
stays on `GtkTextView` (typing filters rows live, Up/Down/PageUp/PageDown move
selection, Enter/Tab accept, Escape closes; clicks on rows use a `GtkGestureClick`).
Typing `.` or identifier characters triggers a debounced `textDocument/completion`
request with LSP trigger context (kind 2 with `.` for dot, kind 1/3 otherwise);
results are filtered against the current word prefix with `core/fuzzy`.
Completion edit ranges are extended/shrunk over the current identifier run so
accepting after extra typing never duplicates/removes surrounding text. Stale
responses are rejected by pending editor/cursor-offset matching and generation.

Mouse hover uses `GtkEventControllerMotion` dwell (450 ms) over identifier
characters -> `rh_lsp_bridge_hover_at`; results render an offset-anchored hover
panel (bounded to a readable UTF-8 excerpt), while F1 keeps cursor hover.
Hover hides on pointer leave/whitespace/click/edit/key.

`lsp_bridge` keeps per-document change state (`change_dirty`, `change_source`,
`change_inflight`, `change_pending`). Any content-dependent request first calls
`flush_doc_change` (cancelling the debounce and sending current text if dirty)
and, if a didChange is in flight, queues the prepared request in a per-bridge
deferred list; the didChange response flushes queued requests in order. This
prevents jdtls answering completion/hover from the stale pre-edit document when
the 220 ms debounce has not yet fired, and applies to position features,
formatting, code actions and document symbols. Clearing the bridge frees
deferred request snapshots.

## ADR-026: Snippet completion templates, smart typing and signature hints (2026-12-16)

**Decision:** Advertise `snippetSupport=true` to jdtls and treat its snippet
`textEdit.newText` as the source for parameterized completions. Pure string
logic lives in `core/snippet`: it expands tabstops/placeholders (including
choices, nested placeholders, escapes and `$0`) into plain text plus a
character selection range, and provides Java literal defaults from parameter
types parsed out of completion labels. Accepting `println(String x)` with the
existing `printl` range replaced yields `println("");` with the caret collapsed
between the quotes; `String`/`CharSequence` -> `""`, `char` -> `''`, numbers ->
`0`/`0.0f`/`0.0`, booleans -> `false`, primitive/simple arrays -> `new T[0]`,
other references -> `null`; trailing `...` varargs are omitted and the
preceding separator removed. Existing extra prefix typed after the request is
still covered by extending the replaced range. Overload runs with the same
call name prefer a String-first signature first so Enter chooses
`println(String)` rather than `println()`/`println(Object)`.

**Smart typing:** In `ui/editor`, typing `(`/`[`/`{`/`"`/`'` inserts the pair
with the caret inside (or wraps a selection); typing an existing closing
delimiter skips over it; Backspace between matching pairs removes both; Enter
between `{}` inserts an indented blank block and caret on the inner line.
Programmatic edits go through `rh_editor_replace_range` so undo/LSP dirty
tracking remain consistent.

**Signature hints:** `lsp_bridge` has a dedicated signature callback and the
editor a separate overlay popup (unlike hover it stays visible while typing
arguments). After typing `(` or `,` the app schedules a 60 ms signature-help
request (ordered behind document change sync); results show active
signature/parameter markers and hide on Escape, Enter, `)` or `;`; manual
Ctrl+Shift+Space requests the same popup. Completion snippets and smart typing
also enable postfix/smart semicolon JDT settings.

## ADR-027: Snippet tabstop navigation backed by text marks (2026-12-16)

**Decision:** Snippet expansion reports all unique positive placeholder stops
(sorted by tabstop index) and the final `$0`/end exit offset in
`RhSnippetResult`. `lsp_bridge_apply_completion` converts relative stop ranges
to absolute buffer offsets with the same additionalTextEdits delta used for
the initial selection, applies all edits, then calls
`rh_editor_begin_snippet` with `RhEditorSnippetStop[]` and the exit character.
The editor creates paired `GtkTextMark`s for each stop and one exit mark, so
edits made while filling an argument keep future stops and the exit aligned
without manual offset bookkeeping. Tab/Shift+Tab walk stops and finally move to
the exit (for `println("");` this is after the semicolon); Escape, text click,
arrow/home/end navigation, and starting another completion end the session and
delete its marks. Root destruction frees metadata without touching a destroyed
buffer. Plain completions explicitly end any stale snippet session.

## ADR-028: Local completion filtering and bounded popup updates (2026-12-16)

**Decision:** Completion RPCs are triggered only when context changes (a `.`
typed while editing, 30 ms debounce) or after an identifier typing pause while
the popup is closed (180 ms), never for every identifier character while the
popup is visible. Once results are in the editor, subsequent identifier keys
filter locally with `core/fuzzy`; if filtering empties the list the popup
closes and the next key can request again. The app caps rows at 200, and the
editor avoids redundant GTK work: `gtk_widget_set_visible` only when a row's
visibility changes, cached width/height skip repeated size requests, and
`mark-set` only repositions an already-filtered popup. This removes per-keystroke
LSP/didChange traffic and layout churn while preserving tabstop/snippet
behavior.

## ADR-029: Diagnostic/task/source analysis stays available without jdtls (2026-12-16)

**Decision:** UI features that must work during jdtls startup/failures use
pure C modules instead of duplicating parser logic in GTK code:
`core/javasource` (heuristic token/brace scanner for outline, breadcrumbs,
main-class detection, JUnit discovery, package rewriting), `core/javagen`
(wizard templates), `core/tasks` (TODO/FIXME workspace scan), `core/cleanup`
(save-action whitespace/EOL transforms), `core/diff` (LCS line diff for
Compare/local history), `core/session` (open tab/cursor persistence),
`core/history` (bounded per-file snapshots), `core/markdown` (safe
markdown/Javadoc → Pango markup) and `core/word_completion` (fuzzy fallback
completion over open buffers). jdtls remains authoritative whenever ready;
these modules preserve usability while it starts and are covered by standalone
C tests.

## ADR-030: JDI debugger in the Java engine with a dedicated Debug panel (2026-12-16)

**Decision:** Debugging lives in the engine as `debug/DebugService` using the
JDK's `jdk.jdi` (`com.sun.jdi`) and the JDI `CommandLineLaunch` connector.
This keeps JDWP transport/socket handling out of the C UI, avoids adding a
separate DAP runtime, and gives exact access to JDI `EventRequest`s. Breakpoints
are installed eagerly when classes are loaded (`ClassPrepareRequest`), may
carry simple comparison conditions checked against visible variables before
suspending, and `debug.suspended` carries reason/location/stack/locals.
Commands: launch, set/remove/list breakpoints, set exception breakpoint,
resume, suspend, step (over/into/out/min), stack, variables(frame), threads,
evaluate (locals/this fields/literals), disconnect. The C UI's Debug bottom
panel binds those commands to toolbar/stack/variables/evaluate/breakpoint
controls; Run Java File uses the same launcher without installing breakpoints.
Debuggee stdout/stderr stream as `debug.output` to the Output console.

## ADR-031: Keymap persistence and read-only ZIP parsing in core (2026-12-16)

**Decision:** Keyboard shortcuts are data, not code: `core/keymap` owns the
Eclipse-like default action→accelerator table and persists sparse overrides in
`~/.config/reichide/keybindings.ini`; the app applies accelerators from the
keymap and the Keyboard Shortcuts dialog edits a clone (Cancel never mutates
the live keymap). Archive inspection uses `core/zip` (central-directory parser
with stored and raw-deflate extraction via system zlib, bounded extraction
sizes; no ZIP64/encryption/writing) feeding the read-only JAR viewer. Both
modules are pure C, unit-tested, and keep GTK out of binary parsing.

## ADR-032: JDI remote attach, JUnit XML parsing and multi-cursor edit plans (2026-12-16)

**Decision:** `debug.attach` uses the JDK's SocketAttach connector against a
running JDWP endpoint (no process ownership; `resume=false` lets callers
install breakpoints before resuming, used for Gradle `--debug-jvm` test
launches). JUnit report parsing lives in pure `core/junit_results` and feeds a
Test Failures dialog with expected/actual diff and per-failure Gradle re-run
filters. Multi-cursor editing keeps the editor's undo/state model simple:
`core/multicursor` computes the resulting text and caret positions for
insert/backspace/delete across sorted unique character offsets, and the editor
replaces the buffer once per key event (one undo step) while overlaying subtle
extra-cursor markers.

## ADR-033: WorkspaceEdit snapshot undo and version guard (2026-12-16)

**Decision:** The bridge calls `workspace_edit_before`/`after` callbacks
around applying a WorkspaceEdit. The app snapshots every edited open buffer or
closed file before the edit and pushes a multi-file snapshot onto a capped
refactoring undo stack; "Undo Last Refactoring" restores all affected
editors/files and re-syncs LSP. This gives reliable multi-file undo across
servers without trying to coordinate GTK undo managers across tabs. For
`documentChanges` entries with an explicit `textDocument.version`, edits are
skipped and logged when the open document version no longer matches, preventing
stale asynchronous edits from corrupting buffers.

## ADR-034: Window-level overlay host for editor popups, map-time maximize (2026-12-16)

**Decision:** Editor completion, signature-help and hover popups are added to
the window's top-level `GtkOverlay` (shared via `rh_editor_set_overlay_host`)
so they stack above sibling panels such as Output/Terminal/Debug and Agent. The
editor converts buffer offsets to overlay coordinates with
`gtk_widget_compute_point`; popup position is clamped to the overlay bounds and
popup measurement uses the content label (excluding outer margins) to avoid
GTK4 measure warnings. Popups are detached from the shared overlay when the
editor root is destroyed.

**Maximize:** ReichIDE requests maximize from the window `map` signal via a
short deferred callback rather than before `gtk_window_present`. This avoids
wlroots dropping the initial pre-map xdg set_maximized request and leaves GTK's
maximized state consistent, so the CSD maximize/restore button works. The
compositor also honours pending initial maximize/fullscreen at map time so any
client requesting maximize before presenting opens correctly.

## ADR-035: Surround templates, scoped variable suggestions, diagnostic hover (2026-12-16)

**Decision:** Surround With logic lives in `core/templates` as pure text
construction producing `RhSnippetResult` (text, selected first placeholder,
tabstop stops, exit offset), so indentation/normalization and snippet navigation
are unit-tested without GTK. The app expands the selection to complete lines,
passes the base indent and configured indent unit, replaces the line block, and
starts the editor's existing snippet navigation.

`core/javasource` exposes `rh_java_variables(text, cursor)` using the existing
Java noise stripper/tokenizer and outline symbols: method parameters, locals
tracked with a per-brace scope stack, and fields owned by enclosing types
(fields are attributed to the smallest type containing their declaration so
nested/sibling types do not leak names). Completion paths append these only for
Java buffers not after `.`, deduplicated by label.

The app keeps a canonical-path diagnostic cache updated from
`publishDiagnostics`; mouse/F1 hover checks the smallest diagnostic range
containing the offset before requesting LSP hover. Diagnostic popups reuse the
window-overlay hover popup with direct Pango markup and a Quick Fix button that
invokes the existing diagnostic code-action flow.

## ADR-036: Interactive hover popup with Pango action links (2026-12-16)

**Decision:** Hover/diagnostic popup actions are rendered as a `GtkLabel` with
Pango `<a href="rh-action:N">` links (visually styled as blue underlined text,
matching Eclipse's clickable Quick Fix link) handled by `activate-link`. The
text view's motion `leave` no longer hides the popup immediately: it schedules
a delayed hide, while a capture-phase motion controller on the popup cancels
the timer on enter/motion and reschedules on leave. This lets the pointer cross
from the hovered word to the action link and click it reliably. Popup margins
are reset to zero before `gtk_widget_measure()` because GTK4 measures include
CSS margins; the saved placement margins are then set from the newly computed
anchor coordinates, preventing repeated-show placement drift.

## ADR-037: JUnit at-cursor routing and client-side cleanup profiles (2026-12-16)

**Decision:** Cursor-to-test resolution lives in pure `rh_java_test_method_at()`
(javasource), using existing JUnit discovery plus method symbol ranges and a
line fallback, so it is unit-tested without GTK. App actions/menus/context menu
route the result into the existing Gradle test runner (`test --tests
Class.method` / `--debug-jvm`); the project tree callback builds Gradle class-
or package-filter tasks for Java files, package folders, and project root.

Clean Up profiles are pure transforms in `core/cleanup` (id/label/detail
catalog + `rh_cleanup_apply_profile`); the settings dialog uses a GtkDropDown
of profile labels and persists stable ids. Save-time and explicit Clean Up use
the profile before applying legacy trim/final-newline flags, keeping old
settings behavior compatible.

## ADR-038: Progress tokens in the status bar and a navigation results chooser (2026-12-16)

**Decision:** `RhLspBridge` surfaces server `$/progress` values as structured
`progress(token, kind, title, message, percentage)` callbacks and
`language/actionableNotification` as `actionable(type, message)`. The app keeps
a token->ProgressInfo hash so concurrent server work items (workspace import,
build, etc.) can begin/report/end independently; the most recent active token
owns a dedicated status-bar label (hidden when idle, truncated with full
tooltip, cleared on ready/stop). Actionable notifications toast and remain in
the output log via the existing `lsp.log` path.

Navigation responses containing multiple locations are collected into a
GPtrArray and presented in a filterable chooser dialog (relative path plus
line:column); selecting a row dispatches the same idle opener used for direct
jumps. Single-location responses skip the dialog. This applies uniformly to
references, call hierarchy, type hierarchy, and implementation results.

## ADR-039: Snippet template variables and save-time JDT cleanup (2026-12-16)

**Decision:** Template variable resolution is implemented inside the pure
snippet parser via `RhSnippetContext` + `rh_snippet_expand_ex()` so the
expansion rules (aliases, nested placeholders, unknown-variable preservation)
are unit-testable. The UI-facing context (local date/time, user, editor
filename/path, workspace basename, enclosing Java type via javasource) is built
only in `lsp_bridge` at completion-application time. Existing
`rh_snippet_expand()` delegates to the new API with a NULL context.

Save actions gain a third LSP stage: `rh_lsp_bridge_cleanup()` sends
`textDocument/codeAction` limited to `source.cleanUp`, applies the first
usable action edit (or executes its command), and always calls
`edit_applied(editor, "cleanup")` so `pending_save_stage` cannot hang even when
the server is unavailable or returns no actions. The final save re-runs without
actions to persist server-side edits.

## ADR-040: Archive text search and read-only replace boundary (2026-12-16)

**Decision:** Workspace search treats `.jar`/`.zip` files as archive containers
only when `RhSearchOptions.include_archives` is set (Search panel `JARs`
toggle). `core/search` opens each archive with `core/zip`, applies the existing
file-pattern globs to member paths, enforces the same size/binary/UTF-8 checks
as files, and records matches with `RhSearchMatch.path` = archive path and
`entry` = member name. Results render as `archive!/entry:line:column`; clicking
one routes `app.on_search_open_match` to
`rh_jar_viewer_present_entry_at()`, which selects the member and scrolls the
preview to the matching line. `rh_search_replace` explicitly skips archive
files (read-only boundary) so replace cannot corrupt zipped content.

Filtered code-action requests accept a comma-separated `only` kind list,
allowing Quick Assist to request both `quickfix` and `quickassist` in one
`textDocument/codeAction` call.

## ADR-041: Gradle conversion, project filtering and project-import command (2026-12-16)

**Decision:** `rh_project_convert_to_gradle()` is a pure core filesystem
operation that refuses already-Gradle folders, generates Gradle build files
atomically, preserves legacy `src/` layouts through `sourceSets`, creates test
source roots, and only fills missing Eclipse metadata. UI actions route through
one helper that refreshes the tree, registers the project, notifies jdtls, and
syncs Gradle when the active project changed. The Files tree filter is held in
`RhProjectTree` as a case-folded substring; matching nodes and an ancestor path
are shown and expanded without mutating saved expansion state.

`java.project.import` is requested on jdtls ServiceReady (once per server
start) and after each successful non-stale Gradle sync so server classpaths
track build changes. Javadoc location is persisted as a project preference and
surfaced in the Build Path dialog; deeper per-library attachment remains a
future refinement.

## ADR-042: Java launch configurations and self-spawned debuggee process (2026-12-20)

**Decision:** Java application launches are separate from Gradle run
configurations in `core/java_runs` (`~/.config/reichide/java-run-configs.ini`),
storing name, main class, program args, VM args, working directory and raw
`KEY=VALUE` environment text. Validation lives in the core module so UI and
reload paths share identical rules. App-launched configurations resolve
relative working directories against the active project root and forward env
as a JSON object. The engine's `DebugService.launch` no longer relies on the
JDI CommandLineLaunch connector (which cannot set env/cwd); it starts the JVM
with `java -agentlib:jdwp=...` through `ProcessBuilder` (cwd/env/program args),
attaches to a reserved loopback port, emits `debug.started`, and resumes after
250 ms so the client can install breakpoints first. Early launch failures
return captured process output.

## ADR-043: Formatter profile import and preview-before-apply for refactorings (2026-12-20)

**Decision:** Formatter profile conversion is a pure core transform
(`rh_formatter_epf_to_xml`) that accepts Eclipse EPF, JDT prefs and XML,
normalizes `/instance/<plugin>/` key prefixes, unescapes Java properties, and
emits a sorted single-profile `CodeFormatterProfile` XML. Import writes
`$XDG_CONFIG_HOME/reichide/formatter-profile.xml`, persists formatter
url/profile settings and restarts jdtls. WorkspaceEdit previews are computed
without mutating documents via `core/textpatch` (UTF-16 columns, CRLF-aware,
overlap rejection), collected by `rh_lsp_bridge_preview_workspace_edit()`, and
shown by `ui/refactor_preview` for `refactor*` and `source*` code actions.
Only Apply invokes the code action, preserving the existing whole-edit undo
snapshot; quick fixes remain immediate. JS-style patches not representable as
text edits (create/rename/delete resource operations) are outside the preview
and handled by existing workspace-edit/resource handling.

## ADR-044: Eclipse project model as Gradle dependency source and whole-word search (2026-12-20)

**Decision:** `gradle.sync` requests `org.gradle.tooling.model.eclipse.EclipseProject`
in addition to `GradleProject`/`BuildEnvironment` and serializes it under
`project.eclipse`; any failure obtaining the optional model is swallowed so
task/model sync still succeeds. The app keeps a deep copy of the last synced
project as `project_model` and renders its source folders, output, resolved
classpath (module/file, resolution flag, source/javadoc attachments), access
rules, containers, project dependencies and Java settings in the Java Build
Path window; the existing filesystem JAR scan remains as a fallback. Source
and Javadoc attachments are shown as resolved paths by Gradle; download/edit
controls remain future work.

Whole-word search compiles patterns as `(?<!\w)(?:PATTERN)(?!\w)` so literal
and regex searches (including alternations) share identical boundary rules.

## ADR-045: Column multi-cursor as vertical cursor expansion (2026-12-20)

**Decision:** Column selection is implemented by expanding every active cursor
(primary plus Alt+Click extras) one line above/below at the same 0-based
line offset, clamped to each target line's length and deduplicated against
existing cursors. The existing `extra_cursors` overlay/edit machinery handles
all resulting edits; Escape, a plain click, or Clear Extra Cursors resets.
This keeps cursor state simple and avoids a separate rectangular selection
model while covering column editing; a mouse drag-rectangle remains future
polish.
