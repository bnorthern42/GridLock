/**
 * @file BuildProfileManager.cpp
 * @brief Implementation of BuildProfileManager command synthesis and CompilerDiagnosticParser.
 */

#include "BuildProfileManager.hpp"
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

bool isBenignBuildLine(const QString& line) {
  static const QRegularExpression kNinjaProgress(QStringLiteral("^\\[\\s*\\d+\\s*/\\s*\\d+\\s*\\]\\s+"));
  static const QRegularExpression kMakePercent(QStringLiteral("^\\[\\s*\\d+%\\]\\s+"));
  return kNinjaProgress.match(line).hasMatch() || kMakePercent.match(line).hasMatch() ||
         line.startsWith(QStringLiteral("ninja: Entering directory")) ||
         line.startsWith(QStringLiteral("ninja: no work to do")) ||
         line.startsWith(QStringLiteral("Scanning dependencies")) ||
         line.startsWith(QStringLiteral("make[")) ||
         line.startsWith(QStringLiteral("-- "));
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

  for (const QString& dirStr : chain) {
    const QDir d(dirStr);
    if (d.exists(QStringLiteral("meson.build"))) return BuildToolKind::Meson;
    if (d.exists(QStringLiteral("CMakeLists.txt"))) return BuildToolKind::CMake;
    if (d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("GNUmakefile"))) return BuildToolKind::Make;
  }
  return BuildToolKind::SingleFileMPI;
}

