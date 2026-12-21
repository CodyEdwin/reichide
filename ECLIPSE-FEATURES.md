# Eclipse JDT / JDT LS Features

A reference of features provided by Eclipse's Java Development Tools (JDT) and
Eclipse JDT Language Server (jdtls) that can be surfaced in ReichIDE through
its LSP client. Organized by area, with the relevant LSP method/feature in
parentheses where applicable, so each item can be mapped to UI and engine work.

Legend: **[ ]** not yet integrated · **[~]** partial · **[x]** integrated in
ReichIDE (as of 0.35.0).

---

## 1. Lifecycle & Project Configuration (LSP core)

- [x] Server discovery, startup, restart, shutdown (`initialize`, `shutdown`, `exit`)
- [x] Workspace folders / multi-root support (`workspace/didChangeWorkspaceFolders`)
- [x] Document lifecycle sync (`textDocument/didOpen`, `didChange`, `didClose`, `didSave`)
- [x] Incremental document sync (UTF-16 ranges) and full sync fallback
- [x] Configuration querying (`workspace/configuration`) — editor preferences, formatting options
- [~] Dynamic capability/registration handling (`client/registerCapability`, `unregisterCapability`)
- [x] Workspace service status (`language/status`, `language/actionableNotification`)
- [x] Project import/update notifications and progress reporting (`$/progress`, `window/workDoneProgress/create`)
- [x] Gradle classpath/source-root handoff (via jdtls project initialization options)
- [~] Annotation processing configuration (`java.project.annotationProcessing` / compiler preferences)
- [x] Source/target Java version and compliance configuration
- [x] Multiple JDK/runtime configuration per project (`java.configuration.runtimes`)
- [x] Inlay hints toggle and refresh (`workspace/inlayHint/refresh`)
- [x] Semantic tokens refresh (`workspace/semanticTokens/refresh`)
- [x] Code lens refresh (`workspace/codeLens/refresh`)
- [x] Diagnostics refresh and workspace pull diagnostics (`textDocument/diagnostic`)

## 2. Editing & Smart Typing

- [x] Syntax highlighting (fallback regex highlighting without jdtls)
- [x] Semantic highlighting (`textDocument/semanticTokens/full`, delta support optional)
- [x] Auto-closing brackets and quotes (`() [] {} "" ''`)
- [x] Selection wrapping with delimiter pairs
- [x] Closing-delimiter skip on typing
- [x] Paired backspace for empty delimiter pairs
- [x] Smart brace Enter with indentation
- [x] On-type formatting (`textDocument/onTypeFormatting`: `;`, `}`, newline)
- [x] Auto-indentation for comments/Javadoc (`/*`, `*`)
- [~] Toggle block/line comment and Javadoc comment generation (`/**` + Enter)
- [x] Import statement auto-insertion / quick fix imports while typing
- [x] Unused import cleanup on save
- [x] Format-on-save and organize-imports-on-save
- [~] Auto-insert semicolon/braces options
- [~] "Smart semicolon" at line end / outside parens
- [x] Surround-with templates and selection templates
- [x] Word completion from open editors (fallback completion)
- [ ] Spell-check / typo quick fixes (Eclipse built-in, outside jdtls)
- [~] Move/rename file updates and package declaration fixes on drag-drop

## 3. Code Completion

- [x] Triggered member completion on `.` (`.triggerCharacters`)
- [x] Identifier completion while typing with debouncing
- [x] Manual completion (`Ctrl+Space`)
- [x] Fuzzy filtering, keyboard/mouse acceptance
- [x] Completion item kinds icons/labels and detail text
- [x] Parameterized completion templates / snippets (`insertTextFormat: Snippet`)
- [x] Type-aware argument defaults and varargs handling
- [x] Overload ordering (String-first heuristic)
- [x] Postfix completion templates (`.var`, `.try`, `if`, `for`, etc.)
- [x] Tab/Shift+Tab snippet placeholder navigation and exit position
- [x] Full JDT completion lists: `resolve`-based documentation and additional edits
- [x] Completion `additionalTextEdits` (auto-import insertion) — must apply atomically
- [x] Completion commit characters (`.`, `(`, `;`, `=`)
- [~] Lazy/full completion option and match ranking (`sortText`, `filterText`)
- [x] Completion item tags: deprecated, opaque, low priority
- [x] Label details (parameter list, declaring type, return type)
- [x] Preselect/`insertReplaceEdit` handling for prefix ranges
- [x] Completion request cancellation (`$/cancelRequest`) on every keystroke
- [x] Javadoc in completion popup (`completionItem/resolve` lazily)
- [x] Constructor completion (`new ` trigger) and override/implementation completions
- [x] Guess method arguments ("Guess Method Arguments" content assist setting)
- [x] Local variable and field name suggestions (`name`/`newName` proposals)
- [x] Template variable resolution (date, user, enclosing type)

