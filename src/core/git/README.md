# Core Git Services & Subprocess Hardening (`src/core/git/`)

Non-blocking, argument-array-only Git services backing editor gutter diff/blame, staging/branching/remotes, commit graph layout, merge conflict resolution, power-user history tools, notes, patches/email, plumbing inspection, and repository administration.

## Contents

### Shared Safety, Discovery & Process Lifecycle
- `GitCommandSafety.hpp`, `GitCommandSafety.cpp`:
  - Shared Git subprocess hardening (`gitHardeningPrefixArgs`) neutralizing untrusted repository config hooks (`core.fsmonitor`, `core.hooksPath`, `core.sshCommand`, `diff.external`, `credential.helper`, `gpg.program`, `core.pager`), enforcing `--no-ext-diff --no-textconv`, and validating `--` / leading-`-` arguments.
- `GitProcessTeardown.hpp`:
  - Header-only helpers for non-blocking async `QProcess` cancellation and clean destructor reaping.
- `GitRepoLocator.hpp`, `GitRepoLocator.cpp`:
  - Unified non-blocking Git repository detection (`GitRepoInfo`), `.git/info/exclude` resolution, and clone destination safety checks (`CloneDestinationCheck`).

### Editor Gutter, Conflict & Commit Graph Engines
- `GitGutterWorker.hpp`, `GitGutterWorker.cpp`:
  - Async unified diff hunk parser (`GitDiffKind`, `GitDiffHunk`), `git blame --porcelain` parser (`GitBlameLine`), and atomic hunk-revert edit builder driving `SourceCodeView` gutter markers.
- `GitCommitGraph.hpp`, `GitCommitGraph.cpp`:
  - Commit graph data structures (`GitRefBadgeKind`, `GitRefBadge`, `GitCommitNode`, `GitGraphEdge`), decoration parser, deterministic lane-assignment layout engine, and virtualized `QAbstractTableModel`.
- `GitConflictResolver.hpp`, `GitConflictResolver.cpp`:
  - Deterministic parser and atomic resolver for 2-way and `diff3` Git merge conflict markers (`GitConflictBlock`, `ConflictChoice`).

### Async Git Workflow & Domain Services
- `GitWorkflowService.hpp`, `GitWorkflowService.cpp`, `GitWorkflowRemotesTags.cpp`:
  - Async snapshotting, branching, merging (`GitMergeMode`), resetting (`GitResetMode`), tagging, remotes, fetch/pull/push, and history inspection (`shortlog`, `describe`, `range-diff`, `grep`).
- `GitPowerOpsTypes.hpp`, `GitPowerOpsService.hpp`, `GitPowerOpsService.cpp`, `GitPowerOpsHistoryExtras.cpp`:
  - Async bisect (`GitBisectState`), worktree (`GitWorktreeEntry`), reflog, stash, rerere, commit signatures, blame-ignore-revs, bundle, and archive services.
- `GitNotesService.hpp`, `GitNotesService.cpp`:
  - Async `git notes` listing, reading, editing, and namespace management (`GitNoteEntry`, `GitNotesOpResult`).
- `GitPatchEmailService.hpp`, `GitPatchEmailService.cpp`:
  - Async patch and mailing-list workflows (`format-patch`, `am`, `apply`, `send-email`, `GitPatchEmailResult`).
- `GitPlumbingService.hpp`, `GitPlumbingService.cpp`:
  - Async Git plumbing object inspection (`GitCatFileMode`) and dynamic command catalog discovery (`GitCommandCatalogEntry`, `GitPlumbingResult`).
- `GitSetupConfigService.hpp`, `GitSetupConfigService.cpp`:
  - Async `git init`, `git clone`, scoped config (`GitConfigScope`, `GitConfigEntry`), aliases (`GitAliasEntry`), credential helpers, and diagnostics.
- `GitAdminService.hpp`, `GitAdminService.cpp`:
  - Async repository administration and large-repo maintenance (`gc`, `fsck`, `maintenance`, `GitAdminOpResult`).

## Architecture

Arrows below show how all Git services route through `GitCommandSafety` and `GitRepoLocator` before invoking Git subprocesses.

```mermaid
flowchart LR
  Dock["GitDockWidget & SourceCodeView"] --> Services["Workflow / PowerOps / Notes / PatchEmail / Plumbing / Admin / Setup"]
  Dock --> Graph["GitCommitGraph & GitConflictResolver & GitGutterWorker"]
  Services --> Locator["GitRepoLocator"]
  Services --> Safety["GitCommandSafety & GitProcessTeardown"]
  Graph --> Safety
  Safety --> GitBin["git (Argv-Only Hardened Subprocess)"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:git_and_plugin_security_tests //:test_git_notes_service //:test_git_power_ops_service //:test_git_setup_config_service //:test_git_workflow_service //:test_git_patch_email_service //:test_git_admin_service //:test_git_plumbing_service //:test_git_commit_graph --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(git_and_plugin_security_tests|test_git_notes_service|test_git_power_ops_service|test_git_setup_config_service|test_git_workflow_service|test_git_patch_email_service|test_git_admin_service|test_git_plumbing_service|test_git_commit_graph)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir git_and_plugin_security_tests test_git_notes_service test_git_power_ops_service test_git_setup_config_service test_git_workflow_service test_git_patch_email_service test_git_admin_service test_git_plumbing_service test_git_commit_graph --print-errorlogs`
