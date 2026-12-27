#pragma once

/**
 * @file NativeBuildProviderHelpers.hpp
 * @brief Shared internal helpers for built-in native build system providers.
 */

#include "IBuildSystemProvider.hpp"
#include "../../utils/WorkspaceSecurityGuard.hpp"

#include <cstdint>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>

namespace gridlock::core::detail {

inline QString trustRootForContext(const BuildContext& ctx) {
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return ctx.workspaceRoot.trimmed();
  if (!ctx.projectRoot.trimmed().isEmpty()) return ctx.projectRoot.trimmed();
  const QFileInfo fi(ctx.targetPath.trimmed());
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
}

inline QString effectiveRootForContext(const BuildContext& ctx) {
  if (!ctx.projectRoot.trimmed().isEmpty()) return QDir::cleanPath(ctx.projectRoot.trimmed());
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return QDir::cleanPath(ctx.workspaceRoot.trimmed());
  const QFileInfo fi(ctx.targetPath.trimmed());
  return QDir::cleanPath(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
}

inline bool isRunnableElfFile(const QString& path) {
  const QFileInfo fi(path);
  if (!fi.exists() || !fi.isFile() || !fi.isExecutable() || fi.size() < 20) return false;
  const QString name = fi.fileName();
  if (name.endsWith(QStringLiteral(".so")) || name.contains(QStringLiteral(".so.")) ||
      name.endsWith(QStringLiteral(".o")) || name.endsWith(QStringLiteral(".a"))) {
    return false;
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray hdr = f.read(20);
  if (hdr.size() < 20 || hdr[0] != '\x7f' || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return false;
  const auto eType = static_cast<uint16_t>(
      static_cast<uint8_t>(hdr[16]) | (static_cast<uint16_t>(static_cast<uint8_t>(hdr[17])) << 8U));
  return eType == 2U || eType == 3U;
}

inline BuildCommandSpec makeNativeBuildSpec(BuildToolKind kind,
                                            const QString& providerId,
                                            const QString& program,
                                            const QStringList& args,
                                            const QString& workDir,
                                            const QString& buildDir = QString()) {
  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.providerId = providerId;
  spec.program = program;
  spec.arguments = args;
  spec.workingDirectory = workDir;
  spec.resolvedBuildDir = buildDir.isEmpty() ? workDir : buildDir;
  spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(program, args);
  return spec;
}

}  // namespace gridlock::core::detail
