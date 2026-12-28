/**
 * @file ProjectScaffolder.cpp
 * @brief Validation, file-preview synthesis, and atomic disk scaffolding for `ProjectScaffolder`.
 */

#include "ProjectScaffolder.hpp"
#include "CustomProjectTemplateLoader.hpp"
#include "ProjectScaffolderRunEnvTemplates.hpp"
#include "ProjectScaffolderTemplates.hpp"
#include "providers/GenericScriptBuildProvider.hpp"

#include "../managers/ConfigManager.hpp"
#include "../managers/LaunchConfigManager.hpp"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

namespace gridlock::core {

namespace {

bool hasPathTraversalSegment(const QString& rawPath) {
  const QString normalized = QString(rawPath).replace(QLatin1Char('\\'), QLatin1Char('/'));
  for (const QString& seg : normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
    if (seg == QStringLiteral("..")) return true;
  }
  return false;
}

QString findNearestExistingAncestor(const QString& targetPath) {
  QString cur = QDir::cleanPath(QFileInfo(targetPath).absoluteFilePath());
  while (!cur.isEmpty()) {
    const QFileInfo fi(cur);
    if (fi.exists()) return fi.absoluteFilePath();
    const QString parent = fi.dir().absolutePath();
    if (parent == cur) break;
    cur = parent;
  }
  return QString();
}

QString discoverImportedPrimarySource(const QString& rootDir) {
  static const QRegularExpression cMainRe(QStringLiteral("\\bmain\\s*\\("));
  static const QRegularExpression fProgRe(
      QStringLiteral("^\\s*program\\s+[A-Za-z_][A-Za-z0-9_]*"),
      QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
  const QStringList searchDirs = {QDir(rootDir).filePath(QStringLiteral("src")), rootDir};
  for (const QString& dPath : searchDirs) {
    const QDir d(dPath);
    if (!d.exists()) continue;
    for (const QFileInfo& fi : d.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
      const QString ext = fi.suffix().toLower();
      const bool isCxx = (ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") ||
                          ext == QStringLiteral("cxx") || ext == QStringLiteral("c"));
      const bool isFortran = (ext == QStringLiteral("f90") || ext == QStringLiteral("f95") ||
                              ext == QStringLiteral("f03") || ext == QStringLiteral("f08"));
      if ((!isCxx && !isFortran) || fi.size() > 524288) continue;
      QFile f(fi.absoluteFilePath());
      if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
      const QString head = QString::fromUtf8(f.read(65536));
      if ((isCxx && head.contains(cMainRe)) || (isFortran && head.contains(fProgRe))) {
        return fi.absoluteFilePath();
      }
    }
  }
  return QString();
}

}  // namespace

bool ProjectScaffolder::validateSpec(const ProjectScaffoldSpec& spec,
                                     QString* errorOut,
                                     QString* warningOut) {
  if (errorOut) errorOut->clear();
  if (warningOut) warningOut->clear();

  const QString name = spec.projectName.trimmed();
  if (name.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Project name is required.");
    return false;
  }
  if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name == QStringLiteral("..")) {
    if (errorOut) *errorOut = QStringLiteral("Project name must not contain path separators.");
    return false;
  }
  for (qsizetype i = 0; i < name.size(); ++i) {
    if (name.at(i).unicode() < 0x20U) {
      if (errorOut) *errorOut = QStringLiteral("Project name contains control characters.");
      return false;
    }
  }

  const QString rootRaw = spec.projectRootDir.trimmed();
  if (rootRaw.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Project root directory is required.");
    return false;
  }
  if (hasPathTraversalSegment(rootRaw)) {
    if (errorOut) *errorOut = QStringLiteral("Project root directory must not contain '..' segments.");
    return false;
  }

  const QFileInfo rootInfo(QDir::cleanPath(QFileInfo(rootRaw).absoluteFilePath()));
  if (rootInfo.exists() && !rootInfo.isDir()) {
    if (errorOut) *errorOut = QStringLiteral("Project path points to an existing file instead of a directory.");
    return false;
  }

