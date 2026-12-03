/**
 * @file WorkspaceSecurityGuard.hpp
 * @brief Centralized security guardrails for path-traversal containment, POSIX shell quoting,
 *        Trojan Source bidirectional Unicode detection (CVE-2021-42574), and ANSI/OSC sanitization.
 */

#pragma once

#include <QString>
#include <QStringView>
#include <QVector>

namespace gridlock::core::utils {

/** @brief Location and codepoint metadata for a detected Unicode bidirectional control character. */
struct BidiControlMatch {
  int line = 1;           ///< 1-based line number.
  int column = 0;         ///< 0-based UTF-16 column offset within the line.
  char32_t codePoint = 0; ///< Unicode scalar value (U+202A..U+202E or U+2066..U+2069).
  QString codePointHex;   ///< Formatted U+XXXX string.
  QString description;    ///< Human-readable Unicode control name.
};

/** @brief Result of canonical path-containment validation against a root directory. */
struct ContainedPathResult {
  bool valid = false;
  QString canonicalPath;
  QString errorMessage;
};

/**
 * @class WorkspaceSecurityGuard
 * @brief Stateless security helpers protecting workspace boundaries, shell commands, editors, and consoles.
 */
class WorkspaceSecurityGuard {
 public:
  /**
   * @brief Resolves @p candidatePath against @p rootDir and verifies the canonical result stays
   *        strictly within @p rootDir (rejecting `../`, mixed `..\\..`, and escaping symlinks).
   */
  static ContainedPathResult resolveContainedPath(const QString& rootDir,
                                                  const QString& candidatePath);

  /**
   * @brief Escapes @p arg with POSIX single-quote semantics (`'...'`, internal `'` -> `'\\''`)
   *        so command substitutions (`$(...)`, backticks), `$VAR`, and `;` cannot execute in `/bin/sh`.
   */
  static QString shellQuotePosix(const QString& arg);

  /**
   * @brief Scans @p text for Trojan Source Unicode bidirectional override/isolate controls
   *        (`U+202A`..`U+202E`, `U+2066`..`U+2069`) and returns exact 1-based line and 0-based column spans.
   */
  static QVector<BidiControlMatch> detectBidiControls(QStringView text);

  /**
   * @brief Strips ANSI CSI, OSC (`ESC ] ... BEL/ST`), DCS (`ESC P ... ST`), APC/PM, and raw C0 control
   *        characters (`< 0x20` except `\\t`, `\\n`, `\\r`) from untrusted process output.
   */
  static QString sanitizeProcessOutput(const QString& raw);
};

}  // namespace gridlock::core::utils