## 4. Signature Help

- [x] Automatic signature help on `(` and `,`
- [x] Manual signature help (`Ctrl+Shift+Space`)
- [x] Signature hint overlay with active parameter tracking
- [x] Overload cycling within signature help UI
- [x] Full parameter documentation from server (`signatureHelp/resolve`)
- [x] Trigger on `<` for generic methods and constructors
- [x] Active parameter tracking from (`activeParameter`/server context)
- [~] Retrigger on closing paren / argument editing

## 5. Hover & Documentation

- [x] Mouse-dwell automatic hover popup
- [x] Marker hover (F1)
- [x] Markdown/plaintext hover rendering with code blocks
- [x] Hover contents actions: Go to Definition, Open Declaration
- [x] Javadoc rendering polish (links, `@param`, `@see`, HTML)
- [x] Hover range highlighting / modifier-click navigation (`Ctrl+Click`)
- [x] Quick documentation for signature help and completion resolve

## 6. Navigation

- [x] Go to Definition (`F12`, `textDocument/definition`)
- [x] Find References (`Shift+F12`, `textDocument/references`, include declaration toggle)
- [x] Go to Declaration / Go to Implementation (`textDocument/implementation`, type implementation)
- [x] Go to Type Definition / Type Hierarchy (subtypes/supertypes)
- [x] Call Hierarchy (incoming/outgoing calls, `callHierarchy/*`)
- [~] Type Hierarchy view (`typeHierarchy/*`)
- [~] Go to Super Method / Override navigation
- [x] Peek Definition and Peek References inline
- [x] Go to Symbol in File (`Ctrl+Shift+L`, document symbols) — existing chooser
- [x] Breadcrumb bar showing enclosing type/method
- [x] Editor outline / Structure view with sorting/filtering
- [x] Go to Matching Bracket and matching bracket highlight (editor-level)
- [~] Bookmarks/markers and task tags (`TODO`, `FIXME`)
- [x] Navigation history (back/forward, last edit location)
- [x] Open Type (`Ctrl+Shift+T`) and Open Resource (`Ctrl+Shift+R`) across workspace
- [x] Find in Path replaced by Search panel — add file type filters/scope

## 7. Symbols & Indexing

- [x] Document symbols (`textDocument/documentSymbol`) picker
- [x] Workspace symbols (`workspace/symbol`) picker
- [~] Workspace symbol resolve (location lazily) and `containerName` grouping
- [x] Symbol kind filtering and query syntax (`type:`, `method:`)
- [x] Project-wide Java index persistence (jdtls handles its own index cache)
- [~] Search for references in JARs / source attachments
- [x] "Open Implementation" for interfaces and abstract methods

## 8. Diagnostics & Problem Reporting

- [x] Publish diagnostics (`textDocument/publishDiagnostics`) for open and unopened files
- [x] Problems panel sorted by file/line; click to jump
- [x] Severity-colored diagnostics (error/warning/info/hint)
- [x] Diagnostic ranges/squiggles in editor
- [x] Problem count in status bar (via problems panel/indicator)
- [x] Diagnostic related information links (`relatedInformation`)
- [x] Diagnostic tags: unnecessary (fade/Quick Fix remove), deprecated (strikethrough)
- [x] Diagnostic code and code actions directly from Problems entry
- [x] Pull diagnostics (`textDocument/diagnostic`, `workspace/diagnostic`)
- [x] Duplicate/conflicting import and unresolved type quick fixes from Problems
- [x] Project build path errors surfaced as workspace diagnostics
- [x] Task markers / Eclipse problem categories and filters
- [x] Error hover with source/code and quick fix links

## 9. Code Actions & Quick Fixes