QString BuildProfileManager::buildSystemName(BuildToolKind kind) {
  switch (kind) {
    case BuildToolKind::Meson: return QStringLiteral("Meson");
    case BuildToolKind::CMake: return QStringLiteral("CMake");
    case BuildToolKind::Make: return QStringLiteral("Make");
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

  for (const QString& dirStr : chain) {
    const QDir d(dirStr);
    if (d.exists(QStringLiteral("meson.build"))) {
      const QString mesonRoot = findMesonProjectRoot(dirStr);
      return !mesonRoot.isEmpty() ? mesonRoot : dirStr;
    }
    if (d.exists(QStringLiteral("CMakeLists.txt")) ||
        d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("GNUmakefile"))) {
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

BuildCommandSpec BuildProfileManager::configureCommand(BuildToolKind kind,
                                                       const QString& projectRoot,
                                                       BuildProfile profile,
                                                       const QString& configuredBuildDir,
                                                       bool reconfigure) {
  BuildCommandSpec spec;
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
    QStringList quotedArgs;
    for (const QString& a : spec.arguments) quotedArgs << (a.contains(QLatin1Char(' ')) || a.contains(QLatin1Char('/')) ? quoteShellArg(a) : a);
    spec.shellCommand = QStringLiteral("meson %1").arg(quotedArgs.join(QLatin1Char(' ')));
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
    QStringList quotedArgs;
    for (const QString& a : spec.arguments) quotedArgs << (a.contains(QLatin1Char(' ')) || a.contains(QLatin1Char('/')) || a.contains(QLatin1Char('=')) ? quoteShellArg(a) : a);
    spec.shellCommand = QStringLiteral("cmake %1").arg(quotedArgs.join(QLatin1Char(' ')));
    return spec;
  }
  return spec;
}

BuildCommandSpec BuildProfileManager::reconfigureCommand(BuildToolKind kind,
                                                         const QString& projectRoot,
                                                         BuildProfile profile,
                                                         const QString& configuredBuildDir,
                                                         bool fallbackIfUnconfigured) {
  const bool useReconfigure =
      !fallbackIfUnconfigured || isBuildDirectoryConfigured(kind, projectRoot, configuredBuildDir);
  return configureCommand(kind, projectRoot, profile, configuredBuildDir, useReconfigure);
}

BuildCommandSpec BuildProfileManager::buildCommand(const QString& targetPath,
                                                   const QString& workspaceDir,
                                                   BuildProfile profile,
                                                   const QString& configuredBuildDir) {
  const BuildToolKind kind = detectBuildSystem(targetPath, workspaceDir);
  const QString root = resolveProjectRoot(targetPath, workspaceDir);
  const QString buildDir = resolveBuildDirectory(kind, root, configuredBuildDir);

  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.workingDirectory = root;
  spec.resolvedBuildDir = buildDir;

  if (kind == BuildToolKind::Meson) {
    const QString ninjaCmd = QStringLiteral("ninja -C %1").arg(quoteShellArg(buildDir));
    if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("build.ninja")))) {
      spec.program = QStringLiteral("ninja");
      spec.arguments = {QStringLiteral("-C"), buildDir};
      spec.shellCommand = ninjaCmd;
    } else {
      const BuildCommandSpec cfg = configureCommand(kind, root, profile, configuredBuildDir, false);
      spec.shellCommand = QStringLiteral("%1 && %2").arg(cfg.shellCommand, ninjaCmd);
      spec.program = QStringLiteral("/bin/sh");
      spec.arguments = {QStringLiteral("-c"), spec.shellCommand};
    }
    return spec;
  }
  if (kind == BuildToolKind::CMake) {
    const QString buildCmd = QStringLiteral("cmake --build %1 -j").arg(quoteShellArg(buildDir));
    if (QFileInfo::exists(QDir(buildDir).filePath(QStringLiteral("CMakeCache.txt")))) {
      spec.program = QStringLiteral("cmake");
      spec.arguments = {QStringLiteral("--build"), buildDir, QStringLiteral("-j")};
      spec.shellCommand = buildCmd;
    } else {
      const BuildCommandSpec cfg = configureCommand(kind, root, profile, configuredBuildDir, false);
      spec.shellCommand = QStringLiteral("%1 && %2").arg(cfg.shellCommand, buildCmd);
      spec.program = QStringLiteral("/bin/sh");
      spec.arguments = {QStringLiteral("-c"), spec.shellCommand};
    }
    return spec;
  }
  if (kind == BuildToolKind::Make) {
    spec.program = QStringLiteral("make");
    spec.arguments = {QStringLiteral("-C"), root, QStringLiteral("-j")};
    spec.shellCommand = QStringLiteral("make -C %1 -j").arg(quoteShellArg(root));
    return spec;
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
                                                   const QString& configuredBuildDir) {
  const BuildToolKind kind = detectBuildSystem(targetPath, workspaceDir);
  const QString root = resolveProjectRoot(targetPath, workspaceDir);
  const QString buildDir = resolveBuildDirectory(kind, root, configuredBuildDir);

  BuildCommandSpec spec;
  spec.buildSystem = kind;
  spec.workingDirectory = root;
  spec.resolvedBuildDir = buildDir;

  if (kind == BuildToolKind::Meson) {
    spec.program = QStringLiteral("ninja");
    spec.arguments = {QStringLiteral("-C"), buildDir, QStringLiteral("-t"), QStringLiteral("clean")};
    spec.shellCommand = QStringLiteral("ninja -C %1 -t clean").arg(quoteShellArg(buildDir));
    return spec;
  }
  if (kind == BuildToolKind::CMake) {
    spec.program = QStringLiteral("cmake");
    spec.arguments = {QStringLiteral("--build"), buildDir, QStringLiteral("--target"), QStringLiteral("clean")};
    spec.shellCommand = QStringLiteral("cmake --build %1 --target clean").arg(quoteShellArg(buildDir));
    return spec;
  }
  if (kind == BuildToolKind::Make) {
    spec.program = QStringLiteral("make");
    spec.arguments = {QStringLiteral("clean"), QStringLiteral("-C"), root};
    spec.shellCommand = QStringLiteral("make clean -C %1").arg(quoteShellArg(root));
    return spec;
  }

  QString singleSrc = targetPath.trimmed();
  if (const QString sib = findSiblingSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());
  spec.program = QStringLiteral("rm");
  spec.arguments = {QStringLiteral("-f"), outBin};
  spec.shellCommand = QStringLiteral("rm -f %1").arg(quoteShellArg(outBin));
  return spec;
}

CompilerDiagnosticParser::CompilerDiagnosticParser(QString baseDirectory)
    : m_baseDirectory(std::move(baseDirectory)) {}

void CompilerDiagnosticParser::setBaseDirectory(const QString& baseDirectory) {
  m_baseDirectory = baseDirectory;
}

