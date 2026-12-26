/**
 * @file BuildProfileManager.cpp
 * @brief Implementation of BuildProfileManager toolchain detection and command synthesis.
 */

#include "BuildProfileManager.hpp"
#include "MakeAutotoolsDetector.hpp"
#include "MakeAutotoolsRunner.hpp"
#include "PolyglotBuildDetector.hpp"
#include "PolyglotBuildRunner.hpp"
#include "../utils/WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QString quoteShellArg(const QString& arg) {
  return utils::WorkspaceSecurityGuard::shellQuotePosix(arg);
}

QString extLowerOf(const QString& path) {
  return QFileInfo(path).suffix().toLower();
}

QString findSiblingSource(const QString& targetPath) {
  const QString trimmed = targetPath.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if ((fi.exists() && fi.isDir()) || !fi.suffix().isEmpty()) return {};
  for (const QString& ext : {QStringLiteral(".cpp"), QStringLiteral(".c"), QStringLiteral(".cc"),
                             QStringLiteral(".cxx"), QStringLiteral(".f90"), QStringLiteral(".F90"),
                             QStringLiteral(".s"), QStringLiteral(".S"), QStringLiteral(".asm")}) {
    const QFileInfo cand(trimmed + ext);
    if (cand.exists() && cand.isFile()) {
      return !cand.canonicalFilePath().isEmpty() ? cand.canonicalFilePath() : cand.absoluteFilePath();
    }
  }
  return {};
}

QString mesonBuildTypeForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release: return QStringLiteral("release");
    case BuildProfile::RelWithDebInfo: return QStringLiteral("debugoptimized");
    case BuildProfile::Sanitizers:
    case BuildProfile::Debug:
    default: return QStringLiteral("debug");
  }
}

QString cmakeBuildTypeForProfile(BuildProfile profile) {
  switch (profile) {
    case BuildProfile::Release: return QStringLiteral("Release");
    case BuildProfile::RelWithDebInfo: return QStringLiteral("RelWithDebInfo");
    case BuildProfile::Sanitizers:
    case BuildProfile::Debug:
    default: return QStringLiteral("Debug");
  }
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

BuildToolKind BuildProfileManager::detectBuildSystem(const QString& targetPath, const QString& workspaceDir) {
  const QString wsClean = workspaceDir.trimmed().isEmpty() ? QString() : QDir::cleanPath(QFileInfo(workspaceDir.trimmed()).absoluteFilePath());
  const QString root = !wsClean.isEmpty() ? wsClean : QDir::cleanPath(QDir::currentPath());
  const QString resolved = targetPath.trimmed().isEmpty() ? root : QDir::cleanPath(QFileInfo(targetPath.trimmed()).absoluteFilePath());
  const QFileInfo info(resolved);
  const QString leafDir = QDir::cleanPath(info.isDir() ? info.absoluteFilePath() : info.absolutePath());

  QStringList chain;
  if (!wsClean.isEmpty() && (leafDir == wsClean || leafDir.startsWith(wsClean + QLatin1Char('/')))) {
    QString cur = leafDir;
    while (true) {
      chain.prepend(cur);
      if (cur == wsClean) break;
      const QString parent = QDir::cleanPath(QFileInfo(cur).absolutePath());
      if (parent.isEmpty() || parent == cur) break;
      cur = parent;
    }
  } else {
    if (!wsClean.isEmpty()) chain.append(wsClean);
    if (!leafDir.isEmpty() && !chain.contains(leafDir)) chain.append(leafDir);
  }

  const auto polySettings = !wsClean.isEmpty() ? PolyglotBuildDetector::loadWorkspaceSettings(wsClean)
                                               : PolyglotWorkspaceSettings{};
  const auto polyDet = PolyglotBuildDetector::detectProject(resolved, wsClean, polySettings.buildSystemOverride);
  if (polyDet.kind == PolyglotBuildKind::Cargo || polyDet.kind == PolyglotBuildKind::RustStandalone) {
    const QDir pd(polyDet.projectRoot);
    const bool sameDirNative = pd.exists(QStringLiteral("BUILD.bazel")) || pd.exists(QStringLiteral("meson.build")) ||
                               pd.exists(QStringLiteral("CMakeLists.txt"));
    if (!sameDirNative ||
        polySettings.buildSystemOverride.trimmed().compare(QStringLiteral("cargo"), Qt::CaseInsensitive) == 0) {
      if (polyDet.kind == PolyglotBuildKind::Cargo || extLowerOf(resolved) == QLatin1String("rs")) {
        return BuildToolKind::Cargo;
      }
    }
  } else if (polyDet.kind == PolyglotBuildKind::Odin) {
    return BuildToolKind::Odin;
  } else if (polyDet.kind == PolyglotBuildKind::ZigBuild || polyDet.kind == PolyglotBuildKind::ZigStandalone) {
    return BuildToolKind::Zig;
  }

  for (const QString& dirStr : chain) {
    const QDir d(dirStr);
    if (d.exists(QStringLiteral("meson.build"))) return BuildToolKind::Meson;
    if (d.exists(QStringLiteral("CMakeLists.txt"))) return BuildToolKind::CMake;
    if (d.exists(QStringLiteral("configure.ac")) || d.exists(QStringLiteral("configure.in")) ||
        d.exists(QStringLiteral("GNUmakefile")) || d.exists(QStringLiteral("makefile")) ||
        d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("config.status"))) {
      return BuildToolKind::Make;
    }
  }
  return BuildToolKind::SingleFileMPI;
}