- [x] Code actions on cursor (`Ctrl+.`, `textDocument/codeAction`)
- [x] Workspace edits applied to open editors and closed files
- [x] Code actions on diagnostic range and selection range
- [x] Code action kinds: `quickfix`, `refactor`, `source`, `quickassist`
- [x] Quick Fix on Problems panel items and diagnostic hover links
- [x] `codeAction/resolve` for lazily computed edit/documentation
- [x] Code action command execution (`workspace/executeCommand`)
- [~] "Source Action" submenu: Organize Imports, Generate Getters/Setters,
      Generate `toString()`, `equals()`/`hashCode()`, Constructors, Override Methods,
      Delegate Methods, Generate Constructor using Fields, Add Javadoc
- [~] "Refactor" submenu: Rename, Move, Extract Method, Extract Local Variable,
      Extract Constant, Extract Field, Extract Interface, Inline, Change Signature,
      Introduce Parameter, Convert Anonymous Class to Lambda, Pull Up/Push Down
- [~] "Quick Assist" submenu: Assign to new local/field, join/split variable
      declaration, add/remove modifiers, flip comparison, invert condition
- [x] Suppress warnings / add `@SuppressWarnings`
- [x] Convert to enhanced for loop / switch expression / lambda
- [~] Generate missing methods / create type / create package declarations
- [x] Import/remove unused imports quick fix
- [x] Add missing `throws` / catch clause / `try-with-resources`
- [x] Code action `isPreferred` highlighting and disabled reason handling
- [x] Show source-only actions on Save (`source.organizeImports`, `source.fixAll`)

## 10. Refactoring (LSP Workspace Edits)

- [x] Rename symbol (`F2`, `textDocument/rename`, `prepareRename`)
- [~] Rename file/package/type with references (linked rename)
- [~] Rename with preview/conflict checking
- [~] Move type/member to another package/file
- [x] Extract method/variable/constant/field/interface
- [x] Inline variable/method
- [x] Change method signature (parameters, exceptions, return type)
- [x] Undoable multi-file refactorings as a single atomic operation
- [x] Refactoring preview dialog (changed files + diff)
- [x] Workspace edit version checks and stale-document handling for closed files

## 11. Formatting

- [x] Format document (`Alt+Shift+F`, `textDocument/formatting`)
- [x] Format selection/range (`textDocument/rangeFormatting`)
- [~] Format on type (`textDocument/onTypeFormatting`)
- [x] Format on save (configurable per workspace)
- [x] Eclipse formatter profiles (`java.format.settings.url`, profile name)
      and import from Eclipse `.epf`/XML formatter settings
- [~] Line wrapping, indentation, blank lines, brace style, comment formatting options
- [x] Organize imports (`Shift+Alt+O`, `source.organizeImports`) — exists as code action
- [x] Clean Up (`source.cleanUp`) on save with selectable clean-up profile
- [~] Sort members (`source.sortMembers`) and sort imports order
- [~] Add/remove `final` modifiers, `this.` qualifier, `@Override`, `@Nullable`
- [x] Fix indentation and trim trailing whitespace (editor-level)
- [~] Format edited lines only / save actions

## 12. Editor Support & Views

- [x] Tabs, dirty tracking, atomic save, undo/redo
- [x] Line numbers, current-line highlight, bracket highlight
- [x] Go to line, in-file find/replace with regex, project search/replace
- [x] Toggle comment, duplicate line/selection, move lines, indent/outdent selection
- [x] Project tree with new file/folder/rename/delete/refresh
- [x] Quick Open files and Command Palette
- [x] Code folding (folding ranges `textDocument/foldingRange`) with fold gutter
- [x] Inlay hints (`textDocument/inlayHint`: parameter names, inferred types)
- [x] Code lens (`textDocument/codeLens`: references, implementations, run/debug)
- [~] Code minings (Eclipse: references, implementations, parameter names)
- [x] Selection range expansion (`textDocument/selectionRange`, smart select)
- [~] Linked editing ranges (`textDocument/linkedEditingRange`)
- [x] Document highlight occurrences (`textDocument/documentHighlight`)
- [x] Folding structure-aware vs indentation-based (comments, imports, regions)
- [~] Multi-cursor editing and rectangular selection (Alt+Click, typing/delete/Enter/Tab across cursors, Ctrl+Alt+↑/↓ column cursors; drag rectangle pending)
- [x] Compare editor (diff two files/versions) and local history
- [~] Binary/source attachment viewer for JAR entries
- [x] Markdown/Javadoc preview for `README.md` and docs
- [~] Editor zoom/font controls, word wrap toggle, whitespace rendering
- [~] Encoding/EOL controls in status bar (UTF-8, LF/CRLF)
- [x] Session restore of open tabs and cursor positions
- [~] Marker bar/overview ruler for errors, warnings, search matches
- [ ] Spell checking (Eclipse has built-in spell check; editor-level)