void CompilerDiagnosticParser::clear() {
  m_pendingRemainder.clear();
  m_diagnostics.clear();
  m_hasPendingFortranLoc = false;
  m_hasPendingCmakeLoc = false;
}

void CompilerDiagnosticParser::feedChunk(const QString& chunk) {
  if (chunk.isEmpty()) return;
  m_pendingRemainder.append(chunk);
  int nl = -1;
  while ((nl = m_pendingRemainder.indexOf(QLatin1Char('\n'))) >= 0) {
    QString line = m_pendingRemainder.left(nl);
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    m_pendingRemainder.remove(0, nl + 1);
    feedLine(line);
  }
}

QString CompilerDiagnosticParser::resolveDiagnosticPath(const QString& rawPath) const {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed) || m_baseDirectory.isEmpty()) {
    return QDir::cleanPath(trimmed);
  }
  const QString cand = QDir(m_baseDirectory).filePath(trimmed);
  if (QFileInfo::exists(cand)) return QDir::cleanPath(cand);
  return QDir::cleanPath(trimmed);
}

void CompilerDiagnosticParser::appendDiagnostic(const CompilerDiagnostic& diag) {
  for (const auto& existing : m_diagnostics) {
    if (existing.filePath == diag.filePath && existing.line == diag.line &&
        existing.column == diag.column && existing.severity == diag.severity &&
        existing.message == diag.message) {
      return;
    }
  }
  m_diagnostics.append(diag);
}

