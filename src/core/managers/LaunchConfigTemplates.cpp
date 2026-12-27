/**
 * @file LaunchConfigTemplates.cpp
 * @brief Implementation of dynamic Run/Debug configuration templates backed by `BuildSystemRegistry`.
 */

#include "LaunchConfigTemplates.hpp"

#include "../project/MakeAutotoolsDetector.hpp"
#include "../project/ToolchainProjectDetector.hpp"
#include "../project/providers/BuildSystemRegistry.hpp"

#include <QSet>

namespace gridlock::core {

namespace {

bool isNativeFamilyId(const QString& id) {
  return id == QLatin1String("native") || id == QLatin1String("cmake") ||
         id == QLatin1String("meson") || id == QLatin1String("ninja") ||
         id == QLatin1String("bazel") || id == QLatin1String("xmake") ||
         id == QLatin1String("spack") || id == QLatin1String("single_file_mpi") ||
         LaunchConfigParallel::isParallelProviderId(id);
}

bool isBuiltInHandledId(const QString& id) {
  return isNativeFamilyId(id) || id == QLatin1String("make") ||
         id == QLatin1String("autotools") || id == QLatin1String("cargo") ||
         id == QLatin1String("odin") || id == QLatin1String("zig") ||
         id == QLatin1String("fpm") || id == QLatin1String("generic_script");
}

}  // namespace

QVector<LaunchConfigTemplate> buildLaunchConfigTemplates(
    const BuildSystemRegistry& registry,
    bool includeGenericScript) {
  const auto providers = registry.providers();
  QSet<QString> registeredIds;
  for (const auto& p : providers) {
    if (p) registeredIds.insert(p->id().trimmed().toLower());
  }

  QVector<LaunchConfigTemplate> out;

  // 1. C/C++ Application (CMake / Meson / Ninja / Bazel / Xmake / Spack / Single-File MPI).
  if (registeredIds.contains(QStringLiteral("cmake")) ||
      registeredIds.contains(QStringLiteral("meson")) ||
      registeredIds.contains(QStringLiteral("ninja")) ||
      registeredIds.contains(QStringLiteral("bazel")) ||
      registeredIds.contains(QStringLiteral("single_file_mpi"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("native_cpp"),
        QStringLiteral("native"),
        QStringLiteral("C/C++ Application"),
        QStringLiteral("C/C++ Application"),
        QStringLiteral("C/C++ Application"),
        true,
        true,
        false,
    });
  }

  // 1b. Parallel Runtime Templates (MPI, OpenMP, Hybrid MPI + OpenMP, Pthreads / Multi-Threaded).
  out.append(LaunchConfigTemplate{
      QStringLiteral("mpi_app"),
      QStringLiteral("mpi"),
      QStringLiteral("MPI Application"),
      QStringLiteral("MPI Application"),
      QStringLiteral("MPI Application"),
      true,
      true,
      false,
  });
  out.append(LaunchConfigTemplate{
      QStringLiteral("openmp_app"),
      QStringLiteral("openmp"),
      QStringLiteral("OpenMP Application"),
      QStringLiteral("OpenMP Application"),
      QStringLiteral("OpenMP Application"),
      true,
      true,
      false,
  });
  out.append(LaunchConfigTemplate{
      QStringLiteral("hybrid_mpi_openmp"),
      QStringLiteral("hybrid_mpi_openmp"),
      QStringLiteral("Hybrid MPI + OpenMP"),
      QStringLiteral("Hybrid MPI + OpenMP"),
      QStringLiteral("Hybrid MPI + OpenMP"),
      true,
      true,
      false,
  });
  out.append(LaunchConfigTemplate{
      QStringLiteral("pthreads_app"),
      QStringLiteral("pthreads"),
      QStringLiteral("Pthreads / Multi-Threaded"),
      QStringLiteral("Pthreads / Multi-Threaded"),
      QStringLiteral("Pthreads Application"),
      true,
      true,
      false,
  });

  // 2. GNU Make / Autotools Target.
  if (registeredIds.contains(QStringLiteral("make")) ||
      registeredIds.contains(QStringLiteral("autotools"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("make_autotools"),
        registeredIds.contains(QStringLiteral("make")) ? QStringLiteral("make") : QStringLiteral("autotools"),
        QStringLiteral("GNU Make / Autotools Target"),
        QStringLiteral("GNU Make / Autotools"),
        QStringLiteral("Make / Autotools Target"),
        true,
        true,
        false,
    });
  }

  // 3. Rust (Cargo).
  if (registeredIds.contains(QStringLiteral("cargo"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("cargo"),
        QStringLiteral("cargo"),
        QStringLiteral("Rust (Cargo)"),
        QStringLiteral("Rust (Cargo)"),
        QStringLiteral("Rust Application"),
        true,
        true,
        false,
    });
  }

  // 4. Odin.
  if (registeredIds.contains(QStringLiteral("odin"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("odin"),
        QStringLiteral("odin"),
        QStringLiteral("Odin"),
        QStringLiteral("Odin"),
        QStringLiteral("Odin Application"),
        false,
        true,
        false,
    });
  }

  // 5. Zig.
  if (registeredIds.contains(QStringLiteral("zig"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("zig"),
        QStringLiteral("zig"),
        QStringLiteral("Zig"),
        QStringLiteral("Zig"),
        QStringLiteral("Zig Application"),
        false,
        true,
        false,
    });
  }

  // 6. Fortran (FPM).
  if (registeredIds.contains(QStringLiteral("fpm"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("fpm"),
        QStringLiteral("fpm"),
        QStringLiteral("Fortran (FPM)"),
        QStringLiteral("Fortran (FPM)"),
        QStringLiteral("Fortran Application"),
        true,
        true,
        false,
    });
  }

  // 7. Custom Build Script (GenericScriptBuildProvider).
  if (includeGenericScript && registeredIds.contains(QStringLiteral("generic_script"))) {
    out.append(LaunchConfigTemplate{
        QStringLiteral("generic_script"),
        QStringLiteral("generic_script"),
        QStringLiteral("Custom Build Script"),
        QStringLiteral("Custom Build Script"),
        QStringLiteral("Custom Build Script"),
        true,
        true,
        false,
    });
  }

  // 8. Dynamically registered plugin providers (ABI v2.2 IBuildSystemProvider).
  for (const auto& p : providers) {
    if (!p) continue;
    const QString pid = p->id().trimmed().toLower();
    if (pid.isEmpty() || isBuiltInHandledId(pid)) continue;
    const QString label = p->displayName().trimmed().isEmpty() ? pid : p->displayName().trimmed();
    out.append(LaunchConfigTemplate{
        pid,
        pid,
        label,
        label,
        label,
        true,
        true,
        true,
    });
  }

  // 9. Attach / Remote Target.
  out.append(LaunchConfigTemplate{
      QStringLiteral("attach_remote"),
      QStringLiteral("attach_remote"),
      QStringLiteral("Attach / Remote Target"),
      QStringLiteral("Attach / Remote"),
      QStringLiteral("Attach / Remote Target"),
      true,
      false,
      false,
  });

  return out;
}

LaunchConfiguration createConfigurationFromTemplate(
    const LaunchConfigTemplate& tmpl,
    const QString& workspacePath,
    const QString& uniqueId) {
  LaunchConfiguration cfg;
  cfg.id = uniqueId;
  cfg.name = tmpl.defaultConfigName.trimmed().isEmpty() ? tmpl.displayName : tmpl.defaultConfigName;
  cfg.providerId = tmpl.providerId.trimmed().isEmpty() ? QStringLiteral("native") : tmpl.providerId.trimmed().toLower();
  cfg.workingDirectory = workspacePath.trimmed();
  cfg.mpiRanks = 1;
  cfg.buildProfile = QStringLiteral("Debug");
  cfg.parallel.mode = LaunchConfigParallel::modeFromProviderId(cfg.providerId);
  if (cfg.parallel.mode == ParallelRuntimeMode::Mpi) {
    cfg.mpiRanks = 4;
    cfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    cfg.parallel.mpi.launcherFamily = QStringLiteral("auto");
  } else if (cfg.parallel.mode == ParallelRuntimeMode::OpenMp) {
    cfg.mpiRanks = 1;
    cfg.parallel.openmp.numThreads = 4;
    cfg.parallel.openmp.procBind = QStringLiteral("close");
    cfg.parallel.openmp.places = QStringLiteral("cores");
  } else if (cfg.parallel.mode == ParallelRuntimeMode::HybridMpiOpenMp) {
    cfg.mpiRanks = 2;
    cfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    cfg.parallel.mpi.launcherFamily = QStringLiteral("auto");
    cfg.parallel.openmp.numThreads = 2;
    cfg.parallel.openmp.procBind = QStringLiteral("close");
    cfg.parallel.openmp.places = QStringLiteral("cores");
  } else if (cfg.parallel.mode == ParallelRuntimeMode::Pthreads) {
    cfg.mpiRanks = 1;
    cfg.parallel.pthreads.schedulerLocking = QStringLiteral("step");
  }
  if (tmpl.defaultBuildBeforeLaunch) {
    cfg.beforeLaunchSteps = LaunchConfigManager::defaultBeforeLaunchStepsForProvider(cfg.providerId);
  }
  return cfg;
}

QString templateGroupForProviderId(const QString& providerId) {
  const QString id = providerId.trimmed().toLower();
  if (id == QLatin1String("mpi")) return QStringLiteral("MPI Application");
  if (id == QLatin1String("openmp")) return QStringLiteral("OpenMP Application");
  if (id == QLatin1String("hybrid_mpi_openmp")) return QStringLiteral("Hybrid MPI + OpenMP");
  if (id == QLatin1String("pthreads")) return QStringLiteral("Pthreads / Multi-Threaded");
  if (id.isEmpty() || isNativeFamilyId(id)) return QStringLiteral("C/C++ Application");
  if (id == QLatin1String("make") || id == QLatin1String("autotools")) {
    return QStringLiteral("GNU Make / Autotools");
  }
  if (id == QLatin1String("cargo")) return QStringLiteral("Rust (Cargo)");
  if (id == QLatin1String("odin")) return QStringLiteral("Odin");
  if (id == QLatin1String("zig")) return QStringLiteral("Zig");
  if (id == QLatin1String("fpm")) return QStringLiteral("Fortran (FPM)");
  if (id == QLatin1String("generic_script")) return QStringLiteral("Custom Build Script");
  if (id == QLatin1String("attach_remote")) return QStringLiteral("Attach / Remote");
  if (const auto provider = BuildSystemRegistry::instance().providerById(id)) {
    return provider->displayName();
  }
  return id;
}

QString providerDisplayBadge(const QString& providerId) {
  const QString id = providerId.trimmed().toLower();
  if (id.isEmpty() || id == QLatin1String("native")) return QStringLiteral("C/C++");
  if (id == QLatin1String("cmake")) return QStringLiteral("CMake");
  if (id == QLatin1String("meson")) return QStringLiteral("Meson");
  if (id == QLatin1String("ninja")) return QStringLiteral("Ninja");
  if (id == QLatin1String("bazel")) return QStringLiteral("Bazel");
  if (id == QLatin1String("xmake")) return QStringLiteral("Xmake");
  if (id == QLatin1String("spack")) return QStringLiteral("Spack");
  if (id == QLatin1String("single_file_mpi") || id == QLatin1String("mpi")) return QStringLiteral("MPI");
  if (id == QLatin1String("openmp")) return QStringLiteral("OpenMP");
  if (id == QLatin1String("hybrid_mpi_openmp")) return QStringLiteral("Hybrid");
  if (id == QLatin1String("pthreads")) return QStringLiteral("Pthreads");
  if (id == QLatin1String("make")) return QStringLiteral("Make");
  if (id == QLatin1String("autotools")) return QStringLiteral("Autotools");
  if (id == QLatin1String("cargo")) return QStringLiteral("Cargo");
  if (id == QLatin1String("odin")) return QStringLiteral("Odin");
  if (id == QLatin1String("zig")) return QStringLiteral("Zig");
  if (id == QLatin1String("fpm")) return QStringLiteral("FPM");
  if (id == QLatin1String("generic_script")) return QStringLiteral("Script");
  if (id == QLatin1String("attach_remote")) return QStringLiteral("Attach");
  if (const auto provider = BuildSystemRegistry::instance().providerById(id)) {
    return provider->displayName();
  }
  return id;
}

bool isToolchainProviderId(const QString& providerId) {
  const QString id = providerId.trimmed().toLower();
  return id == QLatin1String("cargo") || id == QLatin1String("rust_standalone") ||
         id == QLatin1String("odin") || id == QLatin1String("zig") ||
         id == QLatin1String("zig_standalone");
}

bool isMakeAutotoolsProviderId(const QString& providerId) {
  const QString id = providerId.trimmed().toLower();
  return id == QLatin1String("make") || id == QLatin1String("autotools");
}

QString detectPreferredProviderForWorkspace(
    const QString& workspacePath,
    const QString& targetPath,
    const QString& familyHint) {
  const QString hint = familyHint.trimmed().toLower();
  const QString probe = !targetPath.trimmed().isEmpty() ? targetPath.trimmed() : workspacePath.trimmed();

  if (hint == QLatin1String("toolchain")) {
    const auto det = ToolchainProjectDetector::detectProject(probe, workspacePath.trimmed());
    switch (det.kind) {
      case ToolchainBuildKind::Odin:
        return QStringLiteral("odin");
      case ToolchainBuildKind::ZigBuild:
      case ToolchainBuildKind::ZigStandalone:
        return QStringLiteral("zig");
      case ToolchainBuildKind::Cargo:
      case ToolchainBuildKind::RustStandalone:
      default:
        return QStringLiteral("cargo");
    }
  }

  if (hint == QLatin1String("make_autotools")) {
    const auto det = MakeAutotoolsDetector::detectProject(probe, workspacePath.trimmed());
    if (det.kind == MakeAutotoolsProjectKind::AutotoolsUnconfigured ||
        det.kind == MakeAutotoolsProjectKind::AutotoolsConfigured) {
      return QStringLiteral("autotools");
    }
    return QStringLiteral("make");
  }

  if (!probe.isEmpty()) {
    const auto best = BuildSystemRegistry::instance().detectBest(probe, workspacePath.trimmed());
    if (best.matched && !best.providerId.trimmed().isEmpty()) {
      return best.providerId.trimmed().toLower();
    }
  }
  return QStringLiteral("native");
}

}  // namespace gridlock::core
