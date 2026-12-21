# Lua Git Patch/Email & MCP API (`gl.git.*`, `gl.mcp.*`)

Back to [Lua API Hub](Lua-API) · [Plugin API Hub](Plugin-API-Hub).

---

## 1. Async Git Patch & Email Workflows (`gl.git.*`)

Exposes `GitPatchEmailService` asynchronously to Lua plugins with **dry-run-by-default** safety for `send_email` (live sending requires `dry_run = false` plus explicit user confirmation). All pending operations are cancelled automatically on plugin unload or reload.

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.git.send_email_available` | `(repo_root, cb)` | Probes whether `git send-email` is installed; invokes `cb(res)` with `{ ok, helper_missing, stdout, stderr, exit_code, op }`. |
| `gl.git.format_patch` | `(opts, cb)` (`opts = { repo_root, range, out_dir, cover_letter?, reroll_count?, subject_prefix? }`) | Runs `git format-patch` asynchronously; `cb(res)` receives `{ ok, files, stdout, stderr, exit_code, op, error? }`. |
| `gl.git.apply_patch` | `(opts, cb)` (`opts = { repo_root, patch_path, check_only?, cached?, reverse?, three_way? }`) | Runs `git apply` asynchronously; `cb(res)` receives `{ ok, stdout, stderr, exit_code, op, error? }`. |
| `gl.git.am` | `(opts, cb)` (`opts = { repo_root, patch_paths, three_way? }`) | Applies mailbox patch series via `git am`; `cb(res)` receives `{ ok, stdout, stderr, exit_code, op, error? }`. |
| `gl.git.send_email` | `(opts, cb)` (`opts = { repo_root, patches, to, cc?, dry_run = true, smtp_config_check? }`) | Previews (`dry_run = true`, default) or sends patch series via `git send-email` after interactive user confirmation; `cb(res)` receives `{ ok, dry_run, helper_missing, stdout, stderr, exit_code, op, error? }`. |

---

## 2. Model Context Protocol (`gl.mcp.*`)

GridLock exposes its C99 ABI `v2.x` `host->mcp` extension vtable to Lua scripts and Plugin Playground buffers under the `gl.mcp` namespace. All tools are automatically namespaced as `plugin.<plugin_id>.<name>` and resources as `gridlock://plugin/<plugin_id>/<uri_suffix>`, capped at `32` tools / `32` resources per plugin and `256 KiB` per serialized response, executed on the Qt main thread under the Lua instruction watchdog, and cleaned up automatically on reload or unload. After updating GridLock, click **Reload / Recompile** in **Preferences -> Plugins** to rebuild local C99 `.so` plugins and hot-reload Lua plugins.

| Function | Signature | Description |
| :--- | :--- | :--- |
| `gl.mcp.status` | `gl.mcp.status() -> { available, enabled, read_write }` | Returns whether the host MCP vtable is available, whether a stdio/SSE transport is active, and whether Read-Write opt-in is enabled. |
| `gl.mcp.register_tool` | `gl.mcp.register_tool(spec, handler_fn) -> ok, err` | Registers a namespaced MCP tool (`spec = { name, description?, input_schema? / input_schema_json?, read_only? }`). `handler_fn(args)` receives decoded JSON arguments as a Lua table and may return a Lua table (auto-serialized to JSON) or string. |
| `gl.mcp.unregister_tool` | `gl.mcp.unregister_tool(name) -> bool` | Unregisters a previously registered Lua MCP tool by short or full prefixed name. |
| `gl.mcp.register_resource` | `gl.mcp.register_resource(spec, handler_fn) -> ok, err` | Registers a namespaced MCP resource (`spec = { uri_suffix, name?, description?, mime_type? }`). `handler_fn()` returns a Lua table or string payload. |
| `gl.mcp.unregister_resource` | `gl.mcp.unregister_resource(uri_suffix) -> bool` | Unregisters a previously registered Lua MCP resource by suffix or full URI. |

```lua
local st = gl.mcp.status()
if st.available then
  gl.mcp.register_tool({
    name = "rank_summary",
    description = "Summarize active focused rank from Lua",
    read_only = true,
  }, function(args)
    return { active_rank = gl.dbg.active_rank(), tag = args.tag or "default" }
  end)

  gl.mcp.register_resource({
    uri_suffix = "status",
    name = "Lua Plugin Status",
    description = "Returns live status JSON from init.lua",
  }, function()
    return { ok = true, active_rank = gl.dbg.active_rank() }
  end)
end
```
