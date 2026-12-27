#pragma once

/**
 * @file ToolchainRunnerCommon.hpp
 * @brief Internal helpers shared across `ToolchainRunnerCommon.cpp`, `CargoBuildRunner.cpp`,
 *        `OdinBuildRunner.cpp`, and `ZigBuildRunner.cpp`.
 */

#include "ToolchainBuildRunner.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core::toolchain_runner_detail {

inline constexpr qint64 kMaxDiscoveryBytes = 8 * 1024 * 1024;
inline constexpr int kToolProbeTimeoutMs = 1500;

[[nodiscard]] QString formatShellCommand(const QString& program, const QStringList& args);

[[nodiscard]] QString probeToolFirstLine(const QString& exe,
                                         const QStringList& args,
                                         bool* exitOkOut = nullptr,
                                         int timeoutMs = kToolProbeTimeoutMs);

[[nodiscard]] QString resolveRustupExecutable();

[[nodiscard]] QString resolveExecutable(const QString& customPath, const QString& defaultName);

[[nodiscard]] BuildCommandSpec makeSafeCleanFileSpec(BuildToolKind kind,
                                                     const QString& workspaceRoot,
                                                     const QString& workDir,
                                                     const QString& candidatePath,
                                                     QString* errorOut);

}  // namespace gridlock::core::toolchain_runner_detail
