# MCP Server Tests (`tests/mcp/`)

Unit and protocol tests for GridLock's Model Context Protocol server.

## Contents

- `McpTestHelpers.hpp`: Shared JSON-RPC 2.0 request helper (`makeReq`).
- `test_mcp_server.cpp`: Tests JSON-RPC 2.0 MCP discovery, permission gating, merged call stack/OpenMP diagnostics, stdio/SSE transport framing, and CLI/config persistence.
- `test_mcp_plugins_and_e2e.cpp`: Tests C99 and Lua plugin MCP tool/resource bridges, hot-reload, watchdog enforcement, and live `--mcp-stdio` tutorial self-audit.
