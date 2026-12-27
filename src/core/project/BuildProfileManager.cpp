/**
 * @file BuildProfileManager.cpp
 * @brief Implementation of BuildProfileManager toolchain detection and command synthesis.
 */

#include "BuildProfileManager.hpp"
#include "MakeAutotoolsDetector.hpp"
#include "MakeAutotoolsRunner.hpp"
#include "ToolchainProjectDetector.hpp"
#include "ToolchainBuildRunner.hpp"
#include "providers/BuildSystemRegistry.hpp"
#include "providers/NativeBuildProviders.hpp"
#include "../managers/LaunchConfigManager.hpp"
#include "../managers/LaunchConfigParallel.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QString workspaceOverrideFor(const QString& workspaceDir) {
  return BuildProfileManager::resolveBuildSystemOverride(workspaceDir);
}

BuildCommandSpec flattenStepsToSpec(const QVector<BuildCommandSpec>& steps) {
  if (steps.isEmpty()) return {};
  BuildCommandSpec head = steps.first();
  if (steps.size() == 1) return head;
  QStringList previews;
  if (!head.shellCommand.isEmpty()) previews.append(head.shellCommand);
  for (int i = 1; i < steps.size(); ++i) {
    head.chainedSteps.append(steps.at(i));
    if (!steps.at(i).shellCommand.isEmpty()) previews.append(steps.at(i).shellCommand);
  }
  if (!previews.isEmpty()) head.shellCommand = previews.join(QStringLiteral(" && "));
  return head;
}

}  // namespace

QStringList BuildProfileManager::availableProfiles() {
  return {QStringLiteral("Debug"), QStringLiteral("Release"),
          QStringLiteral("RelWithDebInfo"), QStringLiteral("Sanitizers"),
          QStringLiteral("FP-Trap")};
}

QString BuildProfileManager::profileToString(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release: return QStringLiteral("Release");
    case BuildProfile::RelWithDebInfo: return QStringLiteral("RelWithDebInfo");
    case BuildProfile::Sanitizers: return QStringLiteral("Sanitizers");
    case BuildProfile::FpTrap: return QStringLiteral("FP-Trap");
    case BuildProfile::Debug:
    default: return QStringLiteral("Debug");
  }
}

BuildProfile BuildProfileManager::profileFromString(const QString& text) {
  const QString norm = text.trimmed().toLower();
  if (norm == QStringLiteral("release")) return BuildProfile::Release;
  if (norm == QStringLiteral("relwithdebinfo")) return BuildProfile::RelWithDebInfo;
  if (norm == QStringLiteral("sanitizers") || norm == QStringLiteral("asan") || norm == QStringLiteral("asan+ubsan")) {
    return BuildProfile::Sanitizers;
  }
  if (norm == QStringLiteral("fp-trap") || norm == QStringLiteral("fptrap") || norm == QStringLiteral("fpe")) {
    return BuildProfile::FpTrap;
  }
  return BuildProfile::Debug;
}

QStringList BuildProfileManager::compilerFlagsForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release:
      return {QStringLiteral("-O3"), QStringLiteral("-DNDEBUG")};
    case BuildProfile::RelWithDebInfo:
      return {QStringLiteral("-O2"), QStringLiteral("-g")};
    case BuildProfile::Sanitizers:
      return {QStringLiteral("-fsanitize=address,undefined"), QStringLiteral("-fno-omit-frame-pointer"),
              QStringLiteral("-g"), QStringLiteral("-O1")};
    case BuildProfile::FpTrap:
      return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-ffpe-trap=invalid,zero,overflow")};
    case BuildProfile::Debug:
    default:
      return {QStringLiteral("-g"), QStringLiteral("-O0")};
  }
}

FortranToolchain BuildProfileManager::detectFortranToolchain(const QString& compilerExe) {
  const QString base = QFileInfo(compilerExe.trimmed()).fileName().toLower();
  if (base.contains(QStringLiteral("ifx")) || base.contains(QStringLiteral("ifort")) ||
      base.contains(QStringLiteral("mpiifort")) || base.contains(QStringLiteral("mpiifx"))) {
    return FortranToolchain::IntelIfx;
  }
  if (base.contains(QStringLiteral("nvfortran")) || base.contains(QStringLiteral("pgf90")) ||
      base.contains(QStringLiteral("pgfortran"))) {
    return FortranToolchain::NvidiaNvfortran;
  }
  if (base == QLatin1String("ftn")) {
    return FortranToolchain::CrayFtn;
  }
  return FortranToolchain::GFortran;
}

