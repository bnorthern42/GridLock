# Git Gutter Worker (`src/core/git/`)

Background worker providing Git blame and unified diff data for editor gutter annotations.

## Contents

- `GitGutterWorker.hpp`, `GitGutterWorker.cpp`: Runs non-blocking Git diff and blame queries off the GUI thread and emits structured line-level results.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_git_notes_service //:test_git_power_ops_service //:test_git_setup_config_service //:test_git_workflow_service //:test_git_patch_email_service //:test_git_admin_service //:test_git_plumbing_service //:test_git_commit_graph --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_git_notes_service|test_git_power_ops_service|test_git_setup_config_service|test_git_workflow_service|test_git_patch_email_service|test_git_admin_service|test_git_plumbing_service|test_git_commit_graph)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_git_notes_service test_git_power_ops_service test_git_setup_config_service test_git_workflow_service test_git_patch_email_service test_git_admin_service test_git_plumbing_service test_git_commit_graph --print-errorlogs`