  const QString ancestor = findNearestExistingAncestor(rootInfo.absoluteFilePath());
  if (ancestor.isEmpty() || !QFileInfo(ancestor).isWritable()) {
    if (errorOut) *errorOut = QStringLiteral("Target location is not writable: %1").arg(ancestor.isEmpty() ? rootRaw : ancestor);
    return false;
  }

  if (spec.templateId == ProjectTemplateId::Custom) {
    const QString customId = spec.customTemplateId.trimmed();
    if (customId.isEmpty()) {
      if (errorOut) *errorOut = QStringLiteral("Custom template identifier is required.");
      return false;
    }
    CustomProjectTemplate tmpl;
    QString findWarn;
    if (!CustomProjectTemplateLoader::findTemplateById(
            customId, &tmpl, spec.customTemplatesDirOverride, &findWarn)) {
      if (errorOut) {
        *errorOut = findWarn.isEmpty()
                        ? QStringLiteral("Custom template '%1' was not found.").arg(customId)
                        : findWarn;
      }
      return false;
    }
    CustomTemplateRenderContext ctx;
    ctx.projectName = name;
    ctx.targetId = sanitizeTargetIdentifier(name);
    ctx.projectDir = rootInfo.absoluteFilePath();
    ctx.entryFile = tmpl.entryFile;
    QList<ScaffoldedFilePreview> rendered;
    QString renderErr;
    if (!CustomProjectTemplateLoader::renderTemplateFiles(tmpl, ctx, &rendered, &renderErr)) {
      if (errorOut) *errorOut = renderErr;
      return false;
    }
  }

  if (spec.templateId == ProjectTemplateId::ImportExisting) {
    if (!rootInfo.exists() || !rootInfo.isDir()) {
      if (errorOut) *errorOut = QStringLiteral("Existing directory does not exist: %1").arg(rootInfo.absoluteFilePath());
      return false;
    }
  } else if (spec.templateId == ProjectTemplateId::ExistingBinarySlurm) {
    const QString binRaw = spec.targetBinaryPath.trimmed();
    if (binRaw.isEmpty()) {
      if (errorOut) *errorOut = QStringLiteral("Target binary path is required for Existing Binary / Slurm projects.");
      return false;
    }
    const QFileInfo binInfo(QFileInfo(binRaw).isRelative() ? QDir(rootInfo.absoluteFilePath()).filePath(binRaw) : binRaw);
    if (!binInfo.exists() || !binInfo.isFile()) {
      if (errorOut) *errorOut = QStringLiteral("Target binary does not exist: %1").arg(binInfo.absoluteFilePath());
      return false;
    }
  } else if (rootInfo.exists()) {
    const QDir existingDir(rootInfo.absoluteFilePath());
    const QStringList entries = existingDir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries);
    bool hasUserEntries = false;
    for (const QString& e : entries) {
      if (e != QStringLiteral(".gridlock")) {
        hasUserEntries = true;
        break;
      }
    }
    if (hasUserEntries && warningOut) {
      *warningOut = QStringLiteral("Target directory already contains files; existing files will not be overwritten.");
    }
    if (!spec.allowNonEmptyDir) {
      for (const auto& preview : generatedFilePreview(spec)) {
        if (preview.relativePath.startsWith(QStringLiteral(".gridlock/"))) continue;
        if (existingDir.exists(preview.relativePath)) {
          if (errorOut) {
            *errorOut = QStringLiteral("Refusing to overwrite existing file '%1' in %2.")
                            .arg(preview.relativePath, rootInfo.absoluteFilePath());
          }
          return false;
        }
      }
    }
  }

  if (templateUsesMpi(spec.templateId) && (spec.mpiRanks < 1 || spec.mpiRanks > 4096)) {
    if (errorOut) *errorOut = QStringLiteral("MPI rank count must be between 1 and 4096.");
    return false;
  }
  if (!detail::validateRunEnvironmentSpec(spec, errorOut, warningOut)) {
    return false;
  }
  return true;
}

