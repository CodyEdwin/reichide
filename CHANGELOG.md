# Changelog — reichide

SemVer; see `VERSIONING.md`.

## 0.35.0 — 2026-12-20

- **Column multi-cursor editing.** Added `rh_editor_add_cursor_above()` /
  `rh_editor_add_cursor_below()` / `rh_editor_clear_extra_cursors()`: every
  active cursor spawns another cursor one line up/down at the same column
  (clamped at line ends, deduplicated), enabling rectangular column edits
  alongside existing Alt+Click multi-cursor, typing, Backspace/Delete, Enter
  and Tab. Exposed as Edit menu and command-palette actions with default
  shortcuts `Ctrl+Alt+Up` / `Ctrl+Alt+Down`.
- **Checklist audit.** Recorded already-integrated Eclipse features:
  on-type formatting (`;`, `}`, newline), source/target compliance forwarding,
  automatic multi-JDK `java.configuration.runtimes` discovery + project JDK
  selection, and clarified remaining partial wizard/multi-cursor notes.
- **Tests and verification.** `make test` passes 106 C + 24 Java = 130 test
  cases (0 failed); smoke clean.

## 0.34.0 — 2026-12-20

- **Resolved Gradle dependency & classpath model.** `gradle.sync` now also
  requests the Gradle Tooling API `EclipseProject` model and attaches it as
  `project.eclipse`: source folders (path, directory, output, includes,
  excludes, classpath attributes, access rules), output location, Java
  source/target/JDK, classpath library/container entries with resolved file,
  group:name:version module, source/Javadoc attachments, resolution status,
  exported flag, access rules, project dependencies and natures. Failures to
  obtain the optional Eclipse model never fail the sync itself.
- **Java Build Path & Dependencies shows the resolved model.** The Build Path
  window now lists Gradle source folders with outputs/excludes, resolved
  libraries with modules and attached source/Javadoc paths (or “not
  attached”), access rules, containers, project dependencies and Gradle Java
  source/target/JDK settings, in addition to the local JAR scan.
- **Whole-word search.** Added `RhSearchOptions.whole_word`,
  `rh_text_pattern_new_ex()` (word-boundary wrapping that also works for
  regex alternations) and a **Word** toggle in the Search panel.
- **Tests and verification.** Extended the engine Gradle sync test with a Java
  project and local JAR dependency asserting the Eclipse model; added
  whole-word pattern tests. `make test` passes 106 C + 24 Java = 130 test
  cases (0 failed); smoke clean.

## 0.33.0 — 2026-12-20

- **Eclipse formatter profile import.** New pure `core/formatter_profile`
  converts Eclipse `.epf` / `org.eclipse.jdt.core.prefs` formatter settings
  (including `/instance/...` scoped keys and Java properties escapes) into a
  JDT `CodeFormatterProfile` XML file, validates existing Eclipse formatter
  XML, and extracts profile names. Added Java → Import Eclipse Formatter
  Profile… which writes `~/.config/reichide/formatter-profile.xml`, updates
  the formatter URL/profile settings, saves them, and restarts jdtls to apply
  the profile.
- **Refactoring preview dialog.** New pure `core/textpatch` applies LSP-style
  UTF-16 positional edits (with overlap/range validation and deterministic
  ordering) to compute before/after previews. `lsp_bridge` now exposes
  `rh_lsp_bridge_preview_workspace_edit()`; refactor and source code actions
  open a modal preview with a changed-files list, per-file `+adds/-removes`
  counts, colored line diffs, and Apply Changes / Cancel before any document
  or file is modified. Undo Last Refactoring still reverts the whole edit.
- **Tests and verification.** Added `test_formatter_profile` and
  `test_textpatch` (EPF/XML conversion and import errors, UTF-16/CRLF edits,
  overlapping/out-of-range rejection). `make test` passes 105 C + 24 Java =
  129 test cases (0 failed); smoke clean.

## 0.32.0 — 2026-12-20

- **Saved Java run configurations.** New pure `core/java_runs` module persists
  named Java launches (main class, program arguments, VM arguments, working
  directory, `KEY=VALUE` environment lines) atomically in
  `~/.config/reichide/java-run-configs.ini`, with validation, duplicate-name
  rejection and duplicate/invalid env checks. Added the Java Run
  Configurations dialog and Run-menu/palette actions: Run Java Configuration…,
  Debug Java Configuration…, Manage Java Run Configurations…, and Run Last
  Launch.
- **Debugger working directory and environment.** The engine now launches the
  debuggee JVM itself with JDWP and attaches over a reserved loopback port, so
  `working_dir`, `env`, VM arguments and shell-quoted program arguments are
  honored exactly. The suspended-at-startup JVM gets a short window to install
  breakpoints before resuming; early process failures include captured output.
- **Reliability fix.** Opening or closing Settings no longer frees the in-memory
  Gradle run-configuration list (and the list is now freed with the app);
  configurations could previously appear empty until restart.
- **Tests and verification.** Added `test_java_runs` (CRUD/validation, env
  parsing, INI round-trip, clone/error handling) and an engine test launching a
  debuggee with custom working directory, environment and arguments. `make
  test` passes 100 C + 24 Java = 124 test cases (0 failed); smoke clean.

## 0.31.0 — 2026-12-16

- **Projects tree live filter.** Added a Filter files entry above the Files
  tree and `rh_project_tree_set_filter()`: case-insensitive path matching keeps
  matching files and ancestor folders visible/expanded while filtering.
- **Convert plain Java projects to Gradle.** New pure
  `rh_project_convert_to_gradle()` writes `settings.gradle`/`build.gradle`
  atomically (using legacy `src/` via `sourceSets` when needed), ensures test
  source dirs, and adds missing Eclipse `.project`/`.classpath` metadata.
  Available from the project tree context menu and File → Convert Project to
  Gradle; triggers Gradle sync when converting the active project.
- **Javadoc location setting.** Added persisted `javadoc_location` setting,
  Settings → Java entry, and display in Java Build Path & Dependencies.
- **`java.project.import` integration.** `lsp_bridge` requests
  `java.project.import` once after jdtls ServiceReady and after successful
  Gradle syncs via `rh_lsp_bridge_import_projects()`.
- **Tests and verification.** Added project conversion tests. `make test`
  passes 96 C + 23 Java = 119 test cases (0 failed); smoke clean.

## 0.30.0 — 2026-12-16

- **Search inside JAR/ZIP archives.** Added a `JARs` toggle to the Search
  panel; `core/search` gained `RhSearchOptions.include_archives` and
  `RhSearchMatch.entry`. Archive entries are decompressed via `core/zip`,
  filtered by the existing file-pattern globs (e.g. `*.java` matches paths
  inside JARs), scanned for text/binary safety and reported as
  `archive.jar!/entry:line:column` results. Clicking a JAR result opens the
  JAR Viewer with that entry selected, previewed, and scrolled to the match
  line. Workspace replace skips archives so they stay read-only.
- **Quick Assist now includes `quickassist` actions.** Filtered code-action
  requests accept comma-separated `only` kinds; the Quick Assist / Quick Fix
  menu requests both `quickfix` and `quickassist` so modify/rewrite assists
  appear alongside fixes.
