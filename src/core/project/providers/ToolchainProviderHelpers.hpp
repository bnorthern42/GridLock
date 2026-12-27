#pragma once

/**
 * @file ToolchainProviderHelpers.hpp
 * @brief Shared internal helpers for `CargoBuildProvider`, `OdinBuildProvider`, and `ZigBuildProvider`.
 */

#include "IBuildSystemProvider.hpp"
#include "../ExternalToolchainTypes.hpp"

#include <QFileInfo>
#include <QString>

namespace gridlock::core::toolchain_provider_detail {

[[nodiscard]] inline QString trustRootForContext(const BuildContext& ctx) {
  if (!ctx.workspaceRoot.trimmed().isEmpty()) return ctx.workspaceRoot.trimmed();
  if (!ctx.projectRoot.trimmed().isEmpty()) return ctx.projectRoot.trimmed();
  const QFileInfo fi(ctx.targetPath.trimmed());
  return fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
}

[[nodiscard]] inline ToolchainWorkspaceSettings applyProfileDefaults(ToolchainWorkspaceSettings s,
                                                                     BuildToolKind kind,
                                                                     BuildProfile profile) {
  if (profile == BuildProfile::Release) {
    if (kind == BuildToolKind::Cargo && s.cargoProfile == QLatin1String("dev")) {
      s.cargoProfile = QStringLiteral("release");
    } else if (kind == BuildToolKind::Odin && s.odinDebugPreset) {
      s.odinDebugPreset = false;
      s.odinOptMode = QStringLiteral("speed");
    } else if (kind == BuildToolKind::Zig && s.zigOptimize == QLatin1String("Debug")) {
      s.zigOptimize = QStringLiteral("ReleaseFast");
    }
  }
  return s;
}

[[nodiscard]] inline QString effectiveOverrideForProvider(const BuildContext& ctx,
                                                          const QString& providerOverride) {
  if (!ctx.buildSystemOverride.trimmed().isEmpty() &&
      ctx.buildSystemOverride.trimmed().compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0) {
    return ctx.buildSystemOverride.trimmed();
  }
  return providerOverride;
}

}  // namespace gridlock::core::toolchain_provider_detail
