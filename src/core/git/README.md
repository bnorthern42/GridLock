# Git Gutter Worker (`src/core/git/`)

Background worker providing Git blame and unified diff data for editor gutter annotations.

## Contents

- `GitGutterWorker.hpp`, `GitGutterWorker.cpp`: Runs non-blocking Git diff and blame queries off the GUI thread and emits structured line-level results.