- **Tests and verification.** Added stored-ZIP archive search, entry filtering,
  binary/read-only replace tests. `make test` passes 95 C + 23 Java = 118 test
  cases (0 failed); smoke clean.

## 0.29.0 — 2026-12-16

- **Snippet template variable resolution.** Added `RhSnippetContext` and
  `rh_snippet_expand_ex()` to `core/snippet`: expands `${user}`, `${date}`,
  `${time}`, `${CURRENT_YEAR/MONTH/DAY/HOUR/MINUTE/SECOND}`,
  `${TM_FILENAME}`, `${TM_FILENAME_BASE}`, `${TM_DIRECTORY}`,
  `${TM_FILEPATH}`, `${workspace}`/`${project_name}`, and
  `${enclosing_type}`/`${primary_type_name}` (case-insensitive aliases;
  nested variables inside placeholders work; unknown variables stay literal).
  Completion snippet application now builds context from the editor path,
  current local date/time, workspace name, and enclosing Java type.
- **JDT LS `source.cleanUp` on save.** `rh_lsp_bridge_cleanup()` requests
  `textDocument/codeAction` with `only: ["source.cleanUp"]`, applies the first
  available edit/command, and always signals completion so the save pipeline
  advances. Save actions now run format → organize imports → cleanUp → final
  save when each option is enabled.
- **Tests and verification.** Added snippet-variable unit tests. `make test`
  passes 94 C + 23 Java = 117 test cases (0 failed); smoke clean.

## 0.28.0 — 2026-12-16

- **LSP progress and actionable notifications in the UI.** `lsp_bridge` now
  routes `$/progress` begin/report/end values and `language/actionableNotification`
  events to the app. A dedicated status-bar progress label shows the active
  token's title/message and percentage (truncated with tooltip, hidden when no
  progress is active; multiple concurrent tokens supported); progress clears on
  server ready/stop. Actionable notifications surface as toasts; periodic
  `language/status` updates continue to flow through the Java status label and
  toast.
- **Multi-location picker for navigation results.** Find References, call
  hierarchy, type hierarchy and other multi-location responses now open a
  filterable Locations dialog (relative path + line:column, Enter/click jumps)
  instead of jumping to the first result and printing the rest to Output.
  Single-location results still jump directly.
- **Tests and verification.** `make test` passes 93 C + 23 Java = 116 test cases
  (0 failed); smoke clean.

## 0.27.0 — 2026-12-16

- **Run/Debug JUnit test at cursor.** New `rh_java_test_method_at()` in
  `core/javasource` resolves the enclosing JUnit test method for a cursor
  offset (using test discovery + method symbol ranges). Run → **Run JUnit Test
  at Cursor** / **Debug JUnit Test at Cursor**, command palette entries, and
  editor context-menu items launch Gradle `test --tests Class.method` (or
  `--debug-jvm` with the existing JDWP auto-attach flow).
- **Run Tests from the project tree.** Right-click a Java test file, a test
  package folder under `src/main/java` or `src/test/java`, or the project root
  and choose **Run Tests** to launch class-, package- or project-wide Gradle
  tests with clear output feedback.
- **Selectable Clean Up profiles.** `core/cleanup` now provides named profiles
  (Eclipse [built-in], Whitespace only, Whitespace + LF, Whitespace + CRLF,
  Compact blank lines, No automatic cleanup) via `rh_cleanup_apply_profile`.
  Settings → Java exposes a profile dropdown; Clean Up Document and Clean Up on
  Save apply the selected profile, then existing trim/final-newline save flags.
- **Tests.** Added cleanup-profile and JUnit-at-cursor unit tests. `make test`
  passes 93 C + 23 Java = 116 test cases (0 failed); smoke clean.

## 0.26.1 — 2026-12-16

- **Diagnostic hover Quick Fix is now a clickable Eclipse-style text link.**
  The hover popup's action row is a Pango hyperlink label (blue underlined
  "Quick Fix…" / "Go to Definition" / "Open Declaration") instead of boxed
  buttons. Clicking the link invokes the matching hover action through
  `GtkLabel::activate-link` and opens the diagnostic Code Actions list.
- **Hover popup stays clickable while moving the pointer from the word to the
  link.** Leaving the text view now schedules a short hide timeout instead of
  dismissing immediately; the popup cancels that timeout while the pointer is
  over it and reschedules on leave. Typing/clicking in the editor still hides
  it immediately. Also fixed popup placement drift on repeated shows: popup
  CSS margins are zeroed before `gtk_widget_measure()` (which includes margins)
  so subsequent hover popups stay anchored at the word instead of shifting left.
- **Tests and verification.** `make test` passes 91 C + 23 Java = 114 test cases
  (0 failed); smoke clean; live-verified clicking the underlined Quick Fix link
  opens the Code Actions dialog.

## 0.26.0 — 2026-12-16

- **Surround With templates.** New `core/templates` module provides if /
  if-else / for / for-each / while / do-while / try-catch /
  try-with-resources / synchronized / block surround templates. Java →
  Surround With… (also command palette and editor context menu) opens a fuzzy
  template picker, re-indents the selected lines (or current line) inside the
  block, and starts snippet-navigation placeholders for the condition / loop
  header / catch parameter with Tab/Shift+Tab cycling and Escape cancel.
- **Local variable & field completion suggestions.** Extended
  `core/javasource` with `rh_java_variables()` to extract visible parameters,
  enclosing-block locals (respecting brace scope and declaration order) and
  enclosing-type fields (excluding sibling/nested type fields). Offline word
  completion and LSP completion results now include missing variables with
  `Parameter` / `Local` / `Field` detail and declared type.
- **Diagnostic hover with Quick Fix.** Hovering a squiggle or pressing F1 on a
  diagnostic now shows a severity-colored popup with message, source, code and
  related information plus a Quick Fix… button that opens code actions for that
  diagnostic. Cached diagnostics update on every publishDiagnostics.
- **Tests.** Added `tests/test_templates.c` and javasource variable-suggestion
  coverage. `make test` passes 91 C + 23 Java = 114 test cases (0 failed); smoke
  clean; live-verified Surround With picker/application and diagnostic hover →
  Code Actions dialog.

## 0.25.1 — 2026-12-16

- **Editor popups above all panels.** Completion, signature-help and hover
  popups now live in a window-level `GtkOverlay` host rather than the editor
  pane's own overlay, so dropdowns and documentation draw over the bottom
  output/terminal/debug panel and the agent panel. Completion filtering uses
  the overlay width, long documentation wraps on word/char boundaries, and popup
  placement clamps both axes inside the window without GTK measurement
  warnings.
- **Window sizing and maximize button.** Maximize is requested after the
  toplevel is mapped instead of before, so wlroots compositors that drop the
  pre-map xdg maximize request no longer leave GTK's state out of sync; the
  titlebar maximize/restore button now works and the IDE opens maximized when
  configured. The wlroots compositor side also honours the pending initial
  maximize/fullscreen state at map time.
- **Panel layout.** The Files/Find/Problems/Outline/Tasks/Tests tabs are
  compact and all visible in the 270 px sidebar; the Agent panel is positioned
  from the right at ~360 px instead of stealing the remaining editor width;
  the output toolbar ellipsizes and the debug panel no longer forces a 594 px
  minimum width, so restoring to a smaller window keeps both side panels usable.
