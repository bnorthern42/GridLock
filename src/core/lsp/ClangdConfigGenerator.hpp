#pragma once

#include <QString>

namespace gridlock::core {

struct ClangdCalmConfigOptions {
  bool inlayBlockEnd = false;
  bool inlayDefaultArguments = false;
  int inlayTypeNameLimit = 24;
  /// Major clangd version (0 = unknown/latest, emit all calm defaults).
  int clangdMajorVersion = 0;
};

/// Generates a calm clangd YAML configuration string with version-gated keys.
[[nodiscard]] QString generateCalmClangdYaml(const ClangdCalmConfigOptions& opts = {});

/// Writes the managed clangd YAML config to @p configPath (creating parent dirs).
bool writeManagedClangdConfig(const QString& configPath,
                              const ClangdCalmConfigOptions& opts = {});

/// Probes `clangd --version` (cached per binary path) and returns the major version, or 0 if unknown.
[[nodiscard]] int detectClangdMajorVersion(const QString& clangdBin);

/// Returns true if @p cursorOffset (UTF-16 index into @p text) lies inside a C/C++ comment or string/char literal.
[[nodiscard]] bool isInsideCommentOrString(const QString& text, int cursorOffset);

}  // namespace gridlock::core
