# Git Dock Tabs, Commit Graph & VCS Dialogs (`src/ui/docks/git/`)

Pure Qt6 Widgets Git Dock shell hosting focused single-purpose workflow tabs, virtualized multi-lane commit graph rendering, unified diff/conflict highlighting, and dedicated VCS dialogs backed by `src/core/git/`.

## Contents

### Dock Shell, Diff Highlighting & Compatibility Headers
- `GitDockWidget.hpp`, `GitDockWidget.cpp`:
  - Top-level `GitDockWidget` shell hosting focused single-purpose tabs (`Changes`, `Graph`, `Branches`, `Stashes`, `Reflog`, `Bisect`, `Worktrees`, `Notes`) plus a compact `More...` tools menu (`Patches & Email...`, `Plumbing...`, `Setup & Config...`) to prevent tab-bar crowding.
- `GitDiffHighlighter.hpp`, `GitDiffHighlighter.cpp`:
  - Shared `ThemeManager`-driven `QSyntaxHighlighter` (`GitDiffLineKind`) for unified diff headers, hunk ranges, additions/deletions, and merge conflict markers.
- `DetachablePaneHost.hpp`, `GitPaneLayoutController.hpp`:
  - Compatibility forwarding headers pointing to the unified `src/ui/widgets/DetachablePaneHost.hpp` and `src/ui/widgets/PaneLayoutController.hpp`.

### Dedicated Git Dock Tabs
- `GitStagingTab.hpp`, `GitStagingTab.cpp`, `GitStagingTabOperations.cpp`:
  - Changes tab (staging, hunk staging/discard, commit bar, merge banner, and file-path-preserving status refresh with diff scroll retention).
- `GitCommitGraphView.hpp`, `GitCommitGraphView.cpp`, `GitCommitGraphDelegate.hpp`, `GitCommitGraphDelegate.cpp`, `GitCommitInspectorWidget.hpp`, `GitCommitInspectorWidget.cpp`:
  - Composite `Graph` tab pairing a virtualized multi-lane `QPainter` commit graph table (`GitCommitGraphDelegate`) with a side-by-side/split commit inspector (`GitCommitInspectorWidget`, `GitDiffCodeView`).
- `GitBranchesTagsRemotesTab.hpp`, `GitBranchesTagsRemotesTab.cpp`:
  - Compact `Branches` tab managing local/remote branches, tags, remotes, merge/reset/restore, and branch inspection.
- `GitStashesTab.hpp`, `GitStashesTab.cpp`:
  - Dedicated `Stashes` tab for creating, previewing, applying, popping, and dropping stashes.
- `GitHistoryBisectTab.hpp`, `GitHistoryBisectTab.cpp`:
  - Dedicated `Reflog` & commit signatures tab.
- `GitBisectTab.hpp`, `GitBisectTab.cpp`:
  - Dedicated interactive `Bisect` tab with good/bad/skip/reset controls and live bisect log output.
- `GitWorktreesMaintenanceTab.hpp`, `GitWorktreesMaintenanceTab.cpp`, `GitAdminMaintenancePanel.hpp`, `GitAdminMaintenancePanel.cpp`:
  - `Worktrees` tab covering worktrees, submodules/LFS status, `rerere`, blame-ignore-revs, bundle/archive export, and embedded repository maintenance controls (`GitAdminMaintenancePanel`).
- `GitNotesTab.hpp`, `GitNotesTab.cpp`:
  - Dedicated `Notes` tab backed by async `GitNotesService`.

### Standalone Git Dialogs
- `GitConflictResolverDialog.hpp`, `GitConflictResolverDialog.cpp`:
  - Interactive merge conflict navigator with per-hunk / per-file resolution and staging.
- `GitPatchEmailDialog.hpp`, `GitPatchEmailDialog.cpp`:
  - Compact dialog for `format-patch`, `am`/`apply`, and mailing-list patch workflows.
- `GitPlumbingInspectorDialog.hpp`, `GitPlumbingInspectorDialog.cpp`:
  - Non-modal Git plumbing object inspector and dynamic command catalog dialog.
- `GitSetupConfigDialog.hpp`, `GitSetupConfigDialog.cpp`:
  - Dialog for `git init`, `git clone`, scoped config, aliases, credential helpers, and Git diagnostics.

## Architecture

Arrows below show UI tab/dialog composition and async delegation to `src/core/git/` services.

```mermaid
flowchart TD
  Dock["GitDockWidget"] --> Changes["GitStagingTab"]
  Dock --> Graph["GitCommitGraphView + Delegate + Inspector"]
  Dock --> Branches["GitBranchesTagsRemotesTab"]
  Dock --> Power["GitStashesTab / GitHistoryBisectTab / GitBisectTab / GitNotesTab"]
  Dock --> Worktrees["GitWorktreesMaintenanceTab + GitAdminMaintenancePanel"]
  Dock --> Dialogs["ConflictResolver / PatchEmail / Plumbing / SetupConfig Dialogs"]
  Changes --> DiffHL["GitDiffHighlighter"]
  Graph --> DiffHL
  Dock --> CoreGit["src/core/git/ Async Services"]
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_git_dock_ui //:test_git_diff_and_conflicts //:test_git_detachable_panes --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_git_dock_ui|test_git_diff_and_conflicts|test_git_detachable_panes)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_git_dock_ui test_git_diff_and_conflicts test_git_detachable_panes --print-errorlogs`
