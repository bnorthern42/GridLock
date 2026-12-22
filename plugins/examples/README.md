# GridLock v2.0 Reference Plugins (`plugins/examples/`)

## 1. Purpose
Ready-to-use reference plugins demonstrating both tiers of GridLock's `v2.0` extensibility architecture (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`) with zero network dependencies and safe isolated testing via `--config-dir <path>` or `GRIDLOCK_CONFIG_DIR`.

## 2. Included Reference Plugins
- `sparse_matrix_viz/`: Pure-C99 native shared library (`libsparse_matrix_viz.so`) registering custom `Variables` type visualizers for CSR/sparse matrices (`mfem::SparseMatrix`, `Eigen::SparseMatrix`, `SparseMatrix`, `CSRMatrix`) and a `viz.matrix_summary` Command Palette action rendering `gridlock://matrix-summary`.
- `mpi_workflow_lua/`: Idiomatic Lua `init.lua` workflow pack for `plugins/gridlock_lua/` demonstrating Emacs/Vim chorded keymaps (`C-c m r` and `<leader>mr`), a live `gridlock://mpi-overview` virtual buffer with extmarks, and `RankStopped` / `FinalizeDetected` autocmds driving a declarative `"MPI Rank Telemetry"` table panel.

## 3. Isolated Testing Workflow
Test these plugins without touching `~/.config/gridlock`:

```bash
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/examples/libsparse_matrix_viz.so /tmp/gl-sandbox/plugins/
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/   # if Lua enabled
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/init.lua
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

## 4. Further Reading
See `docs/Plugin-Authoring.md` for full ABI v2.0 tables, offline LuaRocks setup, and workspace trust rules.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests --test_output=errors` (`plugin_abi_v2_tests` and `plugin_manager_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_v2_tests|plugin_manager_tests|init_lua_loader_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_v2_tests plugin_manager_tests init_lua_loader_tests --print-errorlogs`