- **Tests and verification.** `make test` passes 109 C + 23 Java tests (132
  total); smoke clean.

## 0.25.0 — 2026-12-16

- **Workspace edit safety & refactoring undo**:
  - `lsp_bridge` calls `workspace_edit_before/after` callbacks around every
    WorkspaceEdit, snapshots every affected open editor/closed file, and keeps
    a capped 10-entry refactoring undo stack; new Java → Undo Last Refactoring
    (and command palette) restores all files/editors from the snapshot.
  - `documentChanges` entries carrying a `textDocument.version` are rejected
    with a log message if the open document version has changed since the
    edit was computed.
- **Problems/Tasks filtering**: both sidebar panels now have live filter
  entries matching messages, codes, sources, paths, tags and severities.
- **Tests and verification.** `make test` passes 109 C + 23 Java tests (132
  total); smoke clean.

## 0.24.1 — 2026-12-16

- **Status bar visibility fix.** The bottom status bar background drew but its
  labels were invisible (the bottom of the window looked like a blank black
  strip/cut-off area). Added an explicit `.rh-status label { color: …; }`
  rule using the status foreground color so workspace, cursor, encoding,
  build, Java version, tests, language-server and engine status labels render
  correctly. Verified with a live screenshot of the maximized/normal window.

## 0.24.0 — 2026-12-16

- **Debugging & testing**:
  - Remote JVM attach: engine `debug.attach` via JDI SocketAttach
    (`host`, `port`, optional `resume`), tested against a real JDWP target;
    Run → Attach Debugger to JVM… dialog with host/port and validation.
  - JUnit failure browser: pure `core/junit_results` XML parser extracts
    failures/errors and `expected: <…> but was: <…>` values; after a failing
    Gradle test run ReichIDE opens a Test Failures dialog listing failures,
    shows expected/actual in the Compare dialog, and re-runs failed tests
    (`test --tests …` per failure). Tests panel Debug runs tests through
    Gradle `--debug-jvm` and attaches the debugger automatically on port 5005.
  - Engine/LSP client `workspace/executeClientCommand` server requests are
    translated into `lsp.clientCommand` events; the app opens/navigates to
    requested file locations.
- **Editor**:
  - Basic multi-cursor editing: Alt+Click adds cursors (visual markers),
    typing/Enter/Tab/Backspace/Delete apply to all cursors in one undoable
    edit using new pure `core/multicursor` with tests; Escape/click/arrows
    clear extra cursors.
  - Hover results now highlight the LSP hover range, cleared when the popup
    closes.
  - Ctrl+Click definition navigation completed.
- **Code actions**: `codeAction/resolve` for lazily resolved actions (edit
  and/or command) and `isPreferred`/`disabled` presentation in the chooser.
- **Tests and verification.** `make test` passes 109 C + 23 Java tests (132
  total); smoke clean.

## 0.23.0 — 2026-12-16

- **Second Eclipse/JDT integration wave.**
  - **Signature & completion UX**: signature-help popup now cycles overloads
    with PageUp/PageDown, stores the full formatted signature list, and keeps
    the marked active signature visible; completion/word fallbacks continue to
    coexist with local filtering.
  - **Navigation & search**: Ctrl+Click on a word jumps to its definition;
    selection ranges are used for code actions; symbol pickers accept kind
    query prefixes (`type:`, `class:`, `interface:`, `enum:`, `record:`,
    `method:`, `field:`, `package:`) via pure `core/javasource` helpers with
    tests; Search panel gained comma-separated file pattern globs (`*.java,
    *.md`) applied to both search and replace (core/search + tests).
  - **Editor**: on-type formatting now also requests on newline (`;`, `}`, `\n`);
    Line Endings LF/CRLF conversion actions; Markdown preview dialog renders
    markdown/Javadoc via `core/markdown`; smart Javadoc/comment Enter
    continuation; output console supports clickable `File.java:line` stack
    trace jumps.
  - **JAR/archive viewer**: pure `core/zip` reader (stored + deflate via zlib,
    central directory parser, size caps, tests) and a modal JAR/ZIP viewer with
    entry filter, text preview and hex dump for binary entries; opening
    `.jar`/`.zip`/`.war`/`.ear` from the tree opens the viewer. Java project
    wizard also generates `.settings/org.eclipse.jdt.core.prefs`.
  - **Keybindings editor**: `core/keymap` (defaults, clone, load/save atomic
    `~/.config/reichide/keybindings.ini`, tests) and Keyboard Shortcuts dialog
    (edit/reset/save, invalid accelerator safe) wired into app accelerators,
    menu and command palette.
  - **UX infrastructure**: toast revealer notifications (server ready, build
    and test results, conversions, copy), jdtls failure alert dialog with
    Restart/Settings shortcuts, status bar now shows Java compliance version,
    build status and test status; Output panel Clear/Copy toolbar; run
    selection-aware code actions.
- **Tests and verification.** `make test` passes 105 C + 22 Java tests (127
  total); smoke clean under Wayland env.

## 0.22.0 — 2026-12-16

- **Eclipse JDT/jdtls feature integration wave.** Reworked the editor, LSP
  bridge, engine and app around the `ECLIPSE-FEATURES.md` checklist:
  - **Navigation & symbols**: declaration/implementation/type definition,
    call/type hierarchy, peek definition/references, smart selection range,
    linked-editing range highlighting, cursor document highlights, matching
    bracket jump, breadcrumbs, Outline sidebar (filter + A→Z toggle),
    navigation back/forward/last-edit history, Open Type and Open Resource
    pickers, workspace symbol containers. Editor context menu and full command
    palette/menu/shortcut coverage.
  - **Diagnostics & Problems**: related information, diagnostic tags
    (unnecessary/deprecated rendering), source/code/quick-fix buttons from
    Problems entries, pull diagnostics and diagnostic refresh requests,
    diagnostics marker rail and tagged diagnostic spans.
  - **Completion & signature help**: `completionItem/resolve` lazy docs in the
    popup, commit characters, deprecated tags, label details, preselect
    ordering, InsertReplaceEdit support, `$/cancelRequest` cancellation of
    stale completions, `new ` constructor trigger, offline word completion
    from open editors, parameter/signature documentation and `<` trigger.
  - **Code actions & save actions**: filtered Source/Refactor/Quick Assist
    action menus, generic `workspace/executeCommand`, watcher/rename LSP
    notifications (`didChangeWatchedFiles`, `willRenameFiles`/`didRenameFiles`),
    `workspace/applyEdit` handling, format/range/on-type formatting,
    format-on-save, organize-imports-on-save, trim/final-newline/clean-up save
    actions, formatter settings/import order/compiler compliance/JDK/null
    analysis/annotation-processing preferences forwarded to jdtls.
  - **Editor visual features**: LSP folding ranges with gutter markers and
    fold/unfold, overlay inlay hints, clickable resolved code lenses, editor
    zoom, breadcrumb bar, CRLF/LF status, session restore of tabs and cursors,
    Javadoc/block comment Enter continuation, hover action buttons and
    markdown/Javadoc Pango rendering, local file history snapshots + Compare
    dialog, Trim Whitespace and Clean Up actions.
  - **Test & debug**: Tests sidebar discovers JUnit 4/5/JUnit 3 tests from core
    Java scanner and runs class/method tests via Gradle; sidebar Tasks panel
    scans TODO/FIXME/XXX/HACK/NOTE markers; Outline panel; JDI-based JDWP
    debugger in the engine (`debug.*`) with breakpoints (including simple
    conditions), exception requests, suspend/resume, step over/into/out, stack,
    locals, threads, expression evaluation and disconnect, wired to a Debug
    bottom panel with call stack, variables, evaluate, breakpoints and toolbar;
    Run/Debug Java File (`main` detection) with classpath assembly.
  - **Wizards & project info**: New Java Type (class/interface/enum/record/
    annotation with superclass/interfaces/main/constructor options), New Java
    Package, New JUnit Test Case (JUnit 5/4), New Source Folder wizards; Java
    Build Path & Dependencies dialog summarizing JRE/JDK, compliance, null
    analysis, annotation processing, source/output folders and JAR libraries.