void CompilerDiagnosticParser::feedLine(const QString& rawLine) {
  const QString line = rawLine.trimmed();
  if (line.isEmpty() || isBenignBuildLine(line)) return;

  // 1. Complete pending CMake Error/Warning block if active.
  if (m_hasPendingCmakeLoc) {
    m_hasPendingCmakeLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(m_pendingCmakeFile);
    d.line = m_pendingCmakeLine;
    d.column = 1;
    d.severity = m_pendingCmakeSeverity;
    d.message = line;
    appendDiagnostic(d);
    return;
  }

  // 2. Complete pending GFortran location block on Error:/Warning: line.
  if (m_hasPendingFortranLoc) {
    static const QRegularExpression kFortranMsg(QStringLiteral("^(Error|Warning|Fatal Error):\\s*(.+)$"));
    if (const auto fm = kFortranMsg.match(line); fm.hasMatch()) {
      m_hasPendingFortranLoc = false;
      CompilerDiagnostic d;
      d.filePath = resolveDiagnosticPath(m_pendingFortranFile);
      d.line = m_pendingFortranLine;
      d.column = m_pendingFortranCol;
      d.severity = (fm.captured(1) == QStringLiteral("Warning")) ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
      d.message = fm.captured(2).trimmed();
      appendDiagnostic(d);
      return;
    }
  }

  // 3. GCC / Clang / GNU as / Meson standard diagnostic: [as: ]file:line[:col]: (error|warning|fatal error|note): message
  if (line.endsWith(QStringLiteral(": Assembler messages:"))) return;
  static const QRegularExpression kGccClang(
      QStringLiteral("^(?:(?:[^\\s:]+-)?as:\\s+)?(.+?):(\\d+):(?:(\\d+):)?\\s*(fatal error|error|warning|note):\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  if (const auto m = kGccClang.match(line); m.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(m.captured(1));
    d.line = m.captured(2).toInt();
    d.column = m.captured(3).isEmpty() ? 1 : m.captured(3).toInt();
    const QString sev = m.captured(4).toLower();
    if (sev == QStringLiteral("warning")) d.severity = DiagnosticSeverity::Warning;
    else if (sev == QStringLiteral("note")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = m.captured(5).trimmed();
    appendDiagnostic(d);
    return;
  }

  // 4. GFortran location header: file:line:col:
  static const QRegularExpression kFortranLoc(QStringLiteral("^(.+?):(\\d+):(\\d+):$"));
  if (const auto fl = kFortranLoc.match(line); fl.hasMatch()) {
    m_hasPendingFortranLoc = true;
    m_pendingFortranFile = fl.captured(1);
    m_pendingFortranLine = fl.captured(2).toInt();
    m_pendingFortranCol = fl.captured(3).toInt();
    return;
  }

  // 4b. Intel ifx / ifort diagnostics: file.f90(42): error #6404: ...
  static const QRegularExpression kIfxDiag(
      QStringLiteral("^(.+?)\\((\\d+)\\):\\s*(catastrophic error|error|warning|remark)\\s*(?:#\\d+)?:\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  if (const auto im = kIfxDiag.match(line); im.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(im.captured(1));
    d.line = im.captured(2).toInt();
    d.column = 1;
    const QString sev = im.captured(3).toLower();
    if (sev == QLatin1String("warning")) d.severity = DiagnosticSeverity::Warning;
    else if (sev == QLatin1String("remark")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = im.captured(4).trimmed();
    appendDiagnostic(d);
    return;
  }

  // 4c. NVIDIA nvfortran diagnostics: NVFORTRAN-S-0038-Message (file.f90: 42)
  static const QRegularExpression kNvfortranDiag(
      QStringLiteral("^NVFORTRAN-([SFWIE])-(\\d+)-(.+?)\\s*\\(([^:()]+):\\s*(\\d+)\\)\\s*$"));
  if (const auto nm = kNvfortranDiag.match(line); nm.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(nm.captured(4));
    d.line = nm.captured(5).toInt();
    d.column = 1;
    const QString sevCode = nm.captured(1);
    if (sevCode == QLatin1String("W")) d.severity = DiagnosticSeverity::Warning;
    else if (sevCode == QLatin1String("I")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = QStringLiteral("[%1] %2").arg(nm.captured(2), nm.captured(3).trimmed());
    appendDiagnostic(d);
    return;
  }

  // 5. CMake Error / Warning: CMake Error at path:line ...:
  static const QRegularExpression kCmakeDiag(
      QStringLiteral("^CMake\\s+(Error|Warning)\\s+at\\s+(.+?):(\\d+)(?:\\s+\\([^)]*\\))?:\\s*(.*)$"));
  if (const auto cm = kCmakeDiag.match(line); cm.hasMatch()) {
    const DiagnosticSeverity sev =
        (cm.captured(1) == QStringLiteral("Warning")) ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
    const QString inlineMsg = cm.captured(4).trimmed();
    if (!inlineMsg.isEmpty()) {
      CompilerDiagnostic d;
      d.filePath = resolveDiagnosticPath(cm.captured(2));
      d.line = cm.captured(3).toInt();
      d.column = 1;
      d.severity = sev;
      d.message = inlineMsg;
      appendDiagnostic(d);
    } else {
      m_hasPendingCmakeLoc = true;
      m_pendingCmakeFile = cm.captured(2);
      m_pendingCmakeLine = cm.captured(3).toInt();
      m_pendingCmakeSeverity = sev;
    }
    return;
  }

  // 6. Linker undefined reference / multiple definition: file:line: undefined reference to ...
  static const QRegularExpression kLinkerDiag(
      QStringLiteral("^(?:.*/ld:\\s+)?(.+?):(\\d+):\\s*(undefined reference to .+|multiple definition of .+)$"));
  if (const auto lm = kLinkerDiag.match(line); lm.hasMatch()) {
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(lm.captured(1));
    d.line = lm.captured(2).toInt();
    d.column = 1;
    d.severity = DiagnosticSeverity::Error;
    d.message = lm.captured(3).trimmed();
    appendDiagnostic(d);
    return;
  }

  static const QRegularExpression kLdBare(QStringLiteral("^(?:/.*)?ld:\\s*(undefined reference to .+)$"));
  if (const auto lb = kLdBare.match(line); lb.hasMatch()) {
    CompilerDiagnostic d;
    d.line = 1;
    d.column = 1;
    d.severity = DiagnosticSeverity::Error;
    d.message = lb.captured(1).trimmed();
    appendDiagnostic(d);
  }
}

QVector<CompilerDiagnostic> CompilerDiagnosticParser::parseOutput(const QString& text, const QString& baseDirectory) {
  CompilerDiagnosticParser parser(baseDirectory);
  parser.feedChunk(text.endsWith(QLatin1Char('\n')) ? text : (text + QLatin1Char('\n')));
  return parser.diagnostics();
}

}  // namespace gridlock::core
