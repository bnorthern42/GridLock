# MCP Server Tests (`tests/mcp/`)

Unit and protocol tests for GridLock's Model Context Protocol server.

## Contents

- `McpTestHelpers.hpp`: Shared JSON-RPC 2.0 request helper (`makeReq`).
- `test_mcp_server.cpp`: Tests JSON-RPC 2.0 MCP discovery, permission gating, merged call stack/OpenMP diagnostics, stdio/SSE transport framing, and CLI/config persistence.
- `test_mcp_plugins_and_e2e.cpp`: Tests C99 and Lua plugin MCP tool/resource bridges, hot-reload, watchdog enforcement, and live `--mcp-stdio` tutorial self-audit.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mcp_server_tests --test_output=errors` (`mcp_plugins_and_e2e_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mcp_server_tests|mcp_plugins_and_e2e_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mcp_server_tests mcp_plugins_and_e2e_tests --print-errorlogs`
