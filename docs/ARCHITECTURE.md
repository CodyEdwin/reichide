# Architecture

## Processes

```
reichide (C, GTK4)  ── stdio JSON-RPC lines ──  java reichide-engine
  ui/ editor/tree/settings/theme                    protocol/ dispatcher
  core/ util/settings/workspace/syntax/textedit/fuzzy/argv/run_configs/fileops/
        project/projects/pty
                                                    gradle/ (isolated Tooling loader)
  engine/ client (GIOChannel watch, no threads)     lsp/ (jdtls)  agent/ (opencode ACP)
                                                                 │
                                                    Gradle Tooling API daemon
                                                    jdtls (LSP over stdio, Content-Length)
                                                    opencode acp (ACP over stdio)
```

- The UI process never blocks on Gradle/LSP/ACP: the engine is a child process;
  requests carry ids, responses correlate by id, server events carry
  `{"event":"...","data":{...}}`. The C client watches the child's stdout fd in
  the GTK main loop (no worker threads in the UI process).
- The Java engine keeps only small protocol/Gradle-facade classes on its own
  classpath (gson + engine classes). The Gradle Tooling API implementation
  (`gradle.tooling.ToolingGradleBackend`) is loaded by `BackendLoader` in a
  child-first class loader whose URLs are the engine code source plus the
  selected Gradle installation's `lib/*.jar` and `lib/plugins/*.jar`. This
  keeps startup independent of Gradle and avoids bundling Gradle jars.
- jdtls and opencode are external system installations discovered at runtime
  (settings override), never bundled. Their child processes are owned by the
  engine and use stdio protocols (LSP Content-Length frames; ACP JSON-RPC).

## C packages

| Package | Files | Responsibility |
| --- | --- | --- |
| `core` | util, settings, workspace, syntax, textpos, search, textedit, fuzzy, argv, run_configs, fileops, project, projects, pty, snippet, markdown, word_completion, javasource, javagen, tasks, cleanup, diff, session, history, keymap, zip, multicursor, junit_results, templates | pure GLib/OS modules; no GTK; unit/integration-tested |
| `engine` | engine.c | spawn/restart Java engine (exe-relative dev classpath, entry validation), line framing, pending response table with exit failure, event dispatch |
| `ui` | theme, editor, project_tree, project_selector, file_chooser, workspace_launcher, new_project_dialog, new_java_dialog, keybindings_dialog, jar_viewer, import_project_dialog, terminal_panel, settings_dialog, run_configs_dialog, find_replace, search_panel, problems_panel, outline_panel, tasks_panel, tests_panel, debug_panel, diff_dialog, quick_pick, quick_open, lsp_bridge, agent_panel, app | GTK4 widgets, controller, project/workspace UI, tree actions, terminal, find/search/problems/outline/tasks/tests/debug views, compare dialog, Java wizards, quick-pick/run-configs/LSP/ACP glue, folding/inlay/code-lens overlays, in-editor completion/hover popups |

All public C types are opaque structs (`Rh*`) with explicit ownership in
headers. `ui/app.c` owns the window, tabs (`RhEditorTab`), settings, project
registry (`RhProjectList` for the workspace + canonical active project path),
project selector/tree, cached Gradle task list (`RhGradleTask`, populated from
`gradle.sync`), settings-dialog handle and discovery results, and engine; tabs
own their `RhEditor`; `RhProjectTree` takes ownership of the scanned `RhNode`
tree. The workspace root stays in `self->workspace`; `project_root(self)` is
the active project or the workspace root when no project is registered, and
all project-scoped services (Gradle, jdtls, tree, search/problems, Quick Open,
terminal cwd, agent workspace, file-operation containment) use it.

## Java packages

