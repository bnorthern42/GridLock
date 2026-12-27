# GridLock Reference Plugins (`plugins/examples/`)

## 1. Purpose
Ready-to-use reference plugins demonstrating both tiers of GridLock's ABI v2.x extensibility architecture (`include/gridlock/plugin_api.h`, `0x00020002u`) with zero network dependencies and safe isolated testing via `--config-dir <path>` or `GRIDLOCK_CONFIG_DIR`.

## 2. Contents
- `meson.build`: Meson build definitions compiling the pure-C99 shared module targets (`sparse_matrix_viz` and `lang_pack_template`) with `-std=c99 -Wall -Wextra -Wpedantic -Werror`.
- [lang_pack_template/](lang_pack_template/README.md): Complete pure-C99 ABI v2.2 (`0x00020002u`) starter language pack (`liblang_pack_template.so`) demonstrating language metadata, syntax/folding, outline, refactoring, declarative stdio LSP profile, in-process formatting, file-tree badge icon, argv-only build provider, diagnostic parser, and clean unload teardown for a synthetic `.toy` language.
- [sparse_matrix_viz/](sparse_matrix_viz/README.md): Pure-C99 native shared library (`libsparse_matrix_viz.so`) registering custom `Variables` type visualizers for CSR/sparse matrices (`mfem::SparseMatrix`, `Eigen::SparseMatrix`, `SparseMatrix`, `CSRMatrix`) and a `viz.matrix_summary` Command Palette action rendering `gridlock://matrix-summary`.
- [mpi_workflow_lua/](mpi_workflow_lua/README.md): Idiomatic Lua `init.lua` workflow pack for `plugins/gridlock_lua/` demonstrating Emacs/Vim chorded keymaps (`C-c m r` and `<leader>mr`), a live `gridlock://mpi-overview` virtual buffer with extmarks, and `RankStopped` / `FinalizeDetected` autocmds driving a declarative `"MPI Rank Telemetry"` table panel.

## 3. Isolated Testing Workflow
Test these plugins without touching `~/.config/gridlock`:

```bash
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/examples/libsparse_matrix_viz.so /tmp/gl-sandbox/plugins/
cp builddir/plugins/examples/liblang_pack_template.so /tmp/gl-sandbox/plugins/
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/   # if Lua enabled
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/init.lua
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests //:plugin_abi_v2_tests //:plugin_manager_tests //:test_plugin_language_pack_c99 --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests|init_lua_loader_tests|test_plugin_language_pack_c99)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests init_lua_loader_tests test_plugin_language_pack_c99 --print-errorlogs`