- **New pure core modules with tests**: `markdown`, `word_completion`,
  `javasource`, `javagen`, `tasks`, `cleanup`, `diff`, `session`, `history`;
  settings schema extended with Java/save-action/editor-assistance fields.
- **Engine**: `lsp.cancelRequest`, `lsp.notify`, cancelable LSP requests,
  richer client capabilities, capability/registration/refresh event handling,
  server-settings merge, and the JDI `DebugService`.
- **Tests and verification.** `make test` passes 101 C + 22 Java tests (123
  total); smoke clean; local history/tasks/outline/tests/debug panels wired.

## 0.21.1 — 2026-12-16

- **Typing/completion responsiveness.** Once the inline completion popup is
  open, typed identifier characters filter the existing list locally inside
  `ui/editor` and no longer issue an LSP completion RPC on every keystroke;
  a fresh request is made only for a new `.` (30 ms delay) or when the popup
  was closed and an identifier pauses (180 ms delay). This removes the
  completion/didChange flood that made list updates sluggish while typing.
- **Reduced GTK churn.** Completion rows are capped at 200 (from 600),
  row visibility is changed only when it differs, popup size requests are
  only issued when the width/height actually changes, and cursor mark updates
  only reposition an already-filtered popup instead of re-running filtering.
  `core/snippet` result/cursor behavior is unchanged.
- **Tests and verification.** `make test` passes 59 C + 20 Java tests (79
  total); smoke clean; version 0.21.1.

## 0.21.0 — 2026-12-16

- **Snippet tabstop navigation (Tab / Shift+Tab).** Accepting a parameterized
  completion now starts a tracked snippet session instead of leaving the caret
  only inside the first placeholder. `Tab` advances through placeholder stops
  in tabstop order and finally places the caret at the snippet exit position
  (after the inserted semicolon), so `System.out.printl` + Enter →
  `println("");` (caret between quotes) → type `hello` → `Tab` moves after
  `;` → `Enter` continues on a new indented line. `Shift+Tab` goes back to the
  previous stop, `Escape`/mouse click/arrow navigation/new snippet ends the
  session, and TextMarks keep remaining stops aligned through edits.
- **Snippet metadata.** `core/snippet` results now expose every unique
  positive stop (`RhSnippetStop[]`, sorted by index) and the `$0`/end exit
  position (in addition to initial selection), with `GtkTextMark`-backed ranges
  created by `ui/editor` after additional import edits are applied. Varargs
  omission, type-aware literals and String-first overload ordering remain.
- **Tests and verification.** `test_snippet` now asserts stop ranges and exit
  positions (`println("");` caret 9/exit 12, `max(0, 0)` two stops/exit 9);
  `make test` passes 59 C + 20 Java tests (79 total); live-verified real jdtls:
  typing `System.out.prin` + `t`/`l` selected `println(String x)`, Enter
  inserted `println("");`, typing `hello` + Tab + Enter + `//done` + save
  produced `System.out.println("hello");` followed by `//done` on the next
  indented line. Smoke clean; version 0.21.0.

## 0.20.0 — 2026-12-16

- **Eclipse-style parameterized completion templates.** Engine now advertises
  LSP `snippetSupport` plus JDT `completion.postfix.enabled`,
  `completion.overwrite` and `edit.smartSemicolonDetection.enabled`; new pure
  `core/snippet` module expands JDT snippets (`${1:x}`, choices, nested
  placeholders, escapes, `$0`, varargs omission) into plain text plus a
  selection range, with unit tests. Method/constructor acceptance now inserts
  the full call and semicolon with type-aware placeholders: `String`/`CharSequence`
  -> `""` with caret inside the quotes, `char` -> `''`, booleans -> `false`,
  numbers -> `0`/`0.0f`/`0.0`, arrays -> `new T[0]`, references -> `null`;
  trailing varargs omitted (`printf("")` instead of `printf("", )`); no-arg
  calls place caret inside `()`. Example: accept `println(String x)` after
  typing `printl` -> `println("");` with caret between quotes; typing `hello`
  yields `println("hello");`.
- **Overload ordering.** Within an overload group a `String`-first signature is
  selected by default (e.g. `println(String x)` over `println()` /
  `println(Object)` for `System.out.printl`), while preserving server order for
  other groups. Completion range adjustment still handles extra typed prefix
  characters without duplication.
- **Smart Java typing.** Editor pair insertion for `()`, `[]`, `{}`, `""`, `''`
  with caret inside; selection wrapping; typing a closing delimiter skips over
  the matching existing one; Backspace between a matching pair deletes both;
  Enter between `{}` expands to a properly indented blank block with caret on
  the inner line. Programmatic edits remain undoable and keep LSP document sync
  intact.
- **Automatic parameter hints.** Signature-help results now have a dedicated
  in-editor overlay popup (separate from hover), auto-requested after typing
  `(` or `,` and still available on Ctrl+Shift+Space; popup persists while
  typing arguments and hides on Escape, Enter, `)` or `;`. Messages are
  formatted with the active signature/parameter marker.
- **Tests and verification.** Added `core/snippet` with 4 unit tests (total
  now 59 C + 20 Java = 79 tests); live-verified with real jdtls under X11:
  `System.out.printl` highlighted `println(String x)`, Enter produced
  `println("");` with caret between quotes, typing `hello` and saving produced
  `System.out.println("hello");`; smart typing produced `("x")` from
  `("x"` + skip over `"` / `)`; overload popup ordering verified. `make test`
  passes 59 C + 20 Java tests (79 total); smoke clean; version 0.20.0.

## 0.19.0 — 2026-12-16

- **Eclipse-style inline Java completion.** Typing `.` or identifier characters
  automatically opens a focused-free completion popup directly under the caret
  (no separate modal window, keyboard stays in the editor). Type `System.` to
  see members such as `out`, `err`, `in`, `println(...)`, `currentTimeMillis()`;
  keep typing `o` to filter to `out`; `Up`/`Down`/`PageUp`/`PageDown` move the
  highlighted row, `Enter`/`Tab` accept, `Escape` closes, and clicking a row
  accepts it. Filtering uses `core/fuzzy` over LSP `filterText`, completion
  ranges are adjusted to the current word prefix on acceptance, and stale
  responses/other tabs are ignored. `Ctrl+Space` still opens the same inline
  popup manually. Replaced the old separate completion chooser dialog.