QList<ScaffoldedFilePreview> ProjectScaffolder::generatedFilePreview(const ProjectScaffoldSpec& spec) {
  QList<ScaffoldedFilePreview> files;
  const QString targetId = sanitizeTargetIdentifier(spec.projectName);
  const QString relBin = defaultRelativeBinaryPath(spec, targetId);

  if (spec.templateId == ProjectTemplateId::Custom) {
    CustomProjectTemplate tmpl;
    if (CustomProjectTemplateLoader::findTemplateById(
            spec.customTemplateId, &tmpl, spec.customTemplatesDirOverride)) {
      CustomTemplateRenderContext ctx;
      ctx.projectName = spec.projectName.trimmed();
      ctx.targetId = targetId;
      ctx.projectDir = QDir::cleanPath(QFileInfo(spec.projectRootDir.trimmed()).absoluteFilePath());
      ctx.entryFile = tmpl.entryFile;
      QList<ScaffoldedFilePreview> rendered;
      if (CustomProjectTemplateLoader::renderTemplateFiles(tmpl, ctx, &rendered)) {
        bool hasGitIgnore = false;
        for (const auto& f : rendered) {
          if (f.relativePath == QStringLiteral(".gitignore")) hasGitIgnore = true;
          files.append(f);
        }
        if (spec.createGitIgnore && !hasGitIgnore) {
          files.append({QStringLiteral(".gitignore"), detail::buildGitIgnore(spec.templateId), false});
        }
      }
    }
  } else if (isCreationTemplate(spec.templateId)) {
    const QString srcRel = detail::primarySourceRelativePath(spec.templateId);
    for (const auto& srcFile : detail::buildTemplateSourceFiles(spec.templateId, spec.buildSystem, targetId)) {
      files.append(srcFile);
    }

    if (spec.buildSystem == BuildSystemKind::CMake) {
      files.append({QStringLiteral("CMakeLists.txt"), detail::buildCMakeLists(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Meson) {
      files.append({QStringLiteral("meson.build"), detail::buildMesonFile(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Make) {
      files.append({QStringLiteral("Makefile"), detail::buildMakefile(spec.templateId, targetId, srcRel), false});
    } else {
      for (const auto& buildFile :
           detail::buildExtendedBuildSystemFiles(spec.templateId, spec.buildSystem, targetId, srcRel)) {
        files.append(buildFile);
      }
    }

    if (spec.createGitIgnore) {
      files.append({QStringLiteral(".gitignore"), detail::buildGitIgnore(spec.templateId), false});
    }

    const QString chosenStd = spec.languageStandard.trimmed().toLower();
    const QString defaultStd = defaultLanguageStandardForTemplate(spec.templateId);
    const bool applyStandard =
        !chosenStd.isEmpty() &&
        supportedLanguageStandardsForTemplate(spec.templateId).contains(chosenStd) &&
        (chosenStd != defaultStd || chosenStd.startsWith(QLatin1Char('f')));
    if (applyStandard) {
      for (auto& f : files) {
        if (f.relativePath.startsWith(QLatin1String("src/")) || f.relativePath.startsWith(QLatin1String("app/")) ||
            f.relativePath.startsWith(QLatin1String("test/")) || f.relativePath == QLatin1String(".gitignore")) {
          continue;
        }
        if (chosenStd.startsWith(QLatin1String("c++"))) {
          const QString num = chosenStd.mid(3);
          f.content.replace(QStringLiteral("CMAKE_CXX_STANDARD 23"), QStringLiteral("CMAKE_CXX_STANDARD ") + num);
          f.content.replace(QStringLiteral("cpp_std=c++23"), QStringLiteral("cpp_std=") + chosenStd);
          f.content.replace(QStringLiteral("-std=c++23"), QStringLiteral("-std=") + chosenStd);
          f.content.replace(QStringLiteral("set_languages(\"c++23\")"),
                            QStringLiteral("set_languages(\"%1\")").arg(chosenStd));
        } else if (chosenStd.startsWith(QLatin1Char('c'))) {
          const QString num = chosenStd.mid(1);
          f.content.replace(QStringLiteral("CMAKE_C_STANDARD 17"), QStringLiteral("CMAKE_C_STANDARD ") + num);
          f.content.replace(QStringLiteral("c_std=c17"), QStringLiteral("c_std=") + chosenStd);
          f.content.replace(QStringLiteral("-std=c17"), QStringLiteral("-std=") + chosenStd);
          f.content.replace(QStringLiteral("set_languages(\"c17\")"),
                            QStringLiteral("set_languages(\"%1\")").arg(chosenStd));
        } else if (chosenStd.startsWith(QLatin1Char('f'))) {
          const QString stdFlag = QStringLiteral("-std=") + chosenStd;
          if (f.relativePath == QLatin1String("CMakeLists.txt")) {
            f.content.replace(QStringLiteral("PRIVATE -g -O0"),
                              QStringLiteral("PRIVATE %1 -g -O0").arg(stdFlag));
          } else if (f.relativePath == QLatin1String("Makefile")) {
            f.content.replace(QStringLiteral("FFLAGS ?="),
                              QStringLiteral("FFLAGS ?= %1").arg(stdFlag));
          } else if (f.relativePath == QLatin1String("build.ninja")) {
            f.content.replace(QStringLiteral("fflags = "),
                              QStringLiteral("fflags = %1 ").arg(stdFlag));
          } else if (f.relativePath == QLatin1String("Makefile.am")) {
            f.content.replace(QStringLiteral("AM_FCFLAGS ="),
                              QStringLiteral("AM_FCFLAGS = %1").arg(stdFlag));
          } else if (f.relativePath == QLatin1String("meson.build")) {
            const qsizetype execPos = f.content.indexOf(QStringLiteral("executable("));
            const qsizetype closePos = (execPos >= 0) ? f.content.indexOf(QStringLiteral(")\n"), execPos) : -1;
            if (closePos >= 0) {
              f.content.insert(closePos, QStringLiteral(", fortran_args : ['%1']").arg(stdFlag));
            }
          } else if (f.relativePath == QLatin1String("build.sh")) {
            f.content.replace(QStringLiteral("mpifort "), QStringLiteral("mpifort %1 ").arg(stdFlag));
            f.content.replace(QStringLiteral("gfortran "), QStringLiteral("gfortran %1 ").arg(stdFlag));
          }
        }
      }
    }
  }

  if (spec.generateSpackEnvironment) {
    files.append({QStringLiteral("spack.yaml"), detail::buildSpackEnvironment(spec.templateId, targetId), false});
  }

  if (spec.generateSlurmBatchScript) {
    const QString batchBin = relBin.isEmpty() ? QStringLiteral("./a.out") : relBin;
    files.append({QStringLiteral("job.sbatch"), detail::buildSlurmBatchScript(spec, batchBin), true});
  }

  for (const auto& runEnvFile : detail::buildRunEnvironmentFiles(spec, targetId, relBin)) {
    files.append(runEnvFile);
  }

  const int effectiveRanks = templateUsesMpi(spec.templateId) ? std::clamp(spec.mpiRanks, 1, 4096) : 1;
  const QString effectiveMpiArgs = templateUsesMpi(spec.templateId) ? spec.mpiExtraFlags.trimmed() : QString();
  const QString settingsPreview = QStringLiteral(
      "[project]\n"
      "projectName = \"%1\"\n"
      "targetBinary = \"%2\"\n"
      "mpiRanks = %3\n"
      "mpiArgs = \"%4\"\n")
                                      .arg(spec.projectName.trimmed(), relBin)
                                      .arg(effectiveRanks)
                                      .arg(effectiveMpiArgs) +
                                  detail::buildRunEnvironmentSettingsPreview(spec, targetId);
  files.append({QStringLiteral(".gridlock/settings.toml"), settingsPreview, false});
  return files;
}

ProjectScaffoldResult ProjectScaffolder::scaffoldProject(const ProjectScaffoldSpec& spec) {
  ProjectScaffoldResult res;
  if (!validateSpec(spec, &res.errorMessage)) return res;

  const QString cleanRoot = QDir::cleanPath(QFileInfo(spec.projectRootDir.trimmed()).absoluteFilePath());
  if (!QDir().mkpath(cleanRoot) || !QDir().mkpath(QDir(cleanRoot).filePath(QStringLiteral(".gridlock")))) {
    res.errorMessage = QStringLiteral("Failed to create project directory: %1").arg(cleanRoot);
    return res;
  }
  const QFileInfo rootFi(cleanRoot);
  res.resolvedProjectRoot = !rootFi.canonicalFilePath().isEmpty() ? rootFi.canonicalFilePath() : rootFi.absoluteFilePath();

  const QList<ScaffoldedFilePreview> previews = generatedFilePreview(spec);
  for (const ScaffoldedFilePreview& item : previews) {
    if (item.relativePath.startsWith(QStringLiteral(".gridlock/"))) continue;
    if (!CustomProjectTemplateLoader::validateSafeRelativeOutputPath(item.relativePath, &res.errorMessage)) {
      return res;
    }
    const QString absPath = QDir(res.resolvedProjectRoot).filePath(item.relativePath);
    if (QFileInfo::exists(absPath) && spec.allowNonEmptyDir) continue;
    const QString parentDir = QFileInfo(absPath).absolutePath();
    if (!QDir().mkpath(parentDir)) {
      res.errorMessage = QStringLiteral("Failed to create parent directory: %1").arg(parentDir);
      return res;
    }
    const QString canonParent = QFileInfo(parentDir).canonicalFilePath();
    if (!canonParent.isEmpty() && canonParent != res.resolvedProjectRoot &&
        !canonParent.startsWith(res.resolvedProjectRoot + QLatin1Char('/'))) {
      res.errorMessage = QStringLiteral("Refusing to write outside project root: %1").arg(item.relativePath);
      return res;
    }
    QSaveFile sf(absPath);
    const QByteArray bytes = item.content.toUtf8();
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Text) || sf.write(bytes) != bytes.size() || !sf.commit()) {
      res.errorMessage = QStringLiteral("Failed to write file: %1").arg(absPath);
      return res;
    }
    if (item.executable) {
      QFile::setPermissions(absPath, QFile::permissions(absPath) | QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther);
    }
    res.createdFiles.append(absPath);
  }

  const QString targetId = sanitizeTargetIdentifier(spec.projectName);
  const QString relOrRawBin = defaultRelativeBinaryPath(spec, targetId);
  QString resolvedTargetBin;
  if (!relOrRawBin.isEmpty()) {
    resolvedTargetBin = QFileInfo(relOrRawBin).isRelative()
                            ? QDir(res.resolvedProjectRoot).filePath(relOrRawBin)
                            : QDir::cleanPath(relOrRawBin);
  }

  const bool usesMpi = templateUsesMpi(spec.templateId);
  auto& cfg = ConfigManager::instance();
  cfg.setWorkspace(res.resolvedProjectRoot);
  cfg.setLastOpenDir(QFileInfo(res.resolvedProjectRoot).dir().absolutePath());
  ProjectSettings ps = cfg.loadProjectSettings();
  ps.projectName = spec.projectName.trimmed();
  if (!resolvedTargetBin.isEmpty()) {
    ps.targetBinary = resolvedTargetBin.toStdString();
  }
  ps.workingDirectory = res.resolvedProjectRoot.toStdString();
  ps.targetArguments = spec.targetArguments.trimmed();
  ps.programArguments = ps.targetArguments.toStdString();
  ps.mpiRanks = usesMpi ? std::clamp(spec.mpiRanks, 1, 4096) : 1;
  ps.mpiArgs = usesMpi ? spec.mpiExtraFlags.trimmed() : QString();
  cfg.saveProjectSettings(ps);

  if (spec.runEnvironment != ProjectRunEnvironment::LocalHost) {
    const LaunchConfiguration runEnvCfg = detail::buildRunEnvironmentLaunchConfig(
        spec, targetId, relOrRawBin, res.resolvedProjectRoot, resolvedTargetBin);
    if (!LaunchConfigManager::instance().saveForWorkspace(
            res.resolvedProjectRoot, {runEnvCfg}, runEnvCfg.id)) {
      res.errorMessage = QStringLiteral("Failed to persist launch configuration for %1.")
                             .arg(runEnvironmentDisplayName(spec.runEnvironment));
      return res;
    }
  }

  if (isCreationTemplate(spec.templateId) && spec.buildSystem == BuildSystemKind::GenericScript) {
    GenericBuildConfig gcfg;
    gcfg.present = true;
    gcfg.program = QStringLiteral("scripts/build.sh");
    gcfg.buildArgs = {QStringLiteral("build")};
    gcfg.cleanArgs = {QStringLiteral("clean")};
    gcfg.testArgs = {QStringLiteral("test")};
    gcfg.outputDirs = {QStringLiteral("build")};
    QString genericErr;
    if (!GenericScriptBuildProvider::saveConfig(res.resolvedProjectRoot, gcfg, &genericErr)) {
      res.errorMessage = genericErr;
      return res;
    }
  }

  if (usesMpi) {
    DebuggerSettings ds = cfg.debuggerSettings();
    if (!spec.mpiLauncher.trimmed().isEmpty()) {
      ds.mpiExecutable = spec.mpiLauncher.trimmed();
    } else if (ds.mpiExecutable.trimmed().isEmpty()) {
      ds.mpiExecutable = QStringLiteral("mpirun");
    }
    ds.defaultRanks = ps.mpiRanks;
    ds.mpiArgs = ps.mpiArgs;
    if (!spec.mpiLauncherFamily.trimmed().isEmpty()) {
      ds.mpiLauncherFamily = spec.mpiLauncherFamily.trimmed();
    }
    cfg.saveDebuggerSettings(ds);
  }

  res.configuredTargetBinaryPath = QString::fromStdString(ps.targetBinary);
  const QString settingsPath = QDir(res.resolvedProjectRoot).filePath(QStringLiteral(".gridlock/settings.toml"));
  const QString workspacePath = QDir(res.resolvedProjectRoot).filePath(QStringLiteral(".gridlock/workspace.toml"));
  if (QFileInfo::exists(settingsPath)) res.createdFiles.append(settingsPath);
  if (QFileInfo::exists(workspacePath)) res.createdFiles.append(workspacePath);

  if (spec.templateId == ProjectTemplateId::Custom) {
    CustomProjectTemplate tmpl;
    if (CustomProjectTemplateLoader::findTemplateById(
            spec.customTemplateId, &tmpl, spec.customTemplatesDirOverride)) {
      CustomTemplateRenderContext ctx;
      ctx.projectName = spec.projectName.trimmed();
      ctx.targetId = targetId;
      ctx.projectDir = res.resolvedProjectRoot;
      ctx.entryFile = tmpl.entryFile;
      const QString renderedEntry =
          CustomProjectTemplateLoader::substitutePlaceholders(tmpl.entryFile.trimmed(), ctx);
      if (!renderedEntry.isEmpty() &&
          CustomProjectTemplateLoader::validateSafeRelativeOutputPath(renderedEntry)) {
        res.primarySourcePath = QDir(res.resolvedProjectRoot).filePath(renderedEntry);
      }
    }
    if (res.primarySourcePath.isEmpty()) {
      for (const ScaffoldedFilePreview& item : previews) {
        if (!item.relativePath.startsWith(QStringLiteral(".gridlock/")) &&
            item.relativePath != QStringLiteral(".gitignore") &&
            item.relativePath != QStringLiteral("spack.yaml") &&
            item.relativePath != QStringLiteral("job.sbatch")) {
          res.primarySourcePath = QDir(res.resolvedProjectRoot).filePath(item.relativePath);
          break;
        }
      }
    }
  } else if (isCreationTemplate(spec.templateId)) {
    res.primarySourcePath = QDir(res.resolvedProjectRoot).filePath(detail::primarySourceRelativePath(spec.templateId));
    res.suggestedBreakpointLine = detail::starterBreakpointLine(spec.templateId);
  } else if (spec.templateId == ProjectTemplateId::ImportExisting) {
    res.primarySourcePath = discoverImportedPrimarySource(res.resolvedProjectRoot);
  }

  res.success = true;
  return res;
}

}  // namespace gridlock::core
