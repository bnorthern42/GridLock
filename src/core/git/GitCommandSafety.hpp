/**
 * @file GitCommandSafety.hpp
 * @brief Shared Git subprocess hardening helpers: safe -c config overrides,
 *        ref/SHA argument validation, diff flags, environment hygiene, and
 *        non-blocking timeout/teardown utilities.
 */

#pragma once

#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <functional>

namespace gridlock::core::git {

/**
 * @brief Returns `-c key=value` prefix arguments to prepend before a Git
 *        subcommand.
 *
 * When @p trustedWriteOp is false (all read-only background probes AND all
 * commands in untrusted workspaces), disables every config-driven execution
 * vector (`core.fsmonitor`, `core.hooksPath`, `core.sshCommand`,
 * `diff.external`, `credential.helper`, `gpg.program`, `gpg.ssh.program`)
 * alongside `core.pager=cat` and `core.quotePath=false`.
 *
 * When @p trustedWriteOp is true (explicit user-triggered write/network
 * operations in a trusted workspace), keeps `core.pager=cat` and
 * `core.quotePath=false` without overriding intentional hooks, SSH, or GPG
 * signing configuration.
 */
QStringList gitHardeningPrefixArgs(bool trustedWriteOp = false);

/**
 * @brief Returns `-c` prefix arguments safe for `git clone` operations.
 *
 * Always disables `core.symlinks`, `core.fsmonitor`, `core.hooksPath`, and
 * interactive pagers. When @p allowRemoteAuth is false, also disables
 * `core.sshCommand` and `credential.helper`.
 */
QStringList gitSafeClonePrefixArgs(bool allowRemoteAuth = false);

/**
 * @brief Returns `--no-ext-diff` and `--no-textconv` for read-only diff/show
 *        invocations so malicious `.gitattributes` textconv filters or
 *        external diff drivers cannot execute.
 */
QStringList gitReadOnlyDiffFlags();

/**
 * @brief Returns true if the Git subcommand in @p subcommandArgs is a
 *        user-triggered write/network operation that legitimately uses
 *        hooks, GPG signing, SSH, or credential helpers in a trusted workspace.
 */
bool isGitTrustedWriteSubcommand(const QStringList& subcommandArgs);

/**
 * @brief Convenience builder that prepends `gitHardeningPrefixArgs(trustedWriteOp)`
 *        before @p subcommandArgs.
 */
QStringList buildHardenedGitArgs(const QStringList& subcommandArgs, bool trustedWriteOp = false);

/**
 * @brief Validates a Git ref, branch/tag name, or commit SHA against option
 *        injection (leading `-`), NUL/control characters, and whitespace.
 */
bool isValidGitRefOrSha(QStringView ref);

/**
 * @brief Validates a single Git file path or output directory argument so it
 *        cannot be parsed as a leading `-` option or contain control bytes.
 */
bool isSafeGitPathArg(QStringView path);

/**
 * @brief Appends `"--"` followed by @p paths to @p baseArgs (unless `"--"` is
 *        already present at the end of @p baseArgs).
 */
QStringList ensureDoubleDashBeforePaths(const QStringList& baseArgs, const QStringList& paths);

/**
 * @brief Applies non-interactive, deterministic locale/pager environment
 *        settings for Git subprocesses (`GIT_TERMINAL_PROMPT=0`,
 *        `GIT_PAGER=cat`, `PAGER=cat`, and `LC_MESSAGES=C` + `LC_NUMERIC=C`
 *        while preserving UTF-8 `LC_CTYPE` instead of setting ASCII `LC_ALL=C`).
 */
void applySafeGitEnvironment(QProcessEnvironment& env, bool forceEnglishMessages = true);

/**
 * @brief Builds the `--pretty=format:...` string for history log inspection.
 *        Omits `%G?` and `%GS` when @p trustedWorkspace is false so untrusted
 *        repositories never trigger GPG signature verification hooks.
 */
QString buildGitHistoryLogFormat(bool trustedWorkspace);

/**
 * @brief Attaches a single-shot timeout timer to @p proc that invokes
 *        @p onTimeout (if provided) and tears down @p proc safely via
 *        `cancelGitProcessAsync` without destroying a live `QProcess`.
 */
void attachGitProcessTimeout(QProcess* proc, int timeoutMs,
                             std::function<void()> onTimeout = {});

/**
 * @brief Cancels a running Git `QProcess` safely and defers `deleteLater()`
 *        until the process exits (wrapper around `cancelGitProcessAsync`).
 */
void terminateGitProcessSafely(QProcess* proc);

}  // namespace gridlock::core::git