- **Automatic hover on types/members.** Dwelling 450 ms over an identifier with
  the mouse requests `textDocument/hover` and shows the result in an in-editor
  popup (F1 still works at the caret). Hover is dismissed on pointer leave,
  whitespace movement, click, edit or key press; hover text is bounded to keep
  small panes readable. Both hover and completion popups live in a
  `GtkOverlay` inside the editor, so they never steal keyboard focus.
- **Ordered document sync for language features.** `lsp_bridge` now flushes
  pending debounced `textDocument/didChange` edits immediately and defers
  hover/completion/position requests behind the didChange response, so jdtls
  never answers completion or hover from a stale document snapshot. This fixes
  `System.` returning unrelated completions while the change debounce was still
  pending. Request ordering also applies to formatting, code actions, document
  symbols, rename, definition and references.
- **Plan/architecture.** New `RhEditorHoverFunc`/edit callbacks, completion
  overlay API, and theme classes for completion rows; build objects now depend
  on headers in `include/`. Live-verified under Wayland/X11 against real jdtls:
  typing `System.` popped the member list, typing `o` filtered to `out`,
  `Enter` accepted to `System.out` (no duplicate prefix), hovering `out` after
  jdtls ready displayed `PrintStream out` documentation, and dialogs/keyboard
  focus stayed in the editor. `make test` passes 55 C + 20 Java tests (75
  total); smoke clean; version 0.19.0.

## 0.18.1 — 2026-12-16