QString BuildProfileManager::buildSystemName(BuildToolKind kind) {
  switch (kind) {
    case BuildToolKind::Meson: return QStringLiteral("Meson");
    case BuildToolKind::CMake: return QStringLiteral("CMake");
    case BuildToolKind::Make: return QStringLiteral("Make");
    case BuildToolKind::Cargo: return QStringLiteral("Cargo");
    case BuildToolKind::Odin: return QStringLiteral("Odin");
    case BuildToolKind::Zig: return QStringLiteral("Zig");
    case BuildToolKind::SingleFileMPI:
    default: return QStringLiteral("SingleFileMPI");
  }
}

QString BuildProfileManager::findMesonProjectRoot(const QString& startPath) {
  const QString trimmed = startPath.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  QDir dir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
  if (!dir.exists()) return {};

  auto hasProjectHeader = [](const QString& mesonFilePath) -> bool {
    QFile f(mesonFilePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    while (!f.atEnd()) {
      const QString line = QString::fromUtf8(f.readLine()).trimmed();
      if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
      return line.startsWith(QStringLiteral("project("));
    }
    return false;
  };

  while (true) {
    const QString candidate = dir.filePath(QStringLiteral("meson.build"));
    if (QFileInfo::exists(candidate) && hasProjectHeader(candidate)) {
      return QDir::cleanPath(dir.absolutePath());
    }
    if (!dir.cdUp()) break;
  }
  return {};
}

QString BuildProfileManager::resolveProjectRoot(const QString& targetPath, const QString& workspaceDir) {
  const QString wsClean = workspaceDir.trimmed().isEmpty() ? QString() : QDir::cleanPath(QFileInfo(workspaceDir.trimmed()).absoluteFilePath());
  const QString root = !wsClean.isEmpty() ? wsClean : QDir::cleanPath(QDir::currentPath());
  const QString resolved = targetPath.trimmed().isEmpty() ? root : QDir::cleanPath(QFileInfo(targetPath.trimmed()).absoluteFilePath());
  const QFileInfo info(resolved);
  const QString leafDir = QDir::cleanPath(info.isDir() ? info.absoluteFilePath() : info.absolutePath());

  // Always prefer walking up to the true Meson project() root so subdirectory
  // meson.build files (e.g. tutorial/meson.build) never become the Meson source root.
  if (const QString mesonRoot = findMesonProjectRoot(leafDir); !mesonRoot.isEmpty()) {
    return mesonRoot;
  }

  QStringList chain;
  if (!wsClean.isEmpty() && (leafDir == wsClean || leafDir.startsWith(wsClean + QLatin1Char('/')))) {
    QString cur = leafDir;
    while (true) {
      chain.prepend(cur);
      if (cur == wsClean) break;
      const QString parent = QDir::cleanPath(QFileInfo(cur).absolutePath());
      if (parent.isEmpty() || parent == cur) break;
      cur = parent;
    }
  } else {
    if (!wsClean.isEmpty()) chain.append(wsClean);
    if (!leafDir.isEmpty() && !chain.contains(leafDir)) chain.append(leafDir);
  }

  const auto polySettings = !wsClean.isEmpty() ? PolyglotBuildDetector::loadWorkspaceSettings(wsClean)
                                               : PolyglotWorkspaceSettings{};
  const auto polyDet = PolyglotBuildDetector::detectProject(resolved, wsClean, polySettings.buildSystemOverride);
  if (polyDet.kind != PolyglotBuildKind::None && !polyDet.projectRoot.isEmpty()) {
    return polyDet.projectRoot;
  }

  for (const QString& dirStr : chain) {
    const QDir d(dirStr);
    if (d.exists(QStringLiteral("meson.build"))) {
      const QString mesonRoot = findMesonProjectRoot(dirStr);
      return !mesonRoot.isEmpty() ? mesonRoot : dirStr;
    }
    if (d.exists(QStringLiteral("CMakeLists.txt")) ||
        d.exists(QStringLiteral("configure.ac")) || d.exists(QStringLiteral("configure.in")) ||
        d.exists(QStringLiteral("GNUmakefile")) || d.exists(QStringLiteral("makefile")) ||
        d.exists(QStringLiteral("Makefile"))) {
      return dirStr;
    }
  }
  return !wsClean.isEmpty() ? wsClean : leafDir;
}

QString BuildProfileManager::resolveBuildDirectory(BuildToolKind kind,
                                                   const QString& projectRoot,
                                                   const QString& configuredBuildDir) {
  const QString trimmed = configuredBuildDir.trimmed();
  if (!trimmed.isEmpty()) {
    return QDir::cleanPath(QDir::isAbsolutePath(trimmed) ? trimmed : QDir(projectRoot).filePath(trimmed));
  }
  const QDir root(projectRoot);
  if (kind == BuildToolKind::Meson) {
    for (const QString& b : {QStringLiteral("build_meson"), QStringLiteral("builddir"), QStringLiteral("build")}) {
      if (root.exists(b + QStringLiteral("/build.ninja")) ||
          root.exists(b + QStringLiteral("/meson-private/coredata.dat"))) {
        return QDir::cleanPath(root.filePath(b));
      }
    }
    return QDir::cleanPath(root.filePath(QStringLiteral("builddir")));
  }
  if (kind == BuildToolKind::CMake) {
    for (const QString& b : {QStringLiteral("build_cmake"), QStringLiteral("build")}) {
      if (root.exists(b + QStringLiteral("/CMakeCache.txt")) || root.exists(b)) {
        return QDir::cleanPath(root.filePath(b));
      }
    }
    return QDir::cleanPath(root.filePath(QStringLiteral("build")));
  }
  if (kind == BuildToolKind::Make) {
    const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(projectRoot);
    const QString effBuildDir = !configuredBuildDir.trimmed().isEmpty()
                                    ? configuredBuildDir
                                    : maSettings.buildDirectory;
    const auto det = MakeAutotoolsDetector::detectProject(projectRoot, projectRoot, effBuildDir);
    if (!det.buildDirectory.isEmpty()) return det.buildDirectory;
  }
  if (kind == BuildToolKind::Cargo) {
    return QDir::cleanPath(root.filePath(QStringLiteral("target")));
  }
  if (kind == BuildToolKind::Zig) {
    return QDir::cleanPath(root.filePath(QStringLiteral("zig-out")));
  }
  return QDir::cleanPath(projectRoot);
}

bool BuildProfileManager::isBuildDirectoryConfigured(BuildToolKind kind,
                                                     const QString& projectRoot,
                                                     const QString& configuredBuildDir) {
  const QString buildDir = resolveBuildDirectory(kind, projectRoot, configuredBuildDir);
  if (kind == BuildToolKind::Meson) {
    return QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("meson-private/coredata.dat")));
  }
  if (kind == BuildToolKind::CMake) {
    return QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("CMakeCache.txt")));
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
  BuildCommandSpec spec;
  if (!checkWorkspaceTrust(projectRoot, errorOut)) return spec;
  spec.buildSystem = kind;
  spec.workingDirectory = projectRoot;
  spec.resolvedBuildDir = resolveBuildDirectory(kind, projectRoot, configuredBuildDir);

  if (kind == BuildToolKind::Meson) {
    spec.program = QStringLiteral("meson");
    spec.arguments << QStringLiteral("setup");
    if (reconfigure) spec.arguments << QStringLiteral("--reconfigure");
    spec.arguments << spec.resolvedBuildDir << projectRoot
                   << QStringLiteral("--buildtype=%1").arg(mesonBuildTypeForProfile(profile));
    if (profile == BuildProfile::Sanitizers) {
      spec.arguments << QStringLiteral("-Db_sanitize=address,undefined");
    }
    spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(spec.program, spec.arguments);
    return spec;
  }
  if (kind == BuildToolKind::CMake) {
    spec.program = QStringLiteral("cmake");
    spec.arguments << QStringLiteral("-S") << projectRoot
                   << QStringLiteral("-B") << spec.resolvedBuildDir
                   << QStringLiteral("-DCMAKE_BUILD_TYPE=%1").arg(cmakeBuildTypeForProfile(profile));
    if (profile == BuildProfile::Sanitizers) {
      const QString sanStr = QStringLiteral("-fsanitize=address,undefined -fno-omit-frame-pointer -g");
      spec.arguments << QStringLiteral("-DCMAKE_CXX_FLAGS=%1").arg(sanStr)
                     << QStringLiteral("-DCMAKE_C_FLAGS=%1").arg(sanStr);
    }
    spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(spec.program, spec.arguments);
    return spec;
  }
  return spec;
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
  const BuildToolKind kind = detectBuildSystem(targetPath, workspaceDir);
  const QString root = resolveProjectRoot(targetPath, workspaceDir);
  const QString trustRoot = !workspaceDir.trimmed().isEmpty() ? workspaceDir.trimmed() : root;
  if (!checkWorkspaceTrust(trustRoot, errorOut)) return {};

  const QString buildDir = resolveBuildDirectory(kind, root, configuredBuildDir);

  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.workingDirectory = root;
  spec.resolvedBuildDir = buildDir;

  if (kind == BuildToolKind::Meson) {
    BuildCommandSpec ninjaStep;
    ninjaStep.buildSystem = BuildToolKind::Meson;
    ninjaStep.program = QStringLiteral("ninja");
    ninjaStep.arguments = {QStringLiteral("-C"), buildDir};
    ninjaStep.workingDirectory = root;
    ninjaStep.resolvedBuildDir = buildDir;
    ninjaStep.shellCommand =
        utils::WorkspaceSecurityGuard::formatShellCommandPreview(ninjaStep.program, ninjaStep.arguments);
    if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("build.ninja")))) {
      return ninjaStep;
    }
    BuildCommandSpec cfg = configureCommand(kind, root, profile, configuredBuildDir, false, errorOut);
    if (cfg.isEmpty()) return {};
    cfg.chainedSteps.append(ninjaStep);
    cfg.shellCommand = QStringLiteral("%1 && %2").arg(cfg.shellCommand, ninjaStep.shellCommand);
    return cfg;
  }
  if (kind == BuildToolKind::CMake) {
    BuildCommandSpec buildStep;
    buildStep.buildSystem = BuildToolKind::CMake;
    buildStep.program = QStringLiteral("cmake");
    buildStep.arguments = {QStringLiteral("--build"), buildDir, QStringLiteral("-j")};
    buildStep.workingDirectory = root;
    buildStep.resolvedBuildDir = buildDir;
    buildStep.shellCommand =
        utils::WorkspaceSecurityGuard::formatShellCommandPreview(buildStep.program, buildStep.arguments);
    if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("CMakeCache.txt")))) {
      return buildStep;
    }
    BuildCommandSpec cfg = configureCommand(kind, root, profile, configuredBuildDir, false, errorOut);
    if (cfg.isEmpty()) return {};
    cfg.chainedSteps.append(buildStep);
    cfg.shellCommand = QStringLiteral("%1 && %2").arg(cfg.shellCommand, buildStep.shellCommand);
    return cfg;
  }
  if (kind == BuildToolKind::Make) {
    const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(root);
    const QString effBuildDir = !configuredBuildDir.trimmed().isEmpty()
                                    ? configuredBuildDir
                                    : maSettings.buildDirectory;
    const auto det = MakeAutotoolsDetector::detectProject(targetPath, root, effBuildDir);
    return MakeAutotoolsRunner::buildMakeCommand(det, maSettings, QString(), trustRoot, errorOut);
  }
  if (kind == BuildToolKind::Cargo || kind == BuildToolKind::Odin || kind == BuildToolKind::Zig) {
    auto polySettings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
    const auto det = PolyglotBuildDetector::detectProject(targetPath, trustRoot, polySettings.buildSystemOverride);
    if (profile == BuildProfile::Release) {
      if (kind == BuildToolKind::Cargo && polySettings.cargoProfile == QLatin1String("dev")) {
        polySettings.cargoProfile = QStringLiteral("release");
      } else if (kind == BuildToolKind::Odin && polySettings.odinDebugPreset) {
        polySettings.odinDebugPreset = false;
        polySettings.odinOptMode = QStringLiteral("speed");
      } else if (kind == BuildToolKind::Zig && polySettings.zigOptimize == QLatin1String("Debug")) {
        polySettings.zigOptimize = QStringLiteral("ReleaseFast");
      }
    }
    if (kind == BuildToolKind::Cargo) {
      if (det.kind == PolyglotBuildKind::RustStandalone) {
        return PolyglotBuildRunner::buildRustcStandaloneCommand(trustRoot, det.singleSourceFile, polySettings,
                                                                nullptr, errorOut);
      }
      return PolyglotBuildRunner::buildCargoCommand(trustRoot, det, polySettings, PolyglotBuildAction::Build, errorOut);
    }
    if (kind == BuildToolKind::Odin) {
      return PolyglotBuildRunner::buildOdinCommand(trustRoot, det, polySettings, PolyglotBuildAction::Build,
                                                   nullptr, errorOut);
    }
    return PolyglotBuildRunner::buildZigCommand(trustRoot, det, polySettings, PolyglotBuildAction::Build,
                                                nullptr, errorOut);
  }

  QString singleSrc = targetPath.trimmed();
  if (const QString sib = findSiblingSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString extLower = srcInfo.suffix().toLower();
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());

  if (isAssemblySourceExt(extLower)) {
    const QString absSrc = srcInfo.absoluteFilePath();
    const bool usesMpi = assemblySourceUsesMpi(absSrc);
    const bool startOnly = assemblySourceDefinesStartWithoutMain(absSrc);
    const QString resolvedCc = resolveCompilerExecutable(usesMpi ? SourceLanguage::C : SourceLanguage::Assembly);
    spec.program = resolvedCc.isEmpty() ? (usesMpi ? QStringLiteral("mpicc") : QStringLiteral("gcc")) : resolvedCc;
    QStringList flags = {QStringLiteral("-g")};
    if (!usesMpi) flags << QStringLiteral("-no-pie");
    if (startOnly) flags << QStringLiteral("-nostartfiles");
    if (extLower == QStringLiteral("asm")) {
      flags << QStringLiteral("-x") << QStringLiteral("assembler-with-cpp");
    }
    spec.arguments = flags;
    spec.arguments << absSrc << QStringLiteral("-o") << outBin;
    spec.workingDirectory = srcInfo.absolutePath();
    spec.resolvedBuildDir = srcInfo.absolutePath();
    spec.shellCommand = QStringLiteral("%1 %2 %3 -o %4")
                            .arg(QFileInfo(spec.program).fileName(),
                                 flags.join(QLatin1Char(' ')),
                                 quoteShellArg(absSrc),
                                 quoteShellArg(outBin));
    return spec;
  }

  const bool isC = (extLower == QStringLiteral("c"));
  const bool isFort = isFortranSourceExt(extLower);
  const SourceLanguage lang = isFort ? SourceLanguage::Fortran : (isC ? SourceLanguage::C : SourceLanguage::Cxx);
  const QString resolvedCc = resolveCompilerExecutable(lang);
  spec.program = resolvedCc.isEmpty()
                     ? (isFort ? QStringLiteral("mpifort") : (isC ? QStringLiteral("gcc") : QStringLiteral("g++")))
                     : resolvedCc;
  QStringList flags = isFort ? fortranFlagsForProfile(profile, detectFortranToolchain(spec.program))
                             : compilerFlagsForProfile(profile);
  if (sourceFileUsesOpenMp(srcInfo.absoluteFilePath()) && !flags.contains(QStringLiteral("-fopenmp"))) {
    flags << QStringLiteral("-fopenmp");
  }
  spec.arguments = flags;
  spec.arguments << srcInfo.absoluteFilePath() << QStringLiteral("-o") << outBin;
  spec.workingDirectory = srcInfo.absolutePath();
  spec.resolvedBuildDir = srcInfo.absolutePath();
  spec.shellCommand = QStringLiteral("%1 %2 %3 -o %4")
                          .arg(QFileInfo(spec.program).fileName(),
                               flags.join(QLatin1Char(' ')),
                               quoteShellArg(srcInfo.absoluteFilePath()),
                               quoteShellArg(outBin));
  return spec;
}

