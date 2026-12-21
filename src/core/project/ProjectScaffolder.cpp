/**
 * @file ProjectScaffolder.cpp
 * @brief Implementation of HPC project template scaffolding and host toolchain probing.
 */

#include "ProjectScaffolder.hpp"
#include "CustomProjectTemplateLoader.hpp"
#include "ProjectScaffolderTemplates.hpp"

#include "../managers/ConfigManager.hpp"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QStringList defaultHpcSearchPaths() {
  QStringList dirs = {
      QStringLiteral("/usr/lib64/openmpi/bin"),
      QStringLiteral("/usr/lib/openmpi/bin"),
      QStringLiteral("/usr/lib64/mpich/bin"),
      QStringLiteral("/usr/lib/mpich/bin"),
      QStringLiteral("/usr/local/bin"),
      QStringLiteral("/usr/bin"),
  };
  const QString envPath = qEnvironmentVariable("PATH");
  for (const QString& entry : envPath.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
    if (!dirs.contains(entry)) dirs.prepend(entry);
  }
  return dirs;
}

QString probeTool(const QString& configuredOverride,
                  const QStringList& candidates,
                  const QStringList& searchPathsOverride,
                  bool useOverrideList) {
  if (!useOverrideList && !configuredOverride.trimmed().isEmpty()) {
    const QString trimmed = configuredOverride.trimmed();
    if (trimmed.contains(QLatin1Char('/'))) {
      const QFileInfo fi(trimmed);
      if (fi.exists() && fi.isFile() && fi.isExecutable()) return fi.absoluteFilePath();
    } else {
      if (const QString found = QStandardPaths::findExecutable(trimmed); !found.isEmpty()) return found;
      if (const QString found = QStandardPaths::findExecutable(trimmed, defaultHpcSearchPaths()); !found.isEmpty()) {
        return found;
      }
    }
  }
  for (const QString& name : candidates) {
    if (useOverrideList) {
      if (searchPathsOverride.isEmpty()) continue;
      if (const QString found = QStandardPaths::findExecutable(name, searchPathsOverride); !found.isEmpty()) {
        return found;
      }
    } else {
      if (const QString found = QStandardPaths::findExecutable(name); !found.isEmpty()) return found;
      if (const QString found = QStandardPaths::findExecutable(name, defaultHpcSearchPaths()); !found.isEmpty()) {
        return found;
      }
    }
  }
  return QString();
}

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

QString computeDefaultRelativeBinary(const ProjectScaffoldSpec& spec, const QString& targetId) {
  if (!spec.targetBinaryPath.trimmed().isEmpty()) return spec.targetBinaryPath.trimmed();
  if (!ProjectScaffolder::isCreationTemplate(spec.templateId)) return QString();
  if (spec.templateId == ProjectTemplateId::Custom) {
    CustomProjectTemplate tmpl;
    if (CustomProjectTemplateLoader::findTemplateById(
            spec.customTemplateId, &tmpl, spec.customTemplatesDirOverride) &&
        !tmpl.defaultBinary.trimmed().isEmpty()) {
      CustomTemplateRenderContext ctx;
      ctx.projectName = spec.projectName.trimmed();
      ctx.targetId = targetId;
      ctx.projectDir = QDir::cleanPath(QFileInfo(spec.projectRootDir.trimmed()).absoluteFilePath());
      ctx.entryFile = tmpl.entryFile;
      return CustomProjectTemplateLoader::substitutePlaceholders(tmpl.defaultBinary.trimmed(), ctx);
    }
    return QStringLiteral("build/") + targetId;
  }
  switch (spec.buildSystem) {
    case BuildSystemKind::CMake:
    case BuildSystemKind::Make:
      return QStringLiteral("build/") + targetId;
    case BuildSystemKind::Meson:
      return QStringLiteral("builddir/") + targetId;
    case BuildSystemKind::SingleFile:
      return QStringLiteral("src/") + targetId;
  }
  return QStringLiteral("build/") + targetId;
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

QString HostToolchainInfo::preferredMpiLauncher() const {
  if (!mpirunPath.isEmpty()) return mpirunPath;
  if (!mpiexecPath.isEmpty()) return mpiexecPath;
  if (!srunPath.isEmpty()) return srunPath;
  return QStringLiteral("mpirun");
}

bool HostToolchainInfo::hasCompilerForTemplate(ProjectTemplateId id) const {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiOpenMpCpp:
      return !mpicxxPath.isEmpty();
    case ProjectTemplateId::MpiC:
      return !mpiccPath.isEmpty();
    case ProjectTemplateId::MpiFortran:
      return !mpifortPath.isEmpty();
    case ProjectTemplateId::AsmX86_64:
      return !ccPath.isEmpty();
    case ProjectTemplateId::AsmArm64:
      return !aarch64CcPath.isEmpty() || !ccPath.isEmpty();
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return true;
  }
  return true;
}