- **Engine startup from any working directory.** `rh_engine_default_classpath`
  now resolves the development layout (`engine-classes` + `gson` beside the
  executable's `build/` directory) relative to `/proc/self/exe`, with CWD and
  installed-layout fallbacks. Launching `build/reichide` from a desktop
  launcher, `/home/reich/projects`, or another directory no longer spawns Java
  with a missing installed jar and immediately loses the engine.
  `rh_engine_start` validates every classpath entry up front and reports the
  missing path instead of silently exiting.
- **Engine restart and pending-call cleanup.** When the Java engine exits, the
  client fails all in-flight callbacks with `Engine process exited` and lets
  the next `rh_engine_start` clear the stale exited `GSubprocess`/channel and
  start a replacement. This fixes the follow-on `Cannot start engine: Engine
  already started` / `Agent start failed: engine unavailable` loop after any
  engine exit.
- **Tests and verification.** `test_engine_client` now verifies exe-relative
  classpath discovery with `REICHIDE_ENGINE_CLASSPATH` unset and CWD changed to
  `/tmp`, and simulates a dying engine (pending ping fails cleanly, then a
  replacement engine starts and answers ping). Live-verified launching
  `build/reichide` from `/tmp` with no classpath environment: Engine status
  ready, agent spawned and listed sessions. Build objects now depend on
  `Makefile` so version-only bumps recompile with the new `RH_VERSION`.
  `make test` passes 55 C + 20 Java tests (75 total); smoke clean; version
  0.18.1.

## 0.18.0 — 2026-12-16

- **OpenCode session history and resume.** Engine `agent.listSessions` wraps
  ACP `session/list` for the active workspace, merging cursor pages (bounded,
  deduplicated) and preserving server ordering. `agent.loadSession` wraps
  `session/load` with a busy guard so a running prompt is never interrupted;
  validation errors propagate without changing the active session. The agent
  panel adds a **Sessions** button opening a fuzzy picker (title, updated
  time, current marker); choosing a session clears the transcript, sets a
  history-replay mode, and renders ACP-replayed `user_message_chunk`,
  assistant/thought/tool/plan updates. Live prompts keep their local user
  bubble, while stale async responses and updates from other sessions are
  dropped via generation tags and session-id filtering.
- **Selection-aware context attach.** **Attach context** sends the active file
  as a `resource_link` plus, when text is selected, an embedded ACP
  `resource` block containing the selection. A preceding text block names the
  project-relative file and 1-based line range (e.g. `Selected lines 4-5 from
  src/Hello.java:`); untitled selections include their line range too.
  Engine `agent.prompt` turns context entries with `text` into embedded
  `resource` blocks (with optional `mime_type`) and entries without text into
  `resource_link` blocks.
- **Richer review cards and file-write handling.** A shared tool-detail
  builder renders locations, content, bounded `-`/`+` diff excerpts from
  `oldText`/`newText` (trimming shared prefix/suffix lines) and raw input;
  permission cards now show the same review details (including diff excerpts
  and `rawInput`) before approval. `agent.file.written` refreshes the project
  tree when the path is inside the active project; clean open tabs reload
  through the editor/LSP bridge, while dirty tabs are left untouched with an
  explicit warning note.
- **Tests and verification.** Engine tests extend the fake ACP server with
  paginated `session/list`, replayed `session/load`, load errors and embedded
  context assertions; the real `opencode acp` handshake test still passes.
  Live-verified under Wayland with an isolated config and deterministic ACP
  agent: selected lines attach with line-range header and embedded resource,
  permission card shows trimmed diff and raw input, approval writes files and
  refreshes the project tree, dirty open tab warns instead of reloading, and
  Sessions lists/resumes `Fix greeting bug` with replayed transcript/title.
  `make test` passes 53 C + 20 Java tests (73 total); smoke clean; version
  0.18.0.

## 0.17.0 — 2026-12-16

- **New Folder while browsing.** `ui/file_chooser` now supports creating
  folders in the folder currently being browsed: right-click anywhere in the
  file list opens a context menu with **New Folder…**, and the footer has a
  matching **New Folder…** button. The inline prompt accepts a folder name,
  validates it through `core/fileops` (rejecting invalid/duplicate names with
  an inline error), creates the directory, rescans the current folder and
  selects the new folder. Escape cancels the prompt before closing the chooser.
- **Default workspace `~/reichide-workspace`.** `core/util` adds
  `rh_default_workspace_dir()` and `rh_ensure_default_workspace_dir()`; the
  folder is created automatically (0755) when needed. The workspace chooser
  shows an **Open Default Workspace** row with the `~/reichide-workspace`
  path (also the default widget), the file chooser's **Workspace** shortcut
  jumps there and its fallback starts there, and New Project / Open Workspace
  / Import Project defaults use it when no recent/current workspace exists.
  Settings path Browse falls back to home instead of a projects folder.
- **Tests:** `test_util` covers default workspace path calculation, creation,
  idempotent ensure and failure when a file occupies the path. Live-verified
  under Wayland: workspace chooser shows the default row/path; Open Workspace
  starts in `~/reichide-workspace`; right-click → New Folder opens the inline
  prompt, rejects `bad/name` with the inline error, creates `Playground`,
  selects it and opens it as the workspace; Open Default Workspace creates and
  opens `~/reichide-workspace`. `make test` passes 53 C + 20 Java tests (73
  total); smoke clean; version 0.17.0.

## 0.16.0 — 2026-12-16

- **Eclipse-style workspace/project model.** A workspace is a folder whose
  projects are registered in `<workspace>/.reichide/projects.ini` (`core/projects`:
  atomic load/save, relative paths for workspace-contained projects and
  absolute paths for linked external projects, active project, deterministic
  Gradle/Eclipse/Maven project discovery, duplicate/stale entry handling).
  `core/project_import` copies an existing project folder recursively into the
  workspace (preserving symlinks as links, executable bits and binary files,
  rejecting existing destinations and self-nesting, cleaning partial copies on
  failure).
- **Startup workspace chooser and switching.** New `ui/workspace_launcher`
  (Open Workspace…, New Project…, Open Project…, reopen recent workspace) is
  shown on startup when the new `general.show_startup_launcher` setting is on
  (default true, configurable in Settings → General). With it off,
  `restore_session` reopens the last workspace as before. File → Open
  Workspace… / Switch Workspace… / Open Project… / New Project… / Import
  Project… are also available from the menu, command palette and accelerators
  (`Ctrl+O`, `Ctrl+Shift+N`, `Ctrl+Alt+O`, `Ctrl+Alt+I`, `Ctrl+Alt+W`).
- **Project wizards.** `ui/new_project_dialog` validates/creates Gradle Java
  Application, Gradle Java Library and plain Eclipse-style Java projects with
  auto-suggested package, optional sample source, location picker and inline
  errors. `ui/import_project_dialog` copies an existing folder into the active
  workspace with auto-suggested project name. Sidebar project selector switches
  the active project; the project tree, Quick Open, Search/Replace, Problems,
  terminal cwd, Gradle sync/run, jdtls root and agent workspace all target the
  active project. New/opened/imported Gradle projects auto-sync; newly created
  sample Java files open automatically. Project metadata is hidden from the
  file tree/search.
- **Portal-free file chooser everywhere.** New `ui/file_chooser` replaces every
  `GtkFileDialog` use in `app.c` and `settings_dialog.c` (Open/Open File/Save
  As/Open Workspace/Open Project/folder Browsers) with a modal GTK4 chooser
  supporting directory navigation, path entry, Home/Projects/Root shortcuts,
  hidden-file toggle, filename entry and two-step Replace confirmation for
  overwrites. Works without xdg-desktop-portal.
- **Tests:** new `tests/test_projects` (discovery/order, active selection,
  atomic persistence, external paths, root-as-project, `.reichide` metadata),
  `test_project` import coverage (nested/binary/executable/symlink copy,
  overwrite/self-nesting/invalid-source errors), `test_settings`
  `show_startup_launcher` roundtrip, and `test_util` default project parent.
  Live-verified under Wayland: startup chooser, New Project wizard (created
  DemoApp, opened Main.java, auto-synced Gradle 36 tasks), jdtls ready, Open
  Project linked external folder and Gradle sync, project selector switching,
  Import Project copy + auto-sync, Open Workspace (single project root),
  custom Open/Save As chooser including Replace confirmation, and Settings
  folder Browse without portal.

## 0.15.0 — 2026-12-16

- **Embedded terminal panel** (`ui/terminal_panel`): lazily started interactive
  shell in the bottom Output/Terminal notebook (bottom panel default height
  increased so the terminal has useful rows). Rendering uses libvterm in a
  custom GTK4 widget drawn with Cairo/Pango: 256/truecolor cells, bold,
  italic, underline, strike, reverse, cursor block/outline, alternate screen,
  scrollback ring (1000 lines) with wheel scrolling and scroll-into-view on
  key input. PTY output is watched on the main loop and resized with the
  widget (TIOCSWINSZ); keyboard mapping covers printable/Unicode text,
  Ctrl/Alt modifiers, arrows/Home/End/PageUp/PageDown/Insert/Delete,
  Backspace/Tab/Enter/Escape, F1-F12 and keypad keys. Shell exit reports the
  exit code in the terminal and status line; Restart button starts a fresh
  shell in the current workspace cwd. Focus transitions suppress conflicting
  global accelerators (keeping Ctrl+` to toggle) so Ctrl+P/Ctrl+F/Ctrl+C
  reach the shell instead of menus/Quick Open.
- **PTY process layer** (`core/pty`): forkpty spawn with initial window size,
  non-blocking reads, EAGAIN-safe queued writes, resize and child-exit
  polling; integration tests cover echo/read/write, exit status 7, initial
  window size and resize.
- View menu / command palette **Toggle Terminal**, accelerator **Ctrl+`**;
  workspace switches update the terminal's stored cwd for future
  start/restart. Live-verified under Wayland: bash prompt with colors,
  `echo`, Ctrl+C interrupt of `sleep 30`, Ctrl+P history recall without
  opening Quick Open (accelerator suppression), `stty size`, `seq 1 40` with
  wheel scrollback, Restart button, and `exit` showing `[Process exited with
  code 0]`. `make test` passes 44 C + 20 Java tests; smoke clean; version
  0.15.0.

## 0.14.0 — 2026-12-15

- **Project tree file management**: right-clicking any tree row or empty
  workspace area opens a context menu with New File…, New Folder…, Rename…,
  Delete… and Refresh. New/rename use a modal name prompt with inline
  validation errors and trimmed names; new files open immediately, parent
  folders expand, and Refresh rescans while preserving expanded branches.
  Rename updates every open tab path under the file/folder (prefix-aware),
  refreshes tab titles and moves Java LSP documents to the new URI. Delete
  shows a confirmation alert (noting unsaved dirty tabs inside), removes the
  file/symlink/tree without following symlinks, closes affected tabs, and
  prints an Output summary. Symlink targets are never traversed.
- **Core file operations** (`core/fileops`): pure validated create-file
  (O_EXCL), create-dir, no-overwrite rename, recursive delete that does not
  follow symlinks, single-name validation (rejecting empty, `.`/`..`, path
  separators, control chars, invalid UTF-8), and lexical workspace containment
  helper; covered by new `tests/test_fileops` (4 tests).
- Context popover is parented to an overlay wrapper around the scrolled list
  (fixing a live GTK warning/refresh loop found during verification when a
  popover was parented directly to the GtkListBox). Live-verified under
  Wayland: created `Notes.txt` (opened automatically), created
  `src/components`, renamed open `Notes.txt` to `Renamed.txt` with tab title
  updated, and deleted it via confirmation alert (tab closed, tree refreshed,
  Output “Deleted file Renamed.txt”). `make test` passes 42 C + 20 Java tests;
  smoke clean; version 0.14.0.

## 0.13.0 — 2026-12-15

- **Saved Gradle run configurations**: new pure `core/run_configs` module owns
  an ordered list of named invocations (name/tasks/args), validates trimmed
  fields, rejects empty/duplicate names case-insensitively, supports
  add/update/remove/find/clone, and loads/saves atomically to
  `~/.config/reichide/run-configs.ini`; covered by `tests/test_run_configs`
  (CRUD/validation, save/load/malformed-file/clone, default path).
- **Run Configurations manager** (`ui/run_configs_dialog`): modal list + form
  (Name, Tasks, Gradle arguments) with New/Save/Delete, row selection
  prefilling, inline status/validation errors and Cancel/Apply semantics
  (edits are drafted locally and applied via callback).
- **Gradle menu / command palette**: added **Run Configuration…** (fuzzy picker
  over saved configurations showing tasks + args with a Manage row; opens the
  manager directly when none exist) and **Manage Run Configurations…**;
  choosing a configuration runs its tasks and args through the same
  `gradle.run` path (recording last_task/last_args for F9/Re-run).
- Live-verified under Wayland: created “Say Hello” (`hello` + `--info
  --offline`), applied to `run-configs.ini`, ran it from the Run
  Configuration picker and saw verbose `--info` output plus “Gradle build
  finished successfully”. `make test` passes 38 C + 20 Java tests; smoke
  clean; version 0.13.0.

## 0.12.0 — 2026-12-15

- **Gradle run arguments**: added pure `core/argv` shell-like tokenizer
  (whitespace, single/double quotes, backslash escapes, no shell expansion)
  with unit tests. The custom Gradle task dialog is now a clear two-field
  form — **Tasks** (e.g. `hello`, `build test`) and **Gradle arguments**
  (e.g. `--info --stacktrace -Pkey=value`) — with inline validation and an
  error style; tasks and args are tokenized separately and sent as `tasks`
  and `args` arrays to `gradle.run`, which the Tooling backend forwards to
  `BuildLauncher.withArguments` alongside tasks/offline/JVM settings.
- Added **Gradle → Run Task with Arguments…** menu and command-palette action;
  the picker’s custom row and task runs share the same path.
- Last-run command now persists both `last_task` and `last_args` in settings,
  so the chooser’s Re-run row shows the full invocation (e.g. `:hello --info`)
  and **Run Last Task (F9)** replays both tasks and arguments. Running the
  same combination avoids redundant writes.
- Engine integration test now passes `args: ["--info"]` to a real Gradle run
  and asserts verbose `--info` output plus task output. Live-verified under
  Wayland: entered `hello` + `--info --offline`, Gradle emitted verbose
  `--info` lines and finished successfully; validation kept the dialog open
  with “Enter at least one Gradle task.” when Tasks was empty; settings stored
  both `last_task` and `last_args`. `make test` passes 35 C + 20 Java tests;
  smoke clean; version 0.12.0.

## 0.11.0 — 2026-12-15

- **Persisted last Gradle task**: launching a task from the chooser or the
  custom task dialog records the full task text in settings (`[gradle]
  last_task`) and saves atomically. The task picker shows a top “Re-run:
  <task>” row (detail “Last Gradle task”), and the Gradle menu / command
  palette gain **Run Last Task** bound to **F9**; with no previous task it
  prints a hint to use Run Task. Running the same task again avoids redundant
  writes.
- Verified live under Wayland: F9 with no history printed the hint; syncing
  and running `:hello` persisted `last_task=:hello`; reopening Task chooser
  showed the 33-item list with `Re-run: :hello` first; after restarting the
  app, F9 ran `:hello` and Output ended with “Gradle build finished
  successfully”. `make test` passes 32 C + 20 Java tests; smoke clean;
  version 0.11.0.

## 0.10.0 — 2026-12-15

- **JDK discovery RPC** (`jdk.discover`, new `jdk.JdkService`): returns all
  detected JDKs/JREs with home, major, version, compiler flag and Temurin flag,
  plus `recommended_compiler` and `language_server_runtime` defaults; pure
  `summarize()` helper covered by a new Java engine test.
- **Gradle/JDK selectors in Settings**: the Gradle page now has asynchronously
  populated “Detected Gradle” and “Detected JDK” dropdowns fed by
  `gradle.discover`/`jdk.discover`. Selecting an entry fills the existing
  Gradle home / Java home path fields; Auto entries clear them; custom
  typed/browsed paths are preserved as a “Custom path” item. Dropdown changes
  and entry edits stay in sync, labels stay compact (no window growth on long
  wrapper paths), and the status line reports detected counts or discovery
  failures. Settings callbacks are generation-guarded so closing/reopening the
  dialog cannot apply stale discovery results.
- Verified live under Wayland: detected 2 Gradle installations and 4 JDK
  runtimes; choosing Gradle 9.7.1 and Temurin 21 filled the path fields;
  Apply persisted both values, reopening restored the selections, and
  switching both back to Auto cleared them in `settings.ini`.
  `make test` passes 32 C + 20 Java tests; smoke clean; version 0.10.0.

## 0.9.0 — 2026-12-15

- **Gradle task chooser**: successful `gradle.sync` responses are parsed
  recursively through multi-project children into a cached task list
  (path/name/description/group), cleared on workspace switch. Gradle → Run
  Task… now opens a fuzzy picker (`ui/quick_pick`) over discovered tasks with
  descriptions and a “Custom task…” entry for the manual task/argument dialog.
- **Auto-sync on first Run Task**: if no tasks are cached yet, Run Task
  starts a sync and presents the task picker automatically on success;
  failures leave a clear output message. In-flight syncs tag their workspace
  so a stale response after switching folders is ignored rather than
  populating the new workspace; sync status/counts report total tasks across
  projects.
- Verified live under Wayland with the demo Gradle project: Run Task from the
  command palette auto-synced, listed 31 tasks + Custom task, fuzzy `hello`
  selected `:hello`, Enter ran the build and Output ended with “Gradle build
  finished successfully”. `make test` passes 32 C + 19 Java tests; smoke
  clean; version 0.9.0.

## 0.8.0 — 2026-12-15

- **Core fuzzy matcher** (`core/fuzzy`): pure, case-insensitive Unicode
  subsequence scoring with consecutive/boundary/camelCase/basename bonuses,
  gap and path-length penalties, and prefix/exact-stem basename boosts;
  unit-tested (`tests/test_fuzzy`).
- **Reusable quick picker** (`ui/quick_pick`): modal search entry + ranked
  rows (title and dim detail) using `core/fuzzy`; Up/Down/PageUp/PageDown
  move the visible selection, Enter activates the selected/first row, Escape
  closes, and the footer shows match/item counts. Async producers can add
  items while open and drop their pointer safely via a destroy callback.
- **Quick Open** (`ui/quick_open`, Ctrl+P / File → Quick Open…): indexes the
  workspace on a GTask worker using `core/workspace` rules (hidden/ignored
  dirs skipped, symlinks and binary extensions omitted, 20k file cap),
  shows basename + relative directory, filters by name or path, and opens
  the selected file in a tab.
- **Command Palette** (Ctrl+Shift+P / View → Command Palette…): fuzzy search
  over 34 menu actions across File/Edit/View/Gradle/Java/Help with category
  details; activates the chosen application action.
- Verified live under Wayland: Quick Open listed 3 project files, `gradle`
  filtered to 2 matches, Down selected `settings.gradle`, Enter opened it;
  Command Palette filtered 34 commands, Enter on “Open Settings…” presented
  the settings dialog, and “Show Problems” switched the sidebar page.
  `make test` passes 32 C + 19 Java tests; smoke clean; version 0.8.0.

## 0.7.0 — 2026-12-15

- **Core line-editing primitives** (`core/textedit`): pure UTF-8-codepoint
  functions for toggle line comment (`//`/`#`, mixed selections only comment
  uncommented lines, blank/whitespace lines untouched), duplicate lines or
  blocks preserving columns, move selected lines up/down, and indent/outdent
  selected lines; exhaustive unit tests (`tests/test_textedit`).
- **Editor line actions**: Toggle Comment (Ctrl+/), Duplicate Line/Selection
  (Ctrl+D), Move Lines Up/Down (Alt+Up / Alt+Down), plus Tab indents a
  multiline selection and Shift+Tab outdents touched lines. All actions edit
  through undoable editor APIs, keep selection/cursor columns, and are
  available from the Edit menu; non-Java files use `#` comments.
- Verified live under Wayland: Ctrl+/ comment/uncomment, Ctrl+D duplicate,
  Alt+Up/Down reorder, multiline Tab/Shift+Tab indent/outdent saved and
  diffed on disk, with jdtls diagnostics updating live. `make test` passes
  28 C + 19 Java tests; smoke clean; version 0.7.0.

## 0.6.0 — 2026-12-15

- **Sidebar notebook**: Files / Search / Problems pages with compact tabs
  (custom notebook CSS so all three fit at default width).
- **Project-wide Search & Replace panel** (`ui/search_panel`): async search
  and replace on a GTask worker (UI never blocks), query + replace entries,
  case/regex/hidden toggles, result rows with relative `path:line:column` and
  previews that jump to the match, confirmation dialog for Replace All,
  dirty-editor guard, atomic rewrites, summary counts, changed-path callback
  that reloads clean open editors and notifies jdtls (`didChange`/`didSave`).
  Opened from Edit → Find in Files (Ctrl+Shift+F); Format Document moved to
  Alt+Shift+F so both shortcuts are unambiguous.
- **Problems panel** (`ui/problems_panel`): stores diagnostics per URI from a
  new `lsp_bridge` diagnostics callback (including unopened files), sorts by
  path/line/column, shows a count summary with severity colors and clickable
  rows that open the file at the diagnostic position. Cleared on server exit
  and workspace switch; View → Problems shows the page.
- Fixed GTask completion callbacks to read the task from `result` rather than
  `source`, caught during live verification (search had stayed “Searching…”).
- Verified live under Wayland: project search results, result jump, Replace
  All confirmation → file/editor reload + Output summary, Problems panel
  listing jdtls errors and click-to-jump. `make test`: 24 C + 19 Java tests.

## 0.5.0 — 2026-12-15

- **Core search library** (`core/search`): reusable `RhTextPattern`
  (literal/regex, case toggle, forward/backward/count/replace, `$1`/`${1}`/`\1`
  backreferences, literal replacements kept verbatim, empty matches ignored) and
  workspace search/replace walking the explorer tree (hidden/ignored dirs,
  no symlink following, binary and oversized files skipped, bounded results,
  UTF-8-safe previews, atomic file writes with changed-path reporting).
- **In-editor Find & Replace**: Ctrl+F / Ctrl+H popover with search/replace
  fields, previous/next, case `Aa` and regex `.*` toggles, live match count,
  selection prefill, Enter navigation, Replace/Replace All (single undo step),
  Escape/Ctrl+F/Ctrl+H handling inside entries, and focus return to the editor.
- **Go to Line** (Ctrl+G): validated line dialog using new editor APIs
  (`rh_editor_select_range`, line count, selection text).
- **Version fix**: `RH_VERSION` is now defined from the Makefile VERSION
  (previously `--version`/About still reported the hardcoded 0.1.0).
- Tests: new `test_search` covers pattern matching/backrefs and workspace
  search/replace sandboxing; full C + Java suite passes.

## 0.4.2 — 2026-12-15

- Fix the ACP agent chat transcript being yanked back to the bottom on every
  streaming update, which prevented scrolling up through a running chat.
  Auto-follow now applies only while the user is at the bottom; wheel/touch
  scrolling away disables it and scrolling back to the bottom re-enables it.
  New prompts and New Chat reset to auto-follow.

## 0.4.1 — 2026-12-15

- LSP diagnostics are now printed with file, 1-based line/column, severity and
  message in the Output console (in addition to squiggles), so problems remain
  readable without hovering.

## 0.4.0 — 2026-12-15

- **Java editor power**: interactive code-completion chooser with filtering,
  insertText/label/word-prefix replacement, additionalTextEdits (auto-import)
  and cursor placement; signature help popup; code-action chooser applying
  WorkspaceEdit edits or executing commands; Organize Imports via
  `java.edit.organizeImports` returning a WorkspaceEdit; document-symbol and
  workspace-symbol choosers with filtering and jump-to-symbol; Java menu,
  accelerators and Escape-to-close dialogs.
- **Workspace edit application** in `lsp_bridge`: TextEdit arrays sorted
  descending and applied to open editors (UTF-16 ↔ buffer offsets), plus
  closed files via UTF-8 byte offsets with atomic `g_file_set_contents`;
  supports `changes`, `documentChanges`, and completion `additionalTextEdits`.
  Handles formatting, rename, code actions and organize imports uniformly.
- Dialogs: workspace-symbol query form and rename form use centered vertical
  layouts that remain usable under the compositor's window sizing.
- Verified live under Wayland with real jdtls: Organize Imports removed unused
  imports in the editor buffer, completion chooser inserted `ANSWER`, document
  and workspace symbol dialogs listed and navigated symbols, code actions
  listed cursor actions. `make test`: 19 C + 19 Java tests pass.

## 0.3.0 — 2026-12-15

- **OpenCode ACP engine client** (`engine/.../agent`): `OpencodeDiscovery`
  (PATH/fixed paths/explicit path + version probe), `AcpFraming` (bounded
  newline-delimited JSON), `AcpConnection` (JSON-RPC with asynchronous
  server-request responders), and `AcpService` managing `opencode acp`:
  initialize/session/new/session/prompt/session/cancel/set_config_option,
  streaming updates, single-flight prompts, config option tracking, and
  `agent.discover|start|stop|newSession|prompt|cancel|setConfig|
  permissionRespond` RPCs with `agent.update|permission.request|
  prompt.finished|file.written|log|exited` events.
- **ACP client-side methods**: `session/request_permission` is held open for
  the UI; `fs/read_text_file` and `fs/write_text_file` are constrained to real
  paths inside the workspace (rejects symlink escapes and outside writes);
  terminal capability is advertised as unsupported and rejected cleanly.
- **Agent chat panel** (`ui/agent_panel`): streaming assistant/thought
  bubbles, tool-call cards with locations/content, plan card, permission cards
  with allow/reject/cancel buttons, model/effort/mode config popover with
  ellipsized dropdowns, token usage, command hints, multiline prompt input
  (Enter sends, Shift+Enter newline), attach-active-file context, New Chat,
  Stop, and status. Layout integrates a toggleable right-hand panel with
  wrapped empty-state label; lazy agent start on first prompt or New Chat;
  auto-approve setting; workspace switch stops the agent; agent file writes
  reload clean open editors and notify jdtls; settings changes restart it.
- **Engine fix**: Gson now serializes explicit JSON null members so ACP
  `result: null` responses are valid JSON-RPC.
- Tests: ACP framing/connection (async permission responder + notifications),
  ACP service against a scripted fake agent (permissions, fs sandbox and
  outside-write rejection, config options, new session, busy/cancel/stop) and
  real `opencode acp` handshake/config test. `make test`: 19 C + 19 Java tests
  (38 total).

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
