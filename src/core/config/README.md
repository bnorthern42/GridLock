# Global Lua Configuration (`src/core/config/`)

Loader and declarative settings binding layer for `<config_dir>/init.lua` user customizations and distributions.

## Contents

- `InitLuaLoader.hpp`, `InitLuaLoader.cpp`: Discovers and runs `init.lua` in a sandboxed Lua VM with modular `require(...)` path resolution, watchdog limits, and safe-mode skipping (`--no-init-lua`).
- `InitLuaSettings.cpp`: Validates and applies `gridlock.set(...)` / `gridlock.settings(...)` keys into `ConfigManager` with warnings for invalid types or unknown keys.
