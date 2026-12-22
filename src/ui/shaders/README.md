# GPU Shaders (`src/ui/shaders/`)

GLSL vertex and fragment shaders (plus embedded `.inc` string literals) used by hardware-accelerated visualization widgets.

## Contents

- `heatmap.vert`, `heatmap.vert.inc`: Vertex shader for memory and rank heatmap overlays.
- `heatmap.frag`, `heatmap.frag.inc`: Fragment shader computing perceptually uniform colormap gradients.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests --test_output=errors` (shader assets are legacy/optional; `ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^ui_helpers_and_dialogs_tests$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests --print-errorlogs`