## 13. Build Path, Dependencies & JARs

- [~] Source folders, output folders, excluded patterns
- [~] Libraries: JARs, class folders, external annotations, source attachments
- [ ] Modulepath/classpath distinction (JPMS) and `module-info.java` support
- [ ] Project references and composite builds
- [x] Dependency view (Gradle configurations -> classpath) with resolved versions
- [ ] Attach/download sources and Javadoc from Gradle/Maven (`sources`/`javadoc` jars)
- [~] Java Build Path editor / problems for missing types and wrong classpath
- [~] Annotation processing factories and generated source folders
- [ ] Access rules / forbidden references enforcement
- [ ] Multi-release JAR handling
- [~] Project facets and runtime library (JRE System Library) display

## 14. Java Project Model & Wizards

- [x] Workspace chooser and project import/open/new project wizards (basic)
- [x] New Java Package / Class / Interface / Enum / Record / Annotation wizards
      with signature generation (constructors, main, superclass, interfaces)
- [~] New Source Folder / New JUnit Test Case / New Gradle build file wizards (source folder + JUnit done; Gradle file wizard pending)
- [~] Project properties: compiler compliance, source/target, encoding,
      formatter, save actions, code style
- [~] Package Explorer grouping (packages, source folders, libraries, projects)
- [~] Working sets and project filters
- [x] Convert project to Gradle/Maven or add nature (`org.eclipse.jdt.core.javanature`)
- [~] `.classpath` / `.project` / `org.eclipse.jdt.core.prefs` compatibility
- [~] Javadoc location configuration

## 15. Testing (JUnit)

- [x] JUnit 4/5 test discovery and test view (tree of suites/cases)
- [~] Run test/class/package/project from editor gutter, outline, explorer
- [x] Redirect JUnit output to console with clickable stack traces
- [x] Test failure diff view (expected vs actual) and re-run failed tests
- [x] Debug failing test (JDWP) and code lens "Run | Debug" above test methods
- [ ] jdtls test support requests (`vscode.java.test.*` / `java.test.*` commands)
- [~] Test source folders and classpath separation

## 16. Running, Debugging & Launch

- [x] Gradle task discovery/run with streaming output, cancel, arguments, configs
- [x] Java run configurations (main class, program args, VM args, JRE, env,
      working directory, per-launch and shared configs)
- [x] Run/Debug current file (main method detection)
- [~] JDWP debugger: breakpoints (line, method, exception, conditional),
      suspend/resume/step over/into/out, call stack, variables view, watches,
      evaluate expression, threads, hot code replace, drop to frame
- [~] Hit count and breakpoint actions/conditions
- [x] Debug configs persisted alongside Gradle run configurations
- [~] Launch error reporting and console hyperlinks to stack trace lines
- [~] Run history and re-run last launch
- [x] Remote JVM attach (`-agentlib:jdwp` attach configs)
- [ ] jdtls launch delegate integration for delegated run/debug

## 17. jdtls-Specific LSP Extras & Commands

- [~] `workspace/executeCommand` support for JDT delegate commands:
      - `java.apply.workspaceEdit`
      - `java.action.*` (generate constructors/getters/setters/delegate/override,
        organize imports, generate delegate methods, etc.)
      - `java.project.updateSourceFolders`, `java.project.refreshLibraries`
      - `java.project.jarFileContent`, `java.project.isTestFile`
      - `java.project.getClasspaths`, `java.project.getSourcePaths`
      - `java.project.listSourcePaths`, `java.project.resolveSourceAttachment`
      - `java.project.resolveJavadoc`, `java.project.resolveStackTraceLocation`
      - `java.project.getProjectDependencies`, `java.project.updateClasspath`
- [x] `workspace/executeClientCommand` handling (e.g. `OpenFile`, `OpenLocation`,
      `GoToLocation`, `RunJava`, `DebugJava`, `OpenJavaDoc`, `ShowReferences`)
