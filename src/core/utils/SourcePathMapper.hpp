/// @file SourcePathMapper.hpp
/// @brief DWARF build-time to local source-path remapping and GDB/MI `-gdb-set substitute-path` command synthesis.

#pragma once

#include <QString>
#include <QStringList>
#include <utility>
#include <vector>

namespace gridlock::core::utils {

/// @brief Pair of `{from_prefix, to_prefix}` for DWARF build-time to local source-path remapping.
using SourceSubstitution = std::pair<QString, QString>;

/// @brief Translates DWARF build-time file paths to local filesystem paths and generates sanitized GDB/MI `-gdb-set substitute-path` commands.
class SourcePathMapper {
 public:
  /// @brief Normalizes `prefix` by converting backslashes to forward slashes and stripping trailing slashes (preserving root `/`).
  /// @param prefix Raw directory path prefix.
  /// @returns Normalized path prefix.
  [[nodiscard]] static QString normalizePrefix(const QString& prefix);

  /// @brief Remaps `path` using the longest matching `from_prefix` in `rules`.
  /// @par Boundary Matching
  /// Matches strictly on exact equality or a `/` directory boundary so `/tmp/mfem-4.9` never
  /// accidentally matches `/tmp/mfem-4.90/foo.cpp`.
  /// @param path Input DWARF source path.
  /// @param rules Ordered `{from_prefix, to_prefix}` substitution rules.
  /// @returns Remapped path, or `path` unchanged when no rule matches.
  [[nodiscard]] static QString remapPath(const QString& path,
                                         const std::vector<SourceSubstitution>& rules);

  /// @brief Formats a single GDB/MI `-gdb-set substitute-path "<from>" "<to>"\n` command.
  /// @par Injection Guard
  /// Rejects empty prefixes or embedded newlines/NUL bytes to prevent GDB/MI command injection.
  /// @param fromPrefix DWARF build-time path prefix.
  /// @param toPrefix Local filesystem path prefix.
  /// @returns Formatted MI command string, or empty string if rejected.
  [[nodiscard]] static QString formatGdbSubstitutePathMi(const QString& fromPrefix,
                                                         const QString& toPrefix);

  /// @brief Builds GDB/MI `-gdb-set substitute-path` commands for all valid entries in `rules`.
  /// @param rules Ordered substitution pairs.
  /// @returns Validated GDB/MI command strings.
  [[nodiscard]] static QStringList buildGdbSubstitutePathCommands(
      const std::vector<SourceSubstitution>& rules);
};

}  // namespace gridlock::core::utils
