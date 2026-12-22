# Sparse Matrix Visualizer Reference Plugin (`plugins/examples/sparse_matrix_viz/`)

## 1. Purpose & C99 ABI Scope
Pure-C99 reference native plugin (`libsparse_matrix_viz.so`) compiled with `-std=c99 -Wall -Wextra -Wpedantic -Werror` and zero C++ or Qt headers. Demonstrates custom `Variables` type visualization and virtual scratch buffers using `include/gridlock/plugin_api.h` (`0x00020000u`).

## 2. Registered Capabilities
- **Type Visualizer (`viz.sparse_matrix`):** Matches `(mfem::|Eigen::)?SparseMatrix|CSRMatrix` in `VariablesDockWidget`, rendering compact `rows x cols, nnz=...` summaries and expandable child rows (`rows`, `cols`, `nnz`, `density`).
- **Command Palette Action (`viz.matrix_summary`):** Opens `gridlock://matrix-summary` with a tabular log of inspected sparse matrices and a header extmark (`MX`).

## 3. Standalone Build Command
```bash
gcc -std=c99 -Wall -Wextra -Werror -pedantic -shared -fPIC \
    -Iinclude plugins/examples/sparse_matrix_viz/sparse_matrix_viz.c \
    -o libsparse_matrix_viz.so
```

## 4. Safe Isolated Installation
```bash
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/examples/libsparse_matrix_viz.so /tmp/gl-sandbox/plugins/
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_v2_tests --test_output=errors` (`plugin_manager_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests --print-errorlogs`
