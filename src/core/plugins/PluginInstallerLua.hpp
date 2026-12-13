/// @file PluginInstallerLua.hpp
/// @brief Detection, staging, and direct installation helpers for Lua-only remote plugins.

#pragma once

#include <QString>

namespace gridlock::core::plugins {

/// @brief Returns true when `url` targets a raw `.lua` file (`file://` or `https://` ending in `.lua`).
/// @param url Candidate plugin source URL.
/// @returns True if `url` points to a standalone `.lua` script.
[[nodiscard]] bool isRawLuaFileUrl(const QString& url);

/// @brief Returns true when `rootDir` (or `<rootDir>/plugin`) contains Lua scripts without native build manifests.
/// @param rootDir Local directory to inspect for `init.lua` or `*.lua` without `meson.build`, `CMakeLists.txt`, or `Makefile`.
/// @param resolvedLuaRootOut Optional output populated with the resolved Lua root directory.
/// @returns True if `rootDir` is a pure Lua plugin directory.
[[nodiscard]] bool isLuaOnlyPluginDirectory(const QString& rootDir, QString* resolvedLuaRootOut = nullptr);

/// @brief Returns true when `libgridlock_lua.{so,dylib,dll}` is present in `installDir` or standard plugin discovery paths.
/// @param installDir Primary plugin installation directory to probe.
/// @returns True if the LuaJIT plugin host shared library is available.
[[nodiscard]] bool isLuaHostAvailable(const QString& installDir);

/// @brief Installs a Lua-only plugin directory into `<destPluginsDir>/<pluginSlug>/` without invoking a compiler.
/// @par Installation Behavior
/// Copies `init.lua` (or promotes a single top-level `*.lua` file to `init.lua`) and supporting `.lua`
/// modules while skipping `.git/` and symbolic links to prevent symlink traversal outside `sourceDir`.
/// @param sourceDir Local source directory containing Lua plugin files.
/// @param destPluginsDir Destination plugins root directory.
/// @param pluginSlug Normalized directory slug for the installed plugin.
/// @param installedInitPathOut Output path of the installed `init.lua` entrypoint.
/// @param sha256Out Output SHA-256 hex digest of the installed `init.lua`.
/// @param errorOut Optional error message populated on failure.
/// @returns True on successful installation.
[[nodiscard]] bool installLuaPluginDirectory(const QString& sourceDir,
                                             const QString& destPluginsDir,
                                             const QString& pluginSlug,
                                             QString* installedInitPathOut,
                                             QString* sha256Out,
                                             QString* errorOut);

/// @brief Installs a single local `.lua` script file into `<destPluginsDir>/<pluginSlug>/init.lua` and computes its SHA-256 digest.
/// @param localLuaFile Path to the source `.lua` script.
/// @param destPluginsDir Destination plugins root directory.
/// @param pluginSlug Normalized directory slug for the installed plugin.
/// @param installedInitPathOut Output path of the installed `init.lua` entrypoint.
/// @param sha256Out Output SHA-256 hex digest of the installed `init.lua`.
/// @param errorOut Optional error message populated on failure.
/// @returns True on successful installation.
[[nodiscard]] bool installRawLuaFile(const QString& localLuaFile,
                                     const QString& destPluginsDir,
                                     const QString& pluginSlug,
                                     QString* installedInitPathOut,
                                     QString* sha256Out,
                                     QString* errorOut);

}  // namespace gridlock::core::plugins
