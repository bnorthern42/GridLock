# Automation & Test Generation (`src/automation/`)

Headless UI automation runner and synthetic MPI test scenario generator.

## Contents

- `GridLockAutomationRunner.hpp`, `GridLockAutomationRunner.cpp`:
  - Drives scripted headless/offscreen smoke sessions, snapshot capture, and workspace verification against `MainWindow`.
- `TestGenerator.hpp`, `TestGenerator.cpp`:
  - Generates deterministic tutorial and verification C++/MPI source harnesses for automated testing.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:automation_harness_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^automation_harness_tests$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir automation_harness_tests --print-errorlogs`