BuildCommandSpec BuildProfileManager::cleanCommand(const QString& targetPath,
                                                   const QString& workspaceDir,
                                                   const QString& configuredBuildDir,
                                                   QString* errorOut) {
  const BuildToolKind kind = detectBuildSystem(targetPath, workspaceDir);
  const QString root = resolveProjectRoot(targetPath, workspaceDir);
  const QString trustRoot = !workspaceDir.trimmed().isEmpty() ? workspaceDir.trimmed() : root;
  if (!checkWorkspaceTrust(trustRoot, errorOut)) return {};

  const QString buildDir = resolveBuildDirectory(kind, root, configuredBuildDir);

  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.workingDirectory = root;
  spec.resolvedBuildDir = buildDir;

  if (kind == BuildToolKind::Meson) {
    spec.program = QStringLiteral("ninja");
    spec.arguments = {QStringLiteral("-C"), buildDir, QStringLiteral("-t"), QStringLiteral("clean")};
    spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(spec.program, spec.arguments);
    return spec;
  }
  if (kind == BuildToolKind::CMake) {
    spec.program = QStringLiteral("cmake");
    spec.arguments = {QStringLiteral("--build"), buildDir, QStringLiteral("--target"), QStringLiteral("clean")};
    spec.shellCommand = utils::WorkspaceSecurityGuard::formatShellCommandPreview(spec.program, spec.arguments);
    return spec;
  }
  if (kind == BuildToolKind::Make) {
    const auto maSettings = MakeAutotoolsDetector::loadWorkspaceSettings(root);
    const QString effBuildDir = !configuredBuildDir.trimmed().isEmpty()
                                    ? configuredBuildDir
                                    : maSettings.buildDirectory;
    const auto det = MakeAutotoolsDetector::detectProject(targetPath, root, effBuildDir);
    return MakeAutotoolsRunner::buildMakeCommand(det, maSettings, QStringLiteral("clean"), trustRoot, errorOut);
  }
  if (kind == BuildToolKind::Cargo || kind == BuildToolKind::Odin || kind == BuildToolKind::Zig) {
    const auto polySettings = PolyglotBuildDetector::loadWorkspaceSettings(trustRoot);
    const auto det = PolyglotBuildDetector::detectProject(targetPath, trustRoot, polySettings.buildSystemOverride);
    if (kind == BuildToolKind::Cargo) {
      if (det.kind == PolyglotBuildKind::RustStandalone) {
        return PolyglotBuildRunner::buildRustcStandaloneCleanCommand(trustRoot, det.singleSourceFile, polySettings,
                                                                     nullptr, errorOut);
      }
      return PolyglotBuildRunner::buildCargoCommand(trustRoot, det, polySettings, PolyglotBuildAction::Clean, errorOut);
    }
    if (kind == BuildToolKind::Odin) {
      return PolyglotBuildRunner::buildOdinCommand(trustRoot, det, polySettings, PolyglotBuildAction::Clean,
                                                   nullptr, errorOut);
    }
    if (kind == BuildToolKind::Zig) {
      return PolyglotBuildRunner::buildZigCommand(trustRoot, det, polySettings, PolyglotBuildAction::Clean,
                                                  nullptr, errorOut);
    }
  }

  QString singleSrc = targetPath.trimmed();
  if (const QString sib = findSiblingSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());
  QString validatedBin;
  if (!utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(outBin, trustRoot, &validatedBin, errorOut, false)) {
    return {};
  }
  spec.workingDirectory = srcInfo.absolutePath();
  spec.resolvedBuildDir = srcInfo.absolutePath();
  spec.fileToRemove = validatedBin;
  spec.workspaceRoot = trustRoot;
  spec.shellCommand = QStringLiteral("remove %1").arg(quoteShellArg(validatedBin));
  return spec;
}

}  // namespace gridlock::core
