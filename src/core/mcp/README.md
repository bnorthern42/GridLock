# Model Context Protocol Server (`src/core/mcp/`)

JSON-RPC 2.0 MCP server exposing GridLock debugging tools and resources over `stdio` or localhost `127.0.0.1` SSE.

## Contents

- `McpServerHost.hpp`, `McpServerHost.cpp`: Handles transport framing (`stdio` NDJSON/`Content-Length` and loopback HTTP/SSE), session lifecycle, and request dispatch.
- `McpToolRegistry.hpp`, `McpToolRegistry.cpp`: Registers built-in and plugin-contributed tools/resources with read-only gating and validation.
- `McpBuiltinToolSchemas.cpp`: Defines JSON schemas for GridLock's built-in debugging and diagnostic MCP tools.
- `McpPluginBridge.hpp`, `McpPluginBridge.cpp`: Namespaces, validates, and unloads C99/Lua plugin-registered MCP tools and resources.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mcp_server_tests --test_output=errors` (`mcp_plugins_and_e2e_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mcp_server_tests|mcp_plugins_and_e2e_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mcp_server_tests mcp_plugins_and_e2e_tests --print-errorlogs`
