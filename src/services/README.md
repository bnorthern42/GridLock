# Application Services (`src/services/`)

Reusable non-widget service modules supporting editor features and background file processing.

## Subdirectories

- `editor/`: Code formatting, header/source switching, inline rank lens, memory-mapped file loading, and tree-sitter integration.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `test_editor_services_suite` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_editor_services_suite$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_editor_services_suite --print-errorlogs`
