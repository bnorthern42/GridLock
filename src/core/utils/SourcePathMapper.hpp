#pragma once

#include <QString>
#include <QStringList>
#include <utility>
#include <vector>

namespace gridlock::core::utils {

/// Pair of `{from_prefix, to_prefix}` for DWARF build-time to local source-path remapping.
using SourceSubstitution = std::pair<QString, QString>;

/**
 * @brief Translates DWARF build-time file paths to local filesystem paths and
 *        generates GDB/MI `-gdb-set substitute-path` commands.
 */
class SourcePathMapper {
 public:
  /**
   * @brief Normalizes a path prefix by converting backslashes to forward slashes
   *        and stripping trailing slashes (except root `/`).
   */
  [[nodiscard]] static QString normalizePrefix(const QString& prefix);

  /**
   * @brief Remaps `path` using the longest matching `from_prefix` in `rules`.
   *
   * Matches only on exact path equality or a `/` directory boundary so
   * `/tmp/mfem-4.9` never accidentally matches `/tmp/mfem-4.90/foo.cpp`.
   * Returns `path` unchanged if no rule matches.
   */
  [[nodiscard]] static QString remapPath(const QString& path,
                                         const std::vector<SourceSubstitution>& rules);

  /**
   * @brief Formats a single GDB/MI `-gdb-set substitute-path "<from>" "<to>"\n` command.
   *
   * Rejects empty prefixes or strings containing newlines / NUL bytes to prevent
   * GDB/MI command injection.
   */
  [[nodiscard]] static QString formatGdbSubstitutePathMi(const QString& fromPrefix,
                                                         const QString& toPrefix);

  /**
   * @brief Builds GDB/MI `-gdb-set substitute-path` commands for all valid rules.
   */
  [[nodiscard]] static QStringList buildGdbSubstitutePathCommands(
      const std::vector<SourceSubstitution>& rules);
};

}  // namespace gridlock::core::utils
