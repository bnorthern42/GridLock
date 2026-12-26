/// @file WorkspaceSecurityGuard.hpp
/// @brief Centralized security guardrails for POSIX shell quoting, Trojan Source bidirectional Unicode detection (CVE-2021-42574), and ANSI/OSC sanitization.

#pragma once

#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

namespace gridlock::core::utils {

/// @brief Location and codepoint metadata for a detected Unicode bidirectional control character.
struct BidiControlMatch {
  /// @brief 1-based source line number containing the control character.
  int line = 1;
  /// @brief 0-based UTF-16 column offset within `line`.
  int column = 0;
  /// @brief Unicode scalar value (`U+202A..U+202E` or `U+2066..U+2069`).
  char32_t codePoint = 0;
  /// @brief Formatted `U+XXXX` hexadecimal codepoint label.
  QString codePointHex;
  /// @brief Human-readable Unicode bidirectional control name.
  QString description;
};

/// @brief Stateless, thread-safe security utilities for shell quoting, Trojan Source detection, and terminal escape sanitization across build commands, editors, and consoles.
class WorkspaceSecurityGuard {
 public:
  /// @brief Quotes `arg` using POSIX single-quote semantics (`'...'`, escaping `'` as `'\''`).
  /// @par Security
  /// Prevents command substitution (`$(...)`, backticks), `$VAR` expansion, and shell metacharacters.
  /// @param arg Raw argument string.
  /// @returns POSIX shell-quoted string.
  static QString shellQuotePosix(const QString& arg);

  /// @brief Formats a display-only shell command preview for `program` and `args`, quoting any
  ///        token outside the strict POSIX safe bareword charset via `shellQuotePosix()`.
  static QString formatShellCommandPreview(const QString& program, const QStringList& args);

  /// @brief Validates that `candidatePath` resolves strictly inside `workspaceRoot`.
  /// @par Security
  /// Rejects control characters, `..` traversal escaping `workspaceRoot`, symlinks resolving
  /// outside `workspaceRoot`, `workspaceRoot` itself, and directories when `allowDirectory == false`.
  [[nodiscard]] static bool validatePathWithinWorkspace(const QString& candidatePath,
                                                        const QString& workspaceRoot,
                                                        QString* resolvedPathOut = nullptr,
                                                        QString* errorOut = nullptr,
                                                        bool allowDirectory = false);

  /// @brief Scans `text` in O(N) time for Trojan Source bidirectional override/isolate controls (`U+202A..U+202E`, `U+2066..U+2069`, CVE-2021-42574).
  /// @param text Source text view to scan.
  /// @returns All detected bidirectional control spans.
  static QVector<BidiControlMatch> detectBidiControls(QStringView text);

  /// @brief Strips ANSI CSI, OSC (`ESC ] ... BEL/ST`), DCS (`ESC P ... ST`), APC/PM sequences, and raw C0 control bytes (`< 0x20` except `\t`, `\n`, `\r`) from untrusted process output.
  /// @param raw Untrusted process stdout/stderr string.
  /// @returns Sanitized plain-text string.
  static QString sanitizeProcessOutput(const QString& raw);
};

}  // namespace gridlock::core::utils
