/**
 * @file SingleFileMpiBuildProvider.cpp
 * @brief Built-in `SingleFileMpiBuildProvider` fallback implementation for C/C++/Fortran/Assembly.
 */

#include "NativeBuildProviders.hpp"
#include "NativeBuildProviderHelpers.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core {

QString SingleFileMpiBuildProvider::findSiblingCompilableSource(const QString& targetPath) {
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

BuildDetectionMatch SingleFileMpiBuildProvider::detect(const QString& dir,
                                                       const ProjectFileSnapshot& snapshot) const {
  Q_UNUSED(dir);
  BuildDetectionMatch m;
  QString target = snapshot.targetPath();
  if (target.isEmpty() || snapshot.isDir(target)) return m;
  QString ext = QFileInfo(target).suffix().toLower();
  if (ext.isEmpty() && !snapshot.isVirtual()) {
    const QString sib = findSiblingCompilableSource(target);
    if (!sib.isEmpty()) {
      target = sib;
      ext = QFileInfo(target).suffix().toLower();
    }
  }
  // Strictly refuse non-C/C++/Fortran/Assembly files (never compile .rs, .zig, .odin via mpicxx/g++).
  if (!BuildProfileManager::isCompilableSourceExt(ext)) return m;

  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = snapshot.leafDirectory(target);
  m.manifestPath = target;
  m.precedence = precedence();
  m.isFallback = true;
  return m;
}

QVector<BuildCommandSpec> SingleFileMpiBuildProvider::buildSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};

  QString singleSrc = ctx.targetPath.trimmed();
  if (const QString sib = findSiblingCompilableSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString extLower = srcInfo.suffix().toLower();
  if (!BuildProfileManager::isCompilableSourceExt(extLower)) {
    if (ctx.errorOut) {
      *ctx.errorOut = QStringLiteral(
          "SingleFileMPI refuses unsupported source extension '.%1' (only C/C++/Fortran/Assembly sources are supported).")
                          .arg(extLower);
    }
    return {};
  }

  const QString absSrc = srcInfo.absoluteFilePath();
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());

  if (BuildProfileManager::isAssemblySourceExt(extLower)) {
    const bool usesMpi = BuildProfileManager::assemblySourceUsesMpi(absSrc);
    const bool startOnly = BuildProfileManager::assemblySourceDefinesStartWithoutMain(absSrc);
    const QString resolvedCc = BuildProfileManager::resolveCompilerExecutable(
        usesMpi ? BuildProfileManager::SourceLanguage::C : BuildProfileManager::SourceLanguage::Assembly);
    const QString prog = resolvedCc.isEmpty() ? (usesMpi ? QStringLiteral("mpicc") : QStringLiteral("gcc")) : resolvedCc;
    QStringList args = {QStringLiteral("-g")};
    if (!usesMpi) args << QStringLiteral("-no-pie");
    if (startOnly) args << QStringLiteral("-nostartfiles");
    if (extLower == QStringLiteral("asm")) {
      args << QStringLiteral("-x") << QStringLiteral("assembler-with-cpp");
    }
    args << absSrc << QStringLiteral("-o") << outBin;
    return {detail::makeNativeBuildSpec(BuildToolKind::SingleFileMPI, id(), prog, args, srcInfo.absolutePath(),
                                        srcInfo.absolutePath())};
  }

  const bool isC = (extLower == QStringLiteral("c"));
  const bool isFort = BuildProfileManager::isFortranSourceExt(extLower);
  const auto lang = isFort ? BuildProfileManager::SourceLanguage::Fortran
                           : (isC ? BuildProfileManager::SourceLanguage::C : BuildProfileManager::SourceLanguage::Cxx);
  const QString resolvedCc = BuildProfileManager::resolveCompilerExecutable(lang);
  const QString prog = resolvedCc.isEmpty()
                           ? (isFort ? QStringLiteral("mpifort") : (isC ? QStringLiteral("gcc") : QStringLiteral("g++")))
                           : resolvedCc;
  QStringList args = isFort
                         ? BuildProfileManager::fortranFlagsForProfile(
                               ctx.profile, BuildProfileManager::detectFortranToolchain(prog))
                         : BuildProfileManager::compilerFlagsForProfile(ctx.profile);
  if (BuildProfileManager::sourceFileUsesOpenMp(absSrc) && !args.contains(QStringLiteral("-fopenmp"))) {
    args << QStringLiteral("-fopenmp");
  }
  args << absSrc << QStringLiteral("-o") << outBin;
  return {detail::makeNativeBuildSpec(BuildToolKind::SingleFileMPI, id(), prog, args, srcInfo.absolutePath(),
                                      srcInfo.absolutePath())};
}

QVector<BuildCommandSpec> SingleFileMpiBuildProvider::cleanSteps(const BuildContext& ctx) const {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};

  QString singleSrc = ctx.targetPath.trimmed();
  if (const QString sib = findSiblingCompilableSource(singleSrc); !sib.isEmpty()) singleSrc = sib;
  const QFileInfo srcInfo(singleSrc);
  const QString outBin = srcInfo.dir().filePath(srcInfo.completeBaseName());
  QString validatedBin;
  if (!utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(outBin, trustRoot, &validatedBin,
                                                                  ctx.errorOut, false)) {
    return {};
  }
  BuildCommandSpec spec;
  spec.buildSystem = BuildToolKind::SingleFileMPI;
  spec.providerId = id();
  spec.workingDirectory = srcInfo.absolutePath();
  spec.resolvedBuildDir = srcInfo.absolutePath();
  spec.fileToRemove = validatedBin;
  spec.workspaceRoot = trustRoot;
  spec.shellCommand =
      QStringLiteral("remove %1").arg(utils::WorkspaceSecurityGuard::shellQuotePosix(validatedBin));
  return {spec};
}

}  // namespace gridlock::core
