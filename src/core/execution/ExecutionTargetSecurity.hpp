/**
 * @file ExecutionTargetSecurity.hpp
 * @brief Shared input validation and argv-only flag tokenization for execution targets.
 */

#pragma once

#include <QString>
#include <QStringList>

namespace gridlock::core::execution {

/// @brief Validates an identifier (host, username, instance, remote, project, image, build target).
/// Rejects empty values, leading `-` option injection, control chars, whitespace, and shell metacharacters.
[[nodiscard]] bool validateSafeToken(const QString& value,
                                     const QString& fieldName,
                                     bool allowColonSlashDot,
                                     QString* outError = nullptr);

/// @brief Validates a local or remote filesystem path for safe argv usage (no NUL, CR/LF, or shell metachars).
[[nodiscard]] bool validateSafePathArg(const QString& value,
                                       const QString& fieldName,
                                       bool rejectLeadingDash,
                                       QString* outError = nullptr);

/// @brief Validates a `hostPort:containerPort` or `port` mapping string.
[[nodiscard]] bool validatePortMapping(const QString& mapping, QString* outError = nullptr);

/// @brief Validates a user/UID/GID specification (`uid`, `uid:gid`, or `user`).
[[nodiscard]] bool validateUserSpec(const QString& spec, QString* outError = nullptr);

/// @brief Parses CLI flags or program arguments into safe argv tokens without `/bin/sh`.
/// Rejects unquoted shell metacharacters (`;`, `|`, `&`, backtick, `$(`, `<`, `>`, CR/LF)
/// and unbalanced quotes.
[[nodiscard]] bool parseSafeArgvTokens(const QString& raw,
                                       QStringList* outTokens,
                                       bool rejectShellMetachars,
                                       QString* outError = nullptr);

/// @brief Returns true if @p key represents a forbidden plaintext credential key.
[[nodiscard]] bool isForbiddenCredentialKey(const QString& key);

}  // namespace gridlock::core::execution