bool HostToolchainInfo::hasBuildTool(BuildSystemKind kind) const {
  switch (kind) {
    case BuildSystemKind::CMake:
      return !cmakePath.isEmpty() && (!ninjaPath.isEmpty() || !makePath.isEmpty());
    case BuildSystemKind::Meson:
      return !mesonPath.isEmpty() && !ninjaPath.isEmpty();
    case BuildSystemKind::Make:
      return !makePath.isEmpty();
    case BuildSystemKind::SingleFile:
      return true;
  }
  return true;
}

QStringList HostToolchainInfo::missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const {
  QStringList missing;
  if (id == ProjectTemplateId::MpiCpp || id == ProjectTemplateId::MpiOpenMpCpp) {
    if (mpicxxPath.isEmpty()) missing << QStringLiteral("mpicxx");
  } else if (id == ProjectTemplateId::MpiC) {
    if (mpiccPath.isEmpty()) missing << QStringLiteral("mpicc");
  } else if (id == ProjectTemplateId::MpiFortran) {
    if (mpifortPath.isEmpty()) missing << QStringLiteral("mpifort");
  } else if (id == ProjectTemplateId::AsmX86_64) {
    if (ccPath.isEmpty()) missing << QStringLiteral("gcc/cc");
  } else if (id == ProjectTemplateId::AsmArm64) {
    if (aarch64CcPath.isEmpty() && ccPath.isEmpty()) missing << QStringLiteral("aarch64-linux-gnu-gcc/gcc");
  }
  const bool needsBuildTool = ProjectScaffolder::isCreationTemplate(id) && id != ProjectTemplateId::Custom;
  if (needsBuildTool) {
    if (buildSystem == BuildSystemKind::CMake) {
      if (cmakePath.isEmpty()) missing << QStringLiteral("cmake");
      if (ninjaPath.isEmpty() && makePath.isEmpty()) missing << QStringLiteral("ninja/make");
    } else if (buildSystem == BuildSystemKind::Meson) {
      if (mesonPath.isEmpty()) missing << QStringLiteral("meson");
      if (ninjaPath.isEmpty()) missing << QStringLiteral("ninja");
    } else if (buildSystem == BuildSystemKind::Make) {
      if (makePath.isEmpty()) missing << QStringLiteral("make");
    }
  }
  const bool usesMpi = (id == ProjectTemplateId::MpiCpp || id == ProjectTemplateId::MpiC ||
                        id == ProjectTemplateId::MpiOpenMpCpp || id == ProjectTemplateId::MpiFortran ||
                        id == ProjectTemplateId::ImportExisting || id == ProjectTemplateId::ExistingBinarySlurm);
  if (usesMpi && mpirunPath.isEmpty() && mpiexecPath.isEmpty() && srunPath.isEmpty()) {
    missing << QStringLiteral("mpirun/mpiexec");
  }
  if (id != ProjectTemplateId::Custom && gdbPath.isEmpty() && lldbDapPath.isEmpty()) {
    missing << QStringLiteral("gdb");
  }
  return missing;
}

QString ProjectScaffolder::templateKey(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp: return QStringLiteral("mpi_cpp");
    case ProjectTemplateId::MpiC: return QStringLiteral("mpi_c");
    case ProjectTemplateId::MpiOpenMpCpp: return QStringLiteral("mpi_openmp_cpp");
    case ProjectTemplateId::MpiFortran: return QStringLiteral("mpi_fortran");
    case ProjectTemplateId::AsmX86_64: return QStringLiteral("asm_x86_64");
    case ProjectTemplateId::AsmArm64: return QStringLiteral("asm_arm64");
    case ProjectTemplateId::Custom: return QStringLiteral("custom");
    case ProjectTemplateId::ImportExisting: return QStringLiteral("import_existing");
    case ProjectTemplateId::ExistingBinarySlurm: return QStringLiteral("existing_binary_slurm");
  }
  return QStringLiteral("mpi_cpp");
}

