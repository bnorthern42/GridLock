# MPI Workflow Lua Pack (`plugins/examples/mpi_workflow_lua/`)

## 1. Purpose
Self-contained reference `init.lua` demonstrating GridLock's optional Lua / LuaJIT plugin host (`plugins/gridlock_lua/`) over ABI `v2.0` (`gl.buf`, `gl.keymap`, `gl.autocmd`, `gl.ui`, and `gl.api`).

## 2. Features Demonstrated
- **Virtual Overview Buffer (`gridlock://mpi-overview`):** Read-only scratch tab populated with live rank status lines and a theme-aware header extmark (`MP` sign + inline virtual count).
- **Modal & Emacs Keymaps:** Registers `mpi_workflow.refresh` in the Command Palette and binds both `C-c m r` (Global / Emacs) and `<leader>mr` (Normal / Vim).
- **Live Telemetry Panel (`MPI Rank Telemetry`):** Subscribes to `RankStopped` and `FinalizeDetected` autocmds to populate a declarative bottom table panel and status-bar segment (`mpi_workflow.status`).

## 3. Offline LuaRocks Layout (Zero Networking)
To use local Lua modules or LuaRocks alongside this `init.lua` on air-gapped HPC clusters:
- Pure-Lua user modules: `<config-dir>/lua/<module>.lua`
- Offline LuaRocks Lua modules: `<data-dir>/luarocks/share/lua/<abi>/` (`5.1` for LuaJIT, `5.4` for PUC Lua 5.4)
- Offline LuaRocks C modules: `<data-dir>/luarocks/lib/lua/<abi>/?.so`

## 4. Safe Isolated Testing
```bash
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/init.lua
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests //:batch_lua_runner_tests --test_output=errors` (`lua_plugin_tests` is registered in CMake and Meson when Lua is enabled)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(init_lua_loader_tests|batch_lua_runner_tests|lua_plugin_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir init_lua_loader_tests batch_lua_runner_tests lua_plugin_tests --print-errorlogs`
