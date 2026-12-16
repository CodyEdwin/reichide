# Engine protocol (line JSON-RPC)

One UTF-8 JSON object per line on stdin/stdout; stdout is protocol-only,
stderr is logs. Requests from UI:

```json
{"jsonrpc":"2.0","id":1,"method":"gradle.sync","params":{"workspace":"/path"}}
```

Responses:

```json
{"jsonrpc":"2.0","id":1,"result":{...}}
{"jsonrpc":"2.0","id":1,"error":{"code":-32602,"message":"..."}}
```

Server events:

```json
{"jsonrpc":"2.0","event":"gradle.output","data":{"stream":"stdout","line":"..."}}
```

## Methods (0.3.0)

- `ping` → `{pong:true, engine_version}`
- `engine.info` → runtime/Java info + discovered Gradle installations
- `gradle.discover` (`gradle_home?`) → `{installations:[{home,version,source}]}`
- `gradle.sync` (`workspace`, `gradle_home?`, `java_home?`, `offline?`, `jvm_args?`, `args?:[]`, `gradle_user_home?`)
  → `{workspace, gradle:{home,version,user_home}, java:{home,jvm_arguments}, project:{name,path,description,project_dir,build_dir,tasks:[...],children:[...]}}`
- `gradle.run` (`workspace`, `tasks:[...]`, same optional params) → `{started:true}` then events:
  - `gradle.build.started` `{workspace, tasks}`
  - `gradle.output` `{stream:"stdout"|"stderr", line}`
  - `gradle.build.finished` `{workspace, success, cancelled, message}`
- `gradle.cancel` → `{cancelling:true|false}`

### Language server (jdtls, 0.2.0)

- `lsp.discover` (`jdtls_path?`) → `{arch, installations:[{home,config_dir,launcher_jar,version,source}]}`
- `lsp.start` (`workspace`, `jdtls_path?`, `java_home?`, `project_java_home?`, `data_dir?`, `heap_mb?`, `restart?`, `settings?`)
  → `{workspace, root_uri, java_home, jdtls:{...}, data_dir, capabilities, semantic_tokens_legend}`
  Starts/reuses the single jdtls process; `restart:true` forces a restart.
- `lsp.stop` → `{stopped:boolean}`
- `lsp.didOpen` (`uri`, `text`, `languageId?`, `version?`) → `{ok:true}`
- `lsp.didChange` (`uri`, `version`, `text`) → `{ok:true}` (full-text sync)
- `lsp.didSave` (`uri`, `text?`) → `{ok:true}`
- `lsp.didClose` (`uri`) → `{ok:true}`
- `lsp.request` (`method`, `params?`, `timeout_ms?`, `cancel_key?`) → raw LSP result/error
  (with `cancel_key`, a newer request using the same key cancels the previous one)
- `lsp.cancelRequest` (`cancel_key`) → `{cancelled:boolean}` (sends `$/cancelRequest`)
- `lsp.configure` (`settings`) → merge settings into jdtls and notify didChangeConfiguration
- `lsp.notify` (`method`, `params?`) → forward arbitrary LSP notification (e.g. `workspace/didRenameFiles`)
- `lsp.didChangeWatchedFiles` (`changes:[{uri,type}]`) → forward file watcher events
- Events: `lsp.status {type,message}`, `lsp.progress {token,value}`,
  `lsp.diagnostics {uri,version?,diagnostics:[...]}`, `lsp.log {level,message}`,
  `lsp.applyEdit {edit}` (server workspace/applyEdit), `lsp.refresh {method}`
  (semantic tokens/inlay hints/code lens/diagnostic refresh requests),
  `lsp.capabilities {method,registrations?}`, `lsp.actionable {type,message}`,
  `lsp.clientCommand {command,arguments,...}` (server workspace/executeClientCommand),
  `lsp.exited {message}`.

### JDWP debugger (0.22.0)
- `debug.launch` (`workspace`, `main_class`, `classpath?` array/string,
  `args?`, `vm_args?`, `java_home?`) → `{started:true,main_class}`
- `debug.attach` (`host?`, `port`, `resume?` default true) → `{started:true,attached:true,host,port}`
- `debug.setBreakpoint` (`class_name`, `line`, `condition?`) → `{ok,id,class_name,line}`
- `debug.removeBreakpoint` (`id?` or `class_name`+`line`) → `{ok,removed}`
- `debug.listBreakpoints` → `{ok,breakpoints:[{id,class_name,line,installed,hit_count}]}`
- `debug.setExceptionBreakpoint` (`enabled?`, `caught?`, `uncaught?`) → `{ok}`
- `debug.resume` / `debug.suspend` / `debug.disconnect` → `{ok,...}`
- `debug.step` (`kind`: `over|into|out|min`) → `{ok}`
- `debug.stack` → `{ok,stack:[{index,class_name,method,file,line}]}`
- `debug.variables` (`frame?`) → `{ok,variables:[{name,type,value}]}`
- `debug.threads` → `{ok,threads:[{id,name,status}]}`
- `debug.evaluate` (`expression`, `frame?`) → `{ok,value,type}`
- Events: `debug.started {started,main_class}`, `debug.output {stream,line}`,
  `debug.suspended {reason,file,line,thread_id?,thread_name?,breakpoint?,stack,variables}`,
  `debug.exception {exception,...}`, `debug.terminated {exit_code}`.

jdtls runs on the newest installed runtime (Temurin 25); `JAVA_HOME`, `PATH`
and `java.configuration.runtimes` for Gradle/projects use the best full
compiler JDK (Temurin 21).

### OpenCode ACP agent (0.3.0)

- `agent.discover` (`opencode_binary?`) → `{found, installations?:[{path,version,source}], opencode?:{...}}`
- `agent.start` (`workspace`, `opencode_binary?`, `model?`, `mode?`, `restart?`)
  → `{workspace, opencode:{...}, session_id, config_options:[...],
  protocol_version, agent_capabilities?, auth_methods?, prompt_in_flight}`
  Starts `opencode acp`, performs initialize + session/new, applies model/mode.
- `agent.stop` → `{stopped:boolean}`
- `agent.newSession` → `{session_id, config_options}`
- `agent.listSessions` (`cursor?`) → `{workspace, sessions:[{sessionId,cwd,title,updatedAt,...}]}`
  (cursor pages merged, bounded)
- `agent.loadSession` (`session_id`) → `{session_id, config_options}`; ACP replays
  saved conversation updates as `agent.update` events before the response;
  rejects with busy (-32001) while a prompt is running
- `agent.prompt` (`text?`, `blocks?:[]`, `context?:[{uri|path, name?, text?, mime_type?}]`, `session_id?`)
  (`context` entries without `text` become `resource_link` blocks; entries with
  `text` become embedded `resource` blocks with that content)
  → `{started:true, session_id}`; one prompt at a time (busy error -32001).
- `agent.cancel` (`session_id?`) → `{cancelling:true}`
- `agent.setConfig` (`config_id`, `value`, `session_id?`) → `{session_id, config_options}`
- `agent.permissionRespond` (`request_id`, `option_id?`, `cancelled?`) → `{handled:boolean}`
- Events: `agent.update {session_id, update}` (raw ACP session/update),
  `agent.permission.request {request_id, session_id, tool_call, options}`,
  `agent.prompt.finished {session_id, ok, stop_reason?, usage?, code?, error?}`,
  `agent.file.written {path}`, `agent.log {level, message}`,
  `agent.exited {message}`.

Error codes: JSON-RPC -32700/-32600/-32601/-32602/-32603 plus -32000 server
error, -32001 busy (build already running), -32002 cancelled.
