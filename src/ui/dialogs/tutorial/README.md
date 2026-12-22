# Interactive Tutorial UI (`src/ui/dialogs/tutorial/`)

Guided onboarding dialog walking new users through MPI showcase programs and GridLock debugging workflows.

## Contents

- `TutorialDialog.hpp`, `TutorialDialog.cpp`:
  - Interactive showcase launcher and step-by-step tutorial dialog for the bundled `tutorial/` MPI targets.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests --test_output=errors` (`ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
