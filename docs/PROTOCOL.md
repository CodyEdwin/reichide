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

## Methods (0.1.0)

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

Error codes: JSON-RPC -32700/-32600/-32601/-32602/-32603 plus -32000 server
error, -32001 busy (build already running), -32002 cancelled.
