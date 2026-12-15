/**
 * @file plugin_mcp_api.h
 * @brief GridLock Plugin ABI v2.0 Model Context Protocol (MCP) extension vtable.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies. Allows both
 * C99 native plugins and Tier-2 Lua plugins (via `libgridlock_lua`) to register
 * namespaced MCP tools (`plugin.<plugin_id>.<name>`) and resources
 * (`gridlock://plugin/<plugin_id>/<uri_suffix>`) with strict read-only gating,
 * per-plugin registration caps, and bounded 256 KiB output buffers.
 */

#ifndef GRIDLOCK_PLUGIN_MCP_API_H
#define GRIDLOCK_PLUGIN_MCP_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Maximum serialized output payload (256 KiB) accepted from a plugin MCP callback.
#define GRIDLOCK_MCP_MAX_OUTPUT_BYTES (256u * 1024u)
/// @brief Maximum custom MCP tools a single plugin may register concurrently.
#define GRIDLOCK_MCP_MAX_TOOLS_PER_PLUGIN 32u
/// @brief Maximum custom MCP resources a single plugin may register concurrently.
#define GRIDLOCK_MCP_MAX_RESOURCES_PER_PLUGIN 32u

/// @brief Specification for a plugin-provided MCP tool.
///
/// The host automatically namespaces @ref name as `"plugin.<plugin_id>.<name>"`
/// and rejects invalid characters or collisions with core tools.
typedef struct gridlock_mcp_tool_spec {
  /// @brief Byte size of @ref gridlock_mcp_tool_spec_t populated by the caller (`sizeof(*spec)`).
  uint32_t struct_size;
  /// @brief Non-zero for read-only inspection tools; `0` for mutating tools requiring MCP Read-Write mode.
  int32_t read_only;
  /// @brief Short tool name; host prefixes as `"plugin.<plugin_id>.<name>"`.
  const char* name;
  /// @brief Human-readable tool summary surfaced in `tools/list`.
  const char* description;
  /// @brief Optional JSON Schema object string for `inputSchema` (`NULL` defaults to `"{}"`).
  const char* input_schema_json;
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_mcp_tool_spec_t;

/// @brief Specification for a plugin-provided MCP resource.
///
/// The host automatically namespaces @ref uri_suffix as
/// `"gridlock://plugin/<plugin_id>/<uri_suffix>"`.
typedef struct gridlock_mcp_resource_spec {
  /// @brief Byte size of @ref gridlock_mcp_resource_spec_t populated by the caller (`sizeof(*spec)`).
  uint32_t struct_size;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Resource path suffix; host prefixes as `"gridlock://plugin/<plugin_id>/<uri_suffix>"`.
  const char* uri_suffix;
  /// @brief Human-readable resource title surfaced in `resources/list`.
  const char* name;
  /// @brief Short summary describing the resource payload.
  const char* description;
  /// @brief Optional MIME type string (`NULL` defaults to `"application/json"`).
  const char* mime_type;
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_mcp_resource_spec_t;

/// @brief Callback invoked on the host main thread when an MCP client calls a plugin tool.
///
/// @param[in] args_json Compact UTF-8 JSON object string of tool arguments (never `NULL`).
/// @param[out] out_json_buf Caller-supplied UTF-8 output buffer (up to 256 KiB).
/// @param[in] out_json_buf_cap Capacity of @p out_json_buf in bytes (excluding trailing NUL).
/// @param[out] out_written_len Optional byte count written into @p out_json_buf (excluding NUL).
/// @param[in] user_data Opaque pointer passed to `register_tool`.
/// @returns `0` (@ref GRIDLOCK_OK) on success, or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_mcp_tool_cb_t)(
    const char* args_json,
    char* out_json_buf,
    size_t out_json_buf_cap,
    size_t* out_written_len,
    void* user_data);

/// @brief Callback invoked on the host main thread when an MCP client reads a plugin resource.
///
/// @param[out] out_buf Caller-supplied UTF-8 output buffer (up to 256 KiB).
/// @param[in] out_buf_cap Capacity of @p out_buf in bytes (excluding trailing NUL).
/// @param[out] out_written_len Optional byte count written into @p out_buf (excluding NUL).
/// @param[in] user_data Opaque pointer passed to `register_resource`.
/// @returns `0` (@ref GRIDLOCK_OK) on success, or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_mcp_resource_cb_t)(
    char* out_buf,
    size_t out_buf_cap,
    size_t* out_written_len,
    void* user_data);

/// @brief Host MCP extension sub-table exposed via @ref gridlock_host_api_t::mcp.
///
/// Ownership is attributed automatically to the calling plugin via the host's active
/// plugin scope during `gridlock_plugin_init` and plugin callbacks, and all tools and
/// resources are unregistered automatically on plugin unload, disable, or hot-reload.
typedef struct gridlock_mcp_api {
  /// @brief Byte size of @ref gridlock_mcp_api_t populated by the host (`sizeof(gridlock_mcp_api_t)`).
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Returns non-zero when an MCP server transport (stdio or localhost SSE) is active.
  int32_t (GRIDLOCK_CALL *is_enabled)(void);
  /// @brief Returns non-zero when MCP Read-Write mode has been explicitly enabled.
  int32_t (GRIDLOCK_CALL *is_read_write_enabled)(void);
  /// @brief Registers a namespaced MCP tool owned by the active plugin (`0` on success).
  GridLockStatus (GRIDLOCK_CALL *register_tool)(const gridlock_mcp_tool_spec_t* spec,
                                                gridlock_mcp_tool_cb_t callback,
                                                void* user_data);
  /// @brief Unregisters a previously registered tool by short @p name or full prefixed name (`0` on success).
  GridLockStatus (GRIDLOCK_CALL *unregister_tool)(const char* name);
  /// @brief Registers a namespaced MCP resource owned by the active plugin (`0` on success).
  GridLockStatus (GRIDLOCK_CALL *register_resource)(const gridlock_mcp_resource_spec_t* spec,
                                                    gridlock_mcp_resource_cb_t callback,
                                                    void* user_data);
  /// @brief Unregisters a previously registered resource by @p uri_suffix or full URI (`0` on success).
  GridLockStatus (GRIDLOCK_CALL *unregister_resource)(const char* uri_suffix);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_mcp_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_MCP_API_H */