| Package | Responsibility |
| --- | --- |
| `protocol` | JSON-RPC codec, Dispatcher (worker pool), EventSink, StdioEventSink |
| `util` | Gson configuration/defensive accessors, Argv tokenizer, LineOutputStream |
| `gradle` | GradleDiscovery (pure), GradleInstallation, GradleService facade, BackendLoader, GradleBackend |
| `gradle.tooling` | Tooling API implementation (sync/run/cancel, streaming output) |
| `jdk` | JdkDiscovery, JdkService (`jdk.discover` RPC): full JDK vs JRE classification, Temurin preference, compiler/newest runtime selection and serialization |
| `lsp` | jdtls discovery, Content-Length framing, LspConnection JSON-RPC (including cancellable requests), LspService lifecycle/document sync/generic request/settings/refresh/capabilities |
| `debug` | DebugService: JDI CommandLineLaunch debugger (deferred conditional breakpoints, exception requests, suspend/resume/step, stack/variables/evaluate/threads, output streaming) |
| `agent` | OpencodeDiscovery, AcpFraming, AcpConnection (async responders), AcpService (new/list/load sessions, prompt/cancel/config/permissions/fs sandbox) |

## Data formats

- Settings: `~/.config/reichide/settings.ini` (GKeyFile groups `general`,
  `editor`, `gradle`, `agent`, `jdtls`, `window`), written atomically;
  `gradle.last_task` and `gradle.last_args` remember the last launched task
  and extra Gradle arguments for F9 / Re-run; `general.show_startup_launcher`
  (default true) controls the startup workspace chooser.
- Workspace projects: `<workspace>/.reichide/projects.ini` (GKeyFile `[meta]`
  version/active and `[projects]` count/pathN), written atomically; relative
  paths for projects inside the workspace, absolute paths for linked external
  project folders. `.reichide` is hidden from the tree/search like other
  ignored metadata directories. The default workspace folder is
  `~/reichide-workspace` (`core/util` helpers), created on demand and offered
  by the workspace chooser, the file chooser Workspace shortcut and new-project
  defaults.
- Run configurations: `~/.config/reichide/run-configs.ini` (`[meta] count`,
  `[configN]` name/tasks/args groups), written atomically by core/run_configs.
- Engine protocol: `docs/PROTOCOL.md` (one compact JSON object per line).
- Workspace chooser/wizards and `ui/file_chooser` are pure GTK4 modal windows;
  no xdg-desktop-portal FileChooser dependency (the custom chooser handles
  folder/open/save modes, navigation, path entry, hidden toggle, right-click
  New Folder creation with inline validation, and replace confirmation).
- Editor language UI: `ui/editor` wraps its gutter + scrolled text view in a
  `GtkOverlay`; inline completion rows, hover cards and signature hint cards
  are plain overlay children (keyboard focus never leaves the text view).
  Completion requests are debounced/auto-triggered on `.` or identifier
  characters, filtered with `core/fuzzy`, expanded from JDT snippets with
  type-aware defaults in `core/snippet`, and `lsp_bridge` flushes debounced
  `didChange` edits immediately and queues dependent LSP requests behind the
  didChange response. Accepted snippet templates start an editor tabstop
  session backed by GtkTextMark ranges (`RhSnippetStop[]` + `exit_pos`);
  Tab/Shift+Tab navigate placeholders and finally the exit after `);`.
  While the popup is open, identifier typing filters rows locally (no
  per-keystroke LSP request); new server requests occur only on `.` or when
  closed after a typing pause, and rows are capped at 200.
  Editor smart typing inserts matching bracket/quote pairs, skips closing
  delimiters, pairs backspace and indents `{}` on Enter.
- Agent: `opencode acp` child owned by `AcpService`; saved sessions are listed
  with ACP `session/list` (cursor pages merged in the engine) and resumed with
  `session/load`, whose replayed updates render into a cleared UI transcript;
  opencode owns persistent session storage. Prompts carry file links and, for
  selected text, embedded ACP `resource` blocks with a line-range text header.
- jdtls workspace data: `~/.cache/reichide/jdtls/<sha256(workspace)[0:16]>`;
  jdtls runs on the newest installed runtime (Temurin 25) with project
  `JAVA_HOME`/runtimes set to the full compiler JDK (Temurin 21). opencode uses its own
  `~/.config/opencode` / `~/.local/share/opencode`.
