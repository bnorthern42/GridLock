# Automation & Test Generation Backend (`src/backend/`)

Headless UI automation runner and synthetic MPI test scenario generator.

## Contents

- `GridLockAutomationRunner.hpp`, `GridLockAutomationRunner.cpp`:
  - Drives scripted headless/offscreen smoke sessions, snapshot capture, and workspace verification against `MainWindow`.
- `TestGenerator.hpp`, `TestGenerator.cpp`:
  - Generates deterministic tutorial and verification C++/MPI source harnesses for automated testing.

## Verification

- Run `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_tests --print-errorlogs`.