ProjectTemplateId ProjectScaffolder::templateFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QStringLiteral("mpi_c")) return ProjectTemplateId::MpiC;
  if (k == QStringLiteral("mpi_openmp_cpp")) return ProjectTemplateId::MpiOpenMpCpp;
  if (k == QStringLiteral("mpi_fortran")) return ProjectTemplateId::MpiFortran;
  if (k == QStringLiteral("asm_x86_64") || k == QStringLiteral("x86_64_asm")) return ProjectTemplateId::AsmX86_64;
  if (k == QStringLiteral("asm_arm64") || k == QStringLiteral("arm64_asm") || k == QStringLiteral("aarch64_asm")) {
    return ProjectTemplateId::AsmArm64;
  }
  if (k == QStringLiteral("custom")) return ProjectTemplateId::Custom;
  if (k == QStringLiteral("import_existing")) return ProjectTemplateId::ImportExisting;
  if (k == QStringLiteral("existing_binary_slurm")) return ProjectTemplateId::ExistingBinarySlurm;
  return ProjectTemplateId::MpiCpp;
}

QString ProjectScaffolder::templateDisplayName(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp: return QStringLiteral("MPI C++23 Application");
    case ProjectTemplateId::MpiC: return QStringLiteral("MPI C17 Application");
    case ProjectTemplateId::MpiOpenMpCpp: return QStringLiteral("MPI + OpenMP Hybrid (C++23)");
    case ProjectTemplateId::MpiFortran: return QStringLiteral("Fortran MPI Application");
    case ProjectTemplateId::AsmX86_64: return QStringLiteral("x86-64 Assembly (GAS)");
    case ProjectTemplateId::AsmArm64: return QStringLiteral("ARM64 / AArch64 Assembly (GAS)");
    case ProjectTemplateId::Custom: return QStringLiteral("Custom Global Template");
    case ProjectTemplateId::ImportExisting: return QStringLiteral("Import Existing Source Tree");
    case ProjectTemplateId::ExistingBinarySlurm: return QStringLiteral("Existing Binary / Slurm Target");
  }
  return QStringLiteral("MPI C++23 Application");
}

QString ProjectScaffolder::templateDescription(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
      return QStringLiteral("Scaffolds a C++23 MPI collective starter with debug symbols (-g -O0).");
    case ProjectTemplateId::MpiC:
      return QStringLiteral("Scaffolds a C17 MPI starter program ready for multi-rank inspection.");
    case ProjectTemplateId::MpiOpenMpCpp:
      return QStringLiteral("Scaffolds an MPI_THREAD_FUNNELED + OpenMP parallel reduction starter.");
    case ProjectTemplateId::MpiFortran:
      return QStringLiteral("Scaffolds a Fortran 2008 MPI starter program (.f90) with debug flags.");
    case ProjectTemplateId::AsmX86_64:
      return QStringLiteral("Scaffolds a debuggable x86-64 GNU Assembly starter (src/main.s) exercising general-purpose registers with -g -no-pie.");
    case ProjectTemplateId::AsmArm64:
      return QStringLiteral("Scaffolds a debuggable ARM64 (AArch64) GNU Assembly starter (src/main.s) supporting native builds and CROSS_COMPILE.");
    case ProjectTemplateId::Custom:
      return QStringLiteral("Scaffolds a project from a user-defined TOML or Lua template in the global GridLock config directory.");
    case ProjectTemplateId::ImportExisting:
      return QStringLiteral("Initializes .gridlock/ workspace config inside an existing repository without touching sources.");
    case ProjectTemplateId::ExistingBinarySlurm:
      return QStringLiteral("Wraps a pre-compiled ELF executable with optional Slurm sbatch submission script.");
  }
  return QString();
}

bool ProjectScaffolder::isCreationTemplate(ProjectTemplateId id) {
  return id != ProjectTemplateId::ImportExisting && id != ProjectTemplateId::ExistingBinarySlurm;
}

