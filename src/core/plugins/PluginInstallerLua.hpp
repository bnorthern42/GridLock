/**
 * @file PluginInstallerLua.hpp
 * @brief Detection, staging, and direct installation helpers for Lua-only remote plugins.
 */

#pragma once

#include <QString>

namespace gridlock::core::plugins {

/** @brief Returns true when @p url targets a raw `.lua` file (`file://` or `https://` ending in `.lua`). */
[[nodiscard]] bool isRawLuaFileUrl(const QString& url);

/**
 * @brief Returns true when @p rootDir (or `<rootDir>/plugin`) contains Lua scripts (`init.lua` or `*.lua`)
 *        and zero C/C++ build manifests (`meson.build`, `CMakeLists.txt`, `Makefile`) or C/C++ sources.
 */
[[nodiscard]] bool isLuaOnlyPluginDirectory(const QString& rootDir, QString* resolvedLuaRootOut = nullptr);

/** @brief Returns true when `libgridlock_lua.{so,dylib,dll}` is present in @p installDir or standard plugin paths. */
[[nodiscard]] bool isLuaHostAvailable(const QString& installDir);

/**
 * @brief Installs a Lua-only plugin directory into `<destPluginsDir>/<pluginSlug>/` without invoking any compiler.
 *
 * Copies `init.lua` (or promotes a single top-level `*.lua` file to `init.lua`) and supporting `.lua` modules
 * while skipping `.git/` and symbolic links.
 */
[[nodiscard]] bool installLuaPluginDirectory(const QString& sourceDir,
                                             const QString& destPluginsDir,
                                             const QString& pluginSlug,
                                             QString* installedInitPathOut,
                                             QString* sha256Out,
                                             QString* errorOut);

/**
 * @brief Installs a single local `.lua` script file into `<destPluginsDir>/<pluginSlug>/init.lua`.
 */
[[nodiscard]] bool installRawLuaFile(const QString& localLuaFile,
                                     const QString& destPluginsDir,
                                     const QString& pluginSlug,
                                     QString* installedInitPathOut,
                                     QString* sha256Out,
                                     QString* errorOut);

}  // namespace gridlock::core::plugins