QStringList BuildProfileManager::fortranFlagsForProfile(BuildProfile profile,
                                                        FortranToolchain toolchain) {
  if (toolchain == FortranToolchain::Auto) toolchain = FortranToolchain::GFortran;
  switch (toolchain) {
    case FortranToolchain::IntelIfx:
      switch (profile) {
        case BuildProfile::Release:
          return {QStringLiteral("-O3")};
        case BuildProfile::RelWithDebInfo:
          return {QStringLiteral("-O2"), QStringLiteral("-g"), QStringLiteral("-traceback")};
        case BuildProfile::FpTrap:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-fpe0"),
                  QStringLiteral("-traceback")};
        case BuildProfile::Sanitizers:
        case BuildProfile::Debug:
        default:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-check"),
                  QStringLiteral("all"), QStringLiteral("-traceback")};
      }
    case FortranToolchain::NvidiaNvfortran:
      switch (profile) {
        case BuildProfile::Release:
          return {QStringLiteral("-O3")};
        case BuildProfile::RelWithDebInfo:
          return {QStringLiteral("-O2"), QStringLiteral("-g"), QStringLiteral("-traceback")};
        case BuildProfile::FpTrap:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-Ktrap=inv,divz,ovf"),
                  QStringLiteral("-traceback")};
        case BuildProfile::Sanitizers:
        case BuildProfile::Debug:
        default:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-Mbounds"),
                  QStringLiteral("-traceback")};
      }
    case FortranToolchain::CrayFtn:
      switch (profile) {
        case BuildProfile::Release:
          return {QStringLiteral("-O3")};
        case BuildProfile::RelWithDebInfo:
          return {QStringLiteral("-O2"), QStringLiteral("-g")};
        case BuildProfile::FpTrap:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-K"),
                  QStringLiteral("trap=fp")};
        case BuildProfile::Sanitizers:
        case BuildProfile::Debug:
        default:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-eD")};
      }
    case FortranToolchain::GFortran:
    case FortranToolchain::Auto:
    default:
      switch (profile) {
        case BuildProfile::Release:
          return {QStringLiteral("-O3")};
        case BuildProfile::RelWithDebInfo:
          return {QStringLiteral("-O2"), QStringLiteral("-g"), QStringLiteral("-fbacktrace")};
        case BuildProfile::FpTrap:
          return {QStringLiteral("-g"), QStringLiteral("-O0"),
                  QStringLiteral("-ffpe-trap=invalid,zero,overflow"), QStringLiteral("-fbacktrace")};
        case BuildProfile::Sanitizers:
          return {QStringLiteral("-g"), QStringLiteral("-O1"), QStringLiteral("-fsanitize=address,undefined"),
                  QStringLiteral("-fcheck=all"), QStringLiteral("-fbacktrace")};
        case BuildProfile::Debug:
        default:
          return {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-fcheck=all"),
                  QStringLiteral("-fbacktrace")};
      }
  }
}

bool BuildProfileManager::isFortranSourceExt(const QString& extLower) {
  const QString ext = extLower.trimmed().toLower();
  return ext == QStringLiteral("f") || ext == QStringLiteral("for") ||
         ext == QStringLiteral("f77") || ext == QStringLiteral("f90") ||
         ext == QStringLiteral("f95") || ext == QStringLiteral("f03") ||
         ext == QStringLiteral("f08") || ext == QStringLiteral("fpp") ||
         ext == QStringLiteral("ftn");
}

bool BuildProfileManager::isAssemblySourceExt(const QString& extLower) {
  const QString ext = extLower.trimmed().toLower();
  return ext == QStringLiteral("s") || ext == QStringLiteral("asm");
}

bool BuildProfileManager::isCompilableSourceExt(const QString& extLower) {
  static const QSet<QString> kSrcExts = {
      QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"),
      QStringLiteral("cxx"), QStringLiteral("c++"), QStringLiteral("cp"),
      QStringLiteral("f"), QStringLiteral("for"), QStringLiteral("f77"),
      QStringLiteral("f90"), QStringLiteral("f95"), QStringLiteral("f03"),
      QStringLiteral("f08"), QStringLiteral("fpp"), QStringLiteral("ftn"),
      QStringLiteral("s"), QStringLiteral("asm")};
  return kSrcExts.contains(extLower.trimmed().toLower());
}

