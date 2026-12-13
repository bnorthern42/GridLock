// Detection, staging, and direct installation helpers for Lua-only remote
// plugins.

#pragma once

#include <QString>

namespace gridlock::core::plugins {

// Returns true when `url` targets a raw `.lua` file (`file://` or `https://`
// ending in `.lua`).
[[nodiscard]] bool isRawLuaFileUrl(const QString& url);

// Returns true when `rootDir` (or `<rootDir>/plugin`) contains Lua scripts
// (`init.lua` or `*.lua`) and zero C/C++ build manifests (`meson.build`,
// `CMakeLists.txt`, `Makefile`) or native sources, setting `resolvedLuaRootOut`
// when non-null.
[[nodiscard]] bool isLuaOnlyPluginDirectory(const QString& rootDir, QString* resolvedLuaRootOut = nullptr);

// Returns true when `libgridlock_lua.{so,dylib,dll}` is present in
// `installDir` or standard plugin discovery paths.
[[nodiscard]] bool isLuaHostAvailable(const QString& installDir);

// Installs a Lua-only plugin directory into `<destPluginsDir>/<pluginSlug>/`
// without invoking a compiler.
//
// Copies `init.lua` (or promotes a single top-level `*.lua` file to `init.lua`)
// and supporting `.lua` modules while skipping `.git/` and symbolic links to
// prevent symlink traversal outside `sourceDir`.
[[nodiscard]] bool installLuaPluginDirectory(const QString& sourceDir,
                                             const QString& destPluginsDir,
                                             const QString& pluginSlug,
                                             QString* installedInitPathOut,
                                             QString* sha256Out,
                                             QString* errorOut);

// Installs a single local `.lua` script file into
// `<destPluginsDir>/<pluginSlug>/init.lua` and computes its SHA-256 digest.
[[nodiscard]] bool installRawLuaFile(const QString& localLuaFile,
                                     const QString& destPluginsDir,
                                     const QString& pluginSlug,
                                     QString* installedInitPathOut,
                                     QString* sha256Out,
                                     QString* errorOut);

}  // namespace gridlock::core::plugins
