# GridLock C++23 Plugin & Host Extension Guide

C++23 plugins compile directly against `include/gridlock/plugin_api.h` using `extern "C"` entry-point linkage (`GRIDLOCK_PLUGIN_EXPORT`), letting you use modern C++23 (`std::span`, `std::string_view`, `std::expected`, RAII) internally while maintaining a zero-Qt, compiler-independent C99 boundary.

---

## 1. ABI & Exception Firewall Rules

1. **Never unwind C++ exceptions across C ABI frames:** Every callback passed to GridLock (`gridlock_plugin_init`, `shutdown`, command callbacks, autocmds, type visualizers, canvas click/key handlers) **must** catch all exceptions (`try { ... } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }`) and be marked `noexcept`.
2. **Keep `gridlock_plugin_init` in `extern "C"`:** `include/gridlock/plugin_api.h` wraps declarations in `extern "C" { ... }` under `__cplusplus`. Export `gridlock_plugin_init` with `GRIDLOCK_PLUGIN_EXPORT` and hide internal symbols via `-fvisibility=hidden` or a linker version script (`plugin.map`).
3. **RAII State Ownership:** Store your plugin state in a `struct` allocated with `new` (or `host->core->alloc_bytes`), assign it to `out_desc->plugin_ctx`, and `delete` it cleanly inside `shutdown`.

---

## 2. RAII & `std::span` / `std::string_view` Patterns

Wrap C99 host calls in lightweight inline helpers so plugin code stays ergonomic and bounds-safe:

```cpp
#include <gridlock/plugin_api.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace my_plugin {

struct PluginState {
  const gridlock_host_api_t* host = nullptr;
  gridlock_panel_id_t canvasId = GRIDLOCK_INVALID_PANEL_ID;

  void logInfo(std::string_view msg) const noexcept {
    if (!host || !host->core || !host->core->log_message) return;
    std::string z(msg);
    host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, z.c_str());
  }

  bool submitDrawList(std::span<const gridlock_draw_cmd_t> cmds) const noexcept {
    if (!host || !host->ui || !host->ui->canvas_submit_commands || canvasId == GRIDLOCK_INVALID_PANEL_ID) {
      return false;
    }
    return host->ui->canvas_submit_commands(
               host->host_ctx, canvasId, cmds.data(), static_cast<uint32_t>(cmds.size())) == GRIDLOCK_OK;
  }
};

}  // namespace my_plugin
```

---

## 3. Complete C++23 Plugin Example

```cpp
#include <gridlock/plugin_api.h>

#include <array>
#include <cstdio>
#include <memory>

namespace {

struct ConvergencePlugin {
  const gridlock_host_api_t* host = nullptr;
  gridlock_panel_id_t panelId = GRIDLOCK_INVALID_PANEL_ID;
};

void GRIDLOCK_CALL onCanvasClick(void* ud,
                                 gridlock_panel_id_t /*panelId*/,
                                 float x, float y,
                                 int32_t /*row*/, int32_t /*col*/,
                                 int32_t button) noexcept {
  try {
    auto* self = static_cast<ConvergencePlugin*>(ud);
    if (!self || !self->host || !self->host->core) return;
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Clicked (%.1f, %.1f) btn=%d", x, y, button);
    self->host->core->log_message(self->host->host_ctx, GRIDLOCK_LOG_INFO, buf);
  } catch (...) {
  }
}

void GRIDLOCK_CALL onShutdown(void* pluginCtx, const gridlock_host_api_t* /*host*/) noexcept {
  delete static_cast<ConvergencePlugin*>(pluginCtx);
}

}  // namespace

extern "C" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  try {
    if (!host || !out_desc || host->api_version != GRIDLOCK_PLUGIN_API_VERSION) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    auto state = std::make_unique<ConvergencePlugin>();
    state->host = host;

    if (host->ui && host->ui->create_panel) {
      gridlock_panel_desc_t pdesc{};
      pdesc.struct_size = static_cast<uint32_t>(sizeof(pdesc));
      pdesc.panel_key_utf8 = "cpp23.convergence";
      pdesc.title_utf8 = "Residual Convergence (C++23)";
      pdesc.kind = GRIDLOCK_PANEL_CANVAS;
      pdesc.dock_area = GRIDLOCK_PANEL_DOCK_BOTTOM;
      if (host->ui->create_panel(host->host_ctx, &pdesc, &state->panelId) == GRIDLOCK_OK) {
        std::array<gridlock_draw_cmd_t, 2> cmds{};
        cmds[0].struct_size = sizeof(gridlock_draw_cmd_t);
        cmds[0].op = GRIDLOCK_DRAW_CLEAR;
        cmds[0].rgba_fill = 0x1E1E2EFFu;
        cmds[1].struct_size = sizeof(gridlock_draw_cmd_t);
        cmds[1].op = GRIDLOCK_DRAW_RECT;
        cmds[1].x = 10.0f; cmds[1].y = 10.0f; cmds[1].w = 180.0f; cmds[1].h = 40.0f;
        cmds[1].rgba_fill = 0x89B4FAFFu;
        host->ui->canvas_submit_commands(host->host_ctx, state->panelId, cmds.data(), 2u);
        host->ui->canvas_set_click_handler(host->host_ctx, state->panelId, &onCanvasClick, state.get());
      }
    }

    out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
    out_desc->struct_size = static_cast<uint32_t>(sizeof(*out_desc));
    out_desc->plugin_id_utf8 = "org.example.convergence_cpp23";
    out_desc->plugin_name_utf8 = "Convergence Plotter (C++23)";
    out_desc->plugin_version_utf8 = "1.0.0";
    out_desc->description_utf8 = "C++23 ABI v2.0 canvas plugin";
    out_desc->plugin_ctx = state.release();
    out_desc->shutdown = &onShutdown;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}
```

---

## 4. Build Recipes (Meson & CMake)

### Meson (`meson.build`)
```meson
project('convergence_cpp23', 'cpp', default_options: ['cpp_std=c++23', 'warning_level=3'])
shared_module('convergence_cpp23', 'convergence.cpp',
  include_directories: include_directories('/path/to/Gridlock/include'),
  cpp_args: ['-fvisibility=hidden'])
```

### CMake (`CMakeLists.txt`)
```cmake
cmake_minimum_required(VERSION 3.24)
project(convergence_cpp23 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
add_library(convergence_cpp23 MODULE convergence.cpp)
target_include_directories(convergence_cpp23 PRIVATE /path/to/Gridlock/include)
set_target_properties(convergence_cpp23 PROPERTIES CXX_VISIBILITY_PRESET hidden)
```

Verify with `./builddir/gridlock --verify-plugin ./libconvergence_cpp23.so`.