static QString stripAssemblyComments(const QString& raw) {
  QString cleaned = raw;
  static const QRegularExpression kBlockComment(QStringLiteral("/\\*.*?\\*/"),
                                                QRegularExpression::DotMatchesEverythingOption);
  cleaned.remove(kBlockComment);
  QStringList outLines;
  const QStringList lines = cleaned.split(QLatin1Char('\n'));
  outLines.reserve(lines.size());
  for (QString ln : lines) {
    if (const int slashIdx = ln.indexOf(QStringLiteral("//")); slashIdx >= 0) ln.truncate(slashIdx);
    if (const int semiIdx = ln.indexOf(QLatin1Char(';')); semiIdx >= 0) ln.truncate(semiIdx);
    const QString trimmed = ln.trimmed();
    if (!trimmed.startsWith(QLatin1Char('#'))) {
      if (const int hashIdx = ln.indexOf(QLatin1Char('#')); hashIdx >= 0) ln.truncate(hashIdx);
    }
    outLines.append(ln);
  }
  return outLines.join(QLatin1Char('\n'));
}

bool BuildProfileManager::assemblySourceUsesMpi(const QString& sourceFilePath) {
  if (sourceFilePath.trimmed().isEmpty()) return false;
  QFile f(sourceFilePath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  const QString text = stripAssemblyComments(QString::fromUtf8(f.read(262144)));
  static const QRegularExpression kMpiInitRe(QStringLiteral("\\bMPI_Init(?:_thread)?\\b"));
  return kMpiInitRe.match(text).hasMatch();
}

bool BuildProfileManager::assemblySourceDefinesStartWithoutMain(const QString& sourceFilePath) {
  if (sourceFilePath.trimmed().isEmpty()) return false;
  QFile f(sourceFilePath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  const QString text = stripAssemblyComments(QString::fromUtf8(f.read(262144)));
  static const QRegularExpression kStartDefRe(
      QStringLiteral("(?:^|\\n)\\s*(?:\\.globa?l\\s+_start\\b|_start\\s*:)"));
  static const QRegularExpression kMainDefRe(
      QStringLiteral("(?:^|\\n)\\s*(?:\\.globa?l\\s+main\\b|main\\s*:)"));
  return kStartDefRe.match(text).hasMatch() && !kMainDefRe.match(text).hasMatch();
}

bool BuildProfileManager::sourceFileUsesOpenMp(const QString& sourceFilePath) {
  if (sourceFilePath.trimmed().isEmpty()) return false;
  const QFileInfo fi(sourceFilePath);
  const QString base = fi.completeBaseName().toLower();
  if (base == QStringLiteral("stencil_omp") || base.endsWith(QStringLiteral("_omp"))) return true;
  QFile f(sourceFilePath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  const QString text = QString::fromUtf8(f.read(262144));
  if (isFortranSourceExt(fi.suffix().toLower())) {
    return text.contains(QStringLiteral("!$omp"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("use omp_lib"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("omp_lib.h"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("omp_get_"), Qt::CaseInsensitive);
  }
  return text.contains(QStringLiteral("#pragma omp")) ||
         text.contains(QStringLiteral("<omp.h>")) ||
         text.contains(QStringLiteral("\"omp.h\"")) ||
         text.contains(QStringLiteral("omp_get_"));
}

QString BuildProfileManager::resolveCompilerExecutable(SourceLanguage language) {
  static QString s_cCompiler, s_cxxCompiler, s_fortranCompiler, s_asmCompiler;
  const bool isFortran = (language == SourceLanguage::Fortran);
  const bool isCFile = (language == SourceLanguage::C);
  const bool isAsm = (language == SourceLanguage::Assembly);
  QString& cached = isFortran ? s_fortranCompiler
                              : (isAsm ? s_asmCompiler : (isCFile ? s_cCompiler : s_cxxCompiler));
  if (!cached.isEmpty() && QFileInfo(cached).isExecutable()) return cached;
  const QStringList dirs = {
      QStringLiteral("/usr/lib64/openmpi/bin"), QStringLiteral("/usr/lib/openmpi/bin"),
      QStringLiteral("/usr/lib64/mpich/bin"), QStringLiteral("/usr/lib/mpich/bin"),
      QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/bin")};
  if (isAsm) {
    for (const QString& cc : {QStringLiteral("gcc"), QStringLiteral("clang"), QStringLiteral("cc")}) {
      if (!(cached = QStandardPaths::findExecutable(cc)).isEmpty() ||
          !(cached = QStandardPaths::findExecutable(cc, dirs)).isEmpty()) {
        return cached;
      }
    }
    return cached;
  }
  if (isFortran) {
    for (const QString& fc : {QStringLiteral("mpifort"), QStringLiteral("mpif90"),
                              QStringLiteral("ftn"), QStringLiteral("gfortran"),
                              QStringLiteral("ifx"), QStringLiteral("nvfortran")}) {
      if (!(cached = QStandardPaths::findExecutable(fc)).isEmpty() ||
          !(cached = QStandardPaths::findExecutable(fc, dirs)).isEmpty()) {
        return cached;
      }
    }
    return cached;
  }
  const QString mpi = isCFile ? QStringLiteral("mpicc") : QStringLiteral("mpicxx");
  const QString gnu = isCFile ? QStringLiteral("gcc") : QStringLiteral("g++");
  if ((cached = QStandardPaths::findExecutable(mpi)).isEmpty() &&
      (cached = QStandardPaths::findExecutable(mpi, dirs)).isEmpty()) {
    cached = QStandardPaths::findExecutable(gnu);
  }
  return cached;
}

QString BuildProfileManager::resolveBuildSystemOverride(const QString& workspaceDir) {
  const QString wsClean = workspaceDir.trimmed();
  if (wsClean.isEmpty()) return {};
  if (QFileInfo::exists(QDir(wsClean).filePath(QStringLiteral(".gridlock/settings.toml")))) {
    const auto active = LaunchConfigManager::instance().activeConfig(wsClean);
    const QString fromCfg = LaunchConfigParallel::effectiveBuildSystemOverride(active);
    if (!fromCfg.isEmpty()) return fromCfg;
  }
  return ToolchainProjectDetector::loadWorkspaceSettings(wsClean).buildSystemOverride;
}

BuildToolKind BuildProfileManager::detectBuildSystem(const QString& targetPath, const QString& workspaceDir) {
  const QString overrideId = workspaceOverrideFor(workspaceDir);
  const BuildDetectionMatch match =
      BuildSystemRegistry::instance().detectBest(targetPath, workspaceDir, overrideId);
  return match.matched ? match.toolKind : BuildToolKind::SingleFileMPI;
}

QString BuildProfileManager::buildSystemName(BuildToolKind kind) {
  if (auto provider = BuildSystemRegistry::instance().providerForToolKind(kind)) {
    return provider->displayName();
  }
  switch (kind) {
    case BuildToolKind::Bazel: return QStringLiteral("Bazel");
    case BuildToolKind::Autotools: return QStringLiteral("Autotools");
    case BuildToolKind::Custom: return QStringLiteral("Custom");
    case BuildToolKind::SingleFileMPI:
    default: return QStringLiteral("SingleFileMPI");
  }
}

QString BuildProfileManager::findMesonProjectRoot(const QString& startPath) {
  if (startPath.trimmed().isEmpty()) return {};
  return MesonBuildProvider::findMesonProjectRoot(startPath, ProjectFileSnapshot::fromDisk(startPath));
}

QString BuildProfileManager::resolveProjectRoot(const QString& targetPath, const QString& workspaceDir) {
  const QString overrideId = workspaceOverrideFor(workspaceDir);
  return BuildSystemRegistry::instance().resolveNearestRoot(targetPath, workspaceDir, overrideId);
}

QString BuildProfileManager::resolveBuildDirectory(BuildToolKind kind,
                                                   const QString& projectRoot,
                                                   const QString& configuredBuildDir) {
  if (auto provider = BuildSystemRegistry::instance().providerForToolKind(kind)) {
    return provider->resolveBuildDirectory(projectRoot, configuredBuildDir);
  }
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  return QDir::cleanPath(projectRoot);
}

bool BuildProfileManager::isBuildDirectoryConfigured(BuildToolKind kind,
                                                     const QString& projectRoot,
                                                     const QString& configuredBuildDir) {
  if (auto provider = BuildSystemRegistry::instance().providerForToolKind(kind)) {
    return provider->isBuildDirectoryConfigured(projectRoot, configuredBuildDir);
  }
  return false;
}

bool BuildProfileManager::checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut) {
  return MakeAutotoolsRunner::checkWorkspaceTrust(workspaceRoot, errorOut);
}

BuildCommandSpec BuildProfileManager::configureCommand(BuildToolKind kind,
                                                       const QString& projectRoot,
                                                       BuildProfile profile,
                                                       const QString& configuredBuildDir,
                                                       bool reconfigure,
                                                       QString* errorOut) {
  auto provider = BuildSystemRegistry::instance().providerForToolKind(kind);
  if (!provider) return {};
  BuildContext ctx;
  ctx.targetPath = projectRoot;
  ctx.workspaceRoot = projectRoot;
  ctx.projectRoot = projectRoot;
  ctx.configuredBuildDir = configuredBuildDir;
  ctx.profile = profile;
  ctx.reconfigure = reconfigure;
  ctx.fallbackIfUnconfigured = false;
  ctx.errorOut = errorOut;
  return flattenStepsToSpec(provider->configureSteps(ctx));
}

BuildCommandSpec BuildProfileManager::reconfigureCommand(BuildToolKind kind,
                                                         const QString& projectRoot,
                                                         BuildProfile profile,
                                                         const QString& configuredBuildDir,
                                                         bool fallbackIfUnconfigured,
                                                         QString* errorOut) {
  const bool useReconfigure =
      !fallbackIfUnconfigured || isBuildDirectoryConfigured(kind, projectRoot, configuredBuildDir);
  return configureCommand(kind, projectRoot, profile, configuredBuildDir, useReconfigure, errorOut);
}

BuildCommandSpec BuildProfileManager::buildCommand(const QString& targetPath,
                                                   const QString& workspaceDir,
                                                   BuildProfile profile,
                                                   const QString& configuredBuildDir,
                                                   QString* errorOut) {
  const QString overrideId = workspaceOverrideFor(workspaceDir);
  const auto& reg = BuildSystemRegistry::instance();
  const BuildDetectionMatch match = reg.detectBest(targetPath, workspaceDir, overrideId);
  auto provider = match.matched ? reg.providerById(match.providerId)
                                : reg.providerForToolKind(BuildToolKind::SingleFileMPI);
  if (!provider) return {};

  const QString root = match.matched && !match.projectRoot.isEmpty()
                           ? match.projectRoot
                           : resolveProjectRoot(targetPath, workspaceDir);
  BuildContext ctx;
  ctx.targetPath = targetPath;
  ctx.workspaceRoot = !workspaceDir.trimmed().isEmpty() ? workspaceDir.trimmed() : root;
  ctx.projectRoot = root;
  ctx.configuredBuildDir = configuredBuildDir;
  ctx.profile = profile;
  ctx.buildSystemOverride = overrideId;
  ctx.errorOut = errorOut;
  return flattenStepsToSpec(provider->buildSteps(ctx));
}

BuildCommandSpec BuildProfileManager::cleanCommand(const QString& targetPath,
                                                   const QString& workspaceDir,
                                                   const QString& configuredBuildDir,
                                                   QString* errorOut) {
  const QString overrideId = workspaceOverrideFor(workspaceDir);
  const auto& reg = BuildSystemRegistry::instance();
  const BuildDetectionMatch match = reg.detectBest(targetPath, workspaceDir, overrideId);
  auto provider = match.matched ? reg.providerById(match.providerId)
                                : reg.providerForToolKind(BuildToolKind::SingleFileMPI);
  if (!provider) return {};

  const QString root = match.matched && !match.projectRoot.isEmpty()
                           ? match.projectRoot
                           : resolveProjectRoot(targetPath, workspaceDir);
  BuildContext ctx;
  ctx.targetPath = targetPath;
  ctx.workspaceRoot = !workspaceDir.trimmed().isEmpty() ? workspaceDir.trimmed() : root;
  ctx.projectRoot = root;
  ctx.configuredBuildDir = configuredBuildDir;
  ctx.buildSystemOverride = overrideId;
  ctx.errorOut = errorOut;
  return flattenStepsToSpec(provider->cleanSteps(ctx));
}

}  // namespace gridlock::core
