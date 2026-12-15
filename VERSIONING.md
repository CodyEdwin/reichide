# ReichArch Versioning Profile (SemVer)

Every ReichArch project uses **Semantic Versioning**: `MAJOR.MINOR.PATCH`
(optionally `-alpha.N`, `-beta.N`, `-rc.N`, `+<gitsha>` for prereleases/builds).

The goal is that the version number tells you what changed without reading
the changelog first. Do not blindly tick the last digit forever.

## Bump rules

| Component | When it changes | Effect |
| --- | --- | --- |
| **MAJOR** | Incompatible change for users: config/settings/session/project format that cannot be migrated, broken IPC/plugin/public API, removed/renamed user-visible feature or command, or the first stable release (`1.0.0`). While `MAJOR == 0`, breaking changes bump **MINOR** instead (SemVer 0.x rule). | `X+1.0.0` |
| **MINOR** | A new user-visible capability, a new module/command/API, a new integration, a significant UX/performance milestone, or a batch of related features released as one milestone. | `0.(Y+1).0` — always reset PATCH to `0` |
| **PATCH** | Bug fixes, crash/stability fixes, security fixes, refactors with no new capability, tests, docs, compatible dependency/asset refreshes, small polish. | `0.Y.(Z+1)` |

### Decision tree

1. Would an existing user's settings, sessions, projects, config or external
   automation break if they update? → **MAJOR** (or **MINOR** while `0.x`),
   with a migration note in `CHANGELOG.md`.
2. Does this release add something a user can do that they could not do
   before (a feature, panel, setting, integration, command, shortcut),
   or mark a planned milestone? → **MINOR**.
3. Otherwise (only fixes, quality, performance, docs, tests, asset refresh)
   → **PATCH**.

When in doubt: if the release needs an “Added” section in the changelog, it
is a **MINOR**; if only “Fixed/Changed”, it is a **PATCH**.

## Release hygiene

- **One bump per shipped build**; never reuse a version, never move a tag.
- A milestone can ship several patch releases: e.g. `0.2.0` Gradle sync,
  then `0.2.1`, `0.2.2` for fixes. Do not bump MINOR again until the next
  capability milestone.
- Group related features into one milestone release instead of making every
  commit a minor bump.
- Pre-releases use `-alpha.N` / `-beta.N` / `-rc.N` and still respect the
  same rules (`0.9.0-beta.1` → `0.9.0-beta.2` → `0.9.0`).
- Build metadata (`+gitabcdef`) is informational only and does not affect
  precedence.
- Android `versionCode` is a separate, monotonically increasing integer
  (never reset or reused); the displayed `versionName` is the SemVer string.
- Update `CHANGELOG.md` (with the new heading), `VERSIONING`-relevant
  `STATE.md`/`INTENT.md` notes and `LEDGER.md` with every release.

## Project profiles

### reichide (this project)

Starts at **`0.1.0`**. Planned milestones:

| Version | Milestone |
| --- | --- |
| `0.1.0` | Foundation: GTK4 shell, workspace tree, editor tabs, Java highlighting, settings, engine IPC, unit tests |
| `0.2.0` | Gradle integration: Tooling API sync, project model, tasks, streaming build console, cancel |
| `0.3.0` | Run configurations, Java compiler diagnostics, Gradle/JVM version manager, jdtls LSP client |
| `0.4.0` | OpenCode agent panel via ACP (sessions, permissions, diffs, context attach) |
| `0.5.0` | Search/refactoring/symbol navigation, keymaps, command palette |
| `0.6.0` | Terminal, debugger (JDWP), test runner UI |
| `0.9.0` | Feature-complete beta; `1.0.0` when stable and migration-safe |

Bug-fix releases inside a milestone keep the minor: `0.2.1`, `0.2.2`, …

### Other ReichArch components

- **ReichArch Android app**: current `0.0.100` is the last of the early
  `0.0.x` run. The next feature cluster ships as **`0.1.0`** (versionCode
  continues monotonic, e.g. 301); fixes after that are `0.1.1`, `0.1.2`;
  the next milestone is `0.2.0`.
- **reichdesk**: current `0.32.6`; fixes are `0.32.7`, `0.32.8`; the next
  feature milestone is `0.33.0`.
- Component repos (`rsh`, `rls`, `reich-aur`, `reich-os`, `reich-ide`) follow
  the same rules.