QString ProjectScaffolder::buildSystemKey(BuildSystemKind kind) {
  switch (kind) {
    case BuildSystemKind::CMake: return QStringLiteral("cmake");
    case BuildSystemKind::Meson: return QStringLiteral("meson");
    case BuildSystemKind::Make: return QStringLiteral("make");
    case BuildSystemKind::SingleFile: return QStringLiteral("single_file");
  }
  return QStringLiteral("cmake");
}

BuildSystemKind ProjectScaffolder::buildSystemFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QStringLiteral("meson")) return BuildSystemKind::Meson;
  if (k == QStringLiteral("make") || k == QStringLiteral("makefile")) return BuildSystemKind::Make;
  if (k == QStringLiteral("single_file") || k == QStringLiteral("singlefile")) return BuildSystemKind::SingleFile;
  return BuildSystemKind::CMake;
}

QString ProjectScaffolder::buildSystemDisplayName(BuildSystemKind kind) {
  switch (kind) {
    case BuildSystemKind::CMake: return QStringLiteral("CMake");
    case BuildSystemKind::Meson: return QStringLiteral("Meson");
    case BuildSystemKind::Make: return QStringLiteral("Makefile");
    case BuildSystemKind::SingleFile: return QStringLiteral("Single-File Compiler");
  }
  return QStringLiteral("CMake");
}

QString ProjectScaffolder::sanitizeTargetIdentifier(const QString& rawName) {
  QString out;
  out.reserve(rawName.size() + 4);
  bool lastUnderscore = false;
  const QString trimmedName = rawName.trimmed();
  for (qsizetype i = 0; i < trimmedName.size(); ++i) {
    const char16_t ch = trimmedName.at(i).unicode();
    if (QChar::isLetterOrNumber(ch)) {
      out.append(QChar(static_cast<char16_t>(QChar::toLower(ch))));
      lastUnderscore = false;
    } else if (!out.isEmpty() && !lastUnderscore) {
      out.append(QLatin1Char('_'));
      lastUnderscore = true;
    }
  }
  while (out.endsWith(QLatin1Char('_'))) out.chop(1);
  if (out.isEmpty()) return QStringLiteral("mpi_app");
  if (out.front().isDigit()) out.prepend(QStringLiteral("app_"));
  if (out.size() > 60) out.truncate(60);
  return out;
}

HostToolchainInfo ProjectScaffolder::detectHostToolchain(const QStringList& searchPathsOverride) {
  const bool useOverride = !searchPathsOverride.isEmpty();
  const auto ds = ConfigManager::instance().debuggerSettings();
  const auto sl = ConfigManager::instance().slurmSettings();

  HostToolchainInfo info;
  info.mpicxxPath = probeTool(QString(), {QStringLiteral("mpicxx"), QStringLiteral("mpic++")}, searchPathsOverride, useOverride);
  info.mpiccPath = probeTool(QString(), {QStringLiteral("mpicc")}, searchPathsOverride, useOverride);
  info.mpifortPath = probeTool(QString(), {QStringLiteral("mpifort"), QStringLiteral("mpif90")}, searchPathsOverride, useOverride);
  info.ccPath = probeTool(QString(), {QStringLiteral("gcc"), QStringLiteral("cc"), QStringLiteral("clang")}, searchPathsOverride, useOverride);
  info.aarch64CcPath = probeTool(
      QString(), {QStringLiteral("aarch64-linux-gnu-gcc"), QStringLiteral("aarch64-unknown-linux-gnu-gcc")},
      searchPathsOverride, useOverride);
#if defined(__aarch64__) || defined(_M_ARM64)
  if (info.aarch64CcPath.isEmpty()) info.aarch64CcPath = info.ccPath;
#endif

  const QString cfgMpi = ds.mpiExecutable.trimmed();
  const QString mpirunOverride = (cfgMpi.endsWith(QStringLiteral("mpirun"))) ? cfgMpi : QString();
  const QString mpiexecOverride = (cfgMpi.endsWith(QStringLiteral("mpiexec"))) ? cfgMpi : QString();
  const QString srunOverride = (cfgMpi.endsWith(QStringLiteral("srun"))) ? cfgMpi : QString();

  info.mpirunPath = probeTool(mpirunOverride, {QStringLiteral("mpirun")}, searchPathsOverride, useOverride);
  info.mpiexecPath = probeTool(mpiexecOverride, {QStringLiteral("mpiexec")}, searchPathsOverride, useOverride);
  info.srunPath = probeTool(srunOverride, {QStringLiteral("srun")}, searchPathsOverride, useOverride);
  info.cmakePath = probeTool(QString(), {QStringLiteral("cmake")}, searchPathsOverride, useOverride);
  info.mesonPath = probeTool(QString(), {QStringLiteral("meson")}, searchPathsOverride, useOverride);
  info.ninjaPath = probeTool(QString(), {QStringLiteral("ninja"), QStringLiteral("ninja-build")}, searchPathsOverride, useOverride);
  info.makePath = probeTool(QString(), {QStringLiteral("make"), QStringLiteral("gmake")}, searchPathsOverride, useOverride);
  info.gdbPath = probeTool(ds.gdbPath, {QStringLiteral("gdb")}, searchPathsOverride, useOverride);
  info.lldbDapPath = probeTool(QString(), {QStringLiteral("lldb-dap"), QStringLiteral("lldb-vscode")}, searchPathsOverride, useOverride);
  info.sbatchPath = probeTool(sl.sbatchPath, {QStringLiteral("sbatch")}, searchPathsOverride, useOverride);
  return info;
}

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

  if (spec.mpiRanks < 1 || spec.mpiRanks > 4096) {
    if (errorOut) *errorOut = QStringLiteral("MPI rank count must be between 1 and 4096.");
    return false;
  }
  return true;
}