- [~] jdtls progress notifications and "Importing projects" / "Building" status
- [x] `java.project.import` command on workspace load and Gradle sync
- [~] jdtls delegate command parameter validation and error surfacing
- [x] `textDocument/inlayHint` resolve and refresh
- [x] `workspace/symbol` include container info
- [x] jdtls preferences forwarded from ReichIDE settings (save actions,
      formatter URL/profile, import order, compiler null analysis, etc.)
- [x] JDT LS JDK runtime selection (JDK 21 project runtime, JDK 25 server runtime)
- [x] JDT LS workspace index location management (`~/.cache/reichide/jdtls`)
- [x] Rename/delete/refresh file notifications to jdtls (didChangeWatchedFiles)
- [x] `workspace/willRenameFiles` / `workspace/didRenameFiles` for file renames
- [~] Null analysis / annotation-based null checking (`java.compiler.null.*`)

## 18. Search & Refactoring Utilities

- [~] Java Search (types, methods, fields, constructors) with scopes
      (workspace/project/source/working set) and reference/declaration filters
- [~] Call hierarchy integration with search results
- [~] Replace occurrences in file/project with server-validated renames
- [x] Occurrence highlighting while cursor is on a symbol
- [x] File type filters, regex, case, whole-word toggles (search panel has basics)
- [~] Search in JARs / source attachments

## 19. Quick Fixes & Save Actions (Eclipse Classics)

- [~] Save actions: format source, organize imports, add missing `@Override`/
      `@Nullable`, remove unused imports, add `final`, remove trailing whitespace,
      correct indentation, add/remove `this.` qualifier
- [~] Clean-up profiles and "Clean Up" on selection
- [~] Generate Javadoc comments and "New Javadoc" tags
- [~] Add `@SuppressWarnings` with selectable warnings
- [x] Organize import order (e.g. `java`, `javax`, `org`, `com`)
- [x] Remove unused private members / imports
- [x] Convert local variable to field/constant, promote to interface
- [x] Generate hashCode/equals/toString/getters/setters/constructors
- [x] Override/implement methods from superclass/interface

## 20. UI/UX & Integration Polish

- [x] Editor navigation actions and shortcuts for every integrated LSP feature
- [x] Command palette entries for all new refactorings, source actions, tests
- [x] Keybinding editor exposing Java/Eclipse-like default keybindings
- [x] Configurable completion popup behavior, hover delay, signature hints
- [x] Status bar items: Java version, JDT status, build status, test status
- [x] Notification/toast infrastructure for jdtls progress and errors
- [x] Error dialogs when jdtls is missing/fails with restart/settings shortcuts
- [~] Output/Log view (Gradle, jdtls, engine, tests) with tabs and clear/copy
- [x] Debug/Test/Outline views integrated with sidebar notebook
- [x] Context menus in editor (Go to Definition, References, Rename, Source,
      Refactor, Run, Debug, Open Javadoc, Find Occurrences)
- [~] Multi-root workspace and per-project jdtls workspace data
- [ ] Remote/SSH or container target support (optional; jdtls over stdio)

---

## Priority Checklist for ReichIDE Integration

High-value next steps (already aligned with ReichIDE's existing LSP bridge):

1. **Workspace edits completeness**: apply `additionalTextEdits` from completion
   (auto-import) and diagnostic quick fixes; support `workspace/executeCommand`.
2. **Diagnostics UX**: related information, code actions from Problems panel,
   diagnostic tags (unnecessary/deprecated), pull diagnostics.
3. **Navigation**: implementation/type definition, call hierarchy, type hierarchy,
   peek definitions, breadcrumbs, document highlight occurrences.
4. **Refactoring/Source Actions**: full code action menu (extract, inline, move,
   generate getters/setters/constructors/toString, override/implement, change
   signature) with workspace-edit preview and undo.
5. **Formatting & Save Actions**: range formatting, format on save, organize
   imports on save, Eclipse formatter profile import.
6. **Testing & Debugging**: JUnit run/debug from gutter and Test view; JDWP
   debugger with breakpoints, stack, variables, watches, evaluate; Java main run.
7. **Editor visualization**: folding ranges, inlay hints, code lens, diagnostic
   marker rail, outline view, breadcrumbs.
8. **Project model**: full Java Build Path/dependency/source attachment view,
   compiler compliance and JDK runtime settings, annotation processing.
9. **Workflow**: New Java type/package/JUnit wizards, Open Type/Resource,
   task tags/TODOs, compare/local history.