QList<ScaffoldedFilePreview> ProjectScaffolder::generatedFilePreview(const ProjectScaffoldSpec& spec) {
  QList<ScaffoldedFilePreview> files;
  const QString targetId = sanitizeTargetIdentifier(spec.projectName);
  const QString relBin = computeDefaultRelativeBinary(spec, targetId);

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
          files.append({QStringLiteral(".gitignore"), detail::buildGitIgnore(), false});
        }
      }
    }
  } else if (isCreationTemplate(spec.templateId)) {
    const QString srcRel = detail::primarySourceRelativePath(spec.templateId);
    files.append({srcRel, detail::buildStarterSource(spec.templateId, targetId), false});

    if (spec.buildSystem == BuildSystemKind::CMake) {
      files.append({QStringLiteral("CMakeLists.txt"), detail::buildCMakeLists(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Meson) {
      files.append({QStringLiteral("meson.build"), detail::buildMesonFile(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Make) {
      files.append({QStringLiteral("Makefile"), detail::buildMakefile(spec.templateId, targetId, srcRel), false});
    }

    if (spec.createGitIgnore) {
      files.append({QStringLiteral(".gitignore"), detail::buildGitIgnore(), false});
    }
  }

  if (spec.generateSlurmBatchScript) {
    const QString batchBin = relBin.isEmpty() ? QStringLiteral("./a.out") : relBin;
    files.append({QStringLiteral("job.sbatch"), detail::buildSlurmBatchScript(spec, batchBin), true});
  }

  const QString settingsPreview = QStringLiteral(
      "[project]\n"
      "projectName = \"%1\"\n"
      "targetBinary = \"%2\"\n"
      "mpiRanks = %3\n"
      "mpiArgs = \"%4\"\n")
                                      .arg(spec.projectName.trimmed(), relBin)
                                      .arg(std::clamp(spec.mpiRanks, 1, 4096))
                                      .arg(spec.mpiExtraFlags.trimmed());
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
  const QString relOrRawBin = computeDefaultRelativeBinary(spec, targetId);
  QString resolvedTargetBin;
  if (!relOrRawBin.isEmpty()) {
    resolvedTargetBin = QFileInfo(relOrRawBin).isRelative()
                            ? QDir(res.resolvedProjectRoot).filePath(relOrRawBin)
                            : QDir::cleanPath(relOrRawBin);
  }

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
  ps.mpiRanks = std::clamp(spec.mpiRanks, 1, 4096);
  ps.mpiArgs = spec.mpiExtraFlags.trimmed();
  cfg.saveProjectSettings(ps);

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
