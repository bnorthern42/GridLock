/**
 * @file ProjectScaffolder.cpp
 * @brief Implementation of HPC project template scaffolding and host toolchain probing.
 */

#include "ProjectScaffolder.hpp"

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

QString buildMpiCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <cstdio>\n"
             "#include <vector>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  MPI_Init(&argc, &argv);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  const double local_contribution = static_cast<double>(rank + 1) * 1.5;\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&local_contribution, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    std::printf(\"[%1] ranks=%d global_sum=%.2f\\n\", world_size, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiCSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <stdio.h>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  MPI_Init(&argc, &argv);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  double local_value = (double)(rank + 1);\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&local_value, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    printf(\"[%1] ranks=%d global_sum=%.2f\\n\", world_size, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiOpenMpCppSource(const QString& targetId) {
  return QStringLiteral(
             "#include <mpi.h>\n"
             "#include <omp.h>\n"
             "#include <cstdio>\n"
             "\n"
             "int main(int argc, char** argv) {\n"
             "  int provided = 0;\n"
             "  MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);\n"
             "\n"
             "  int rank = 0;\n"
             "  int world_size = 1;\n"
             "  MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"
             "  MPI_Comm_size(MPI_COMM_WORLD, &world_size);\n"
             "\n"
             "  double rank_sum = 0.0;\n"
             "  int team_threads = 1;\n"
             "#pragma omp parallel reduction(+ : rank_sum)\n"
             "  {\n"
             "    const int tid = omp_get_thread_num();\n"
             "#pragma omp single\n"
             "    team_threads = omp_get_num_threads();\n"
             "    rank_sum += static_cast<double>((rank + 1) * 10 + tid);\n"
             "  }\n"
             "\n"
             "  double global_sum = 0.0;\n"
             "  MPI_Allreduce(&rank_sum, &global_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
             "\n"
             "  if (rank == 0) {\n"
             "    std::printf(\"[%1] ranks=%d threads=%d global_sum=%.1f\\n\", world_size, team_threads, global_sum);\n"
             "  }\n"
             "\n"
             "  MPI_Finalize();\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildMpiFortranSource(const QString& targetId) {
  return QStringLiteral(
             "program %1\n"
             "  use iso_fortran_env, only: real64\n"
             "  use mpi\n"
             "  implicit none\n"
             "\n"
             "  integer :: ierr, rank, world_size\n"
             "  real(real64) :: local_val, global_sum\n"
             "\n"
             "  call MPI_Init(ierr)\n"
             "  call MPI_Comm_rank(MPI_COMM_WORLD, rank, ierr)\n"
             "  call MPI_Comm_size(MPI_COMM_WORLD, world_size, ierr)\n"
             "\n"
             "  local_val = real(rank + 1, real64)\n"
             "  global_sum = 0.0_real64\n"
             "  call MPI_Allreduce(local_val, global_sum, 1, MPI_DOUBLE_PRECISION, MPI_SUM, MPI_COMM_WORLD, ierr)\n"
             "\n"
             "  if (rank == 0) then\n"
             "    print '(A,I0,A,F8.2)', '[%1] ranks=', world_size, ' global_sum=', global_sum\n"
             "  end if\n"
             "\n"
             "  call MPI_Finalize(ierr)\n"
             "end program %1\n")
      .arg(targetId);
}

QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::MpiC) {
    return QStringLiteral(
               "cmake_minimum_required(VERSION 3.20)\n"
               "project(%1 LANGUAGES C)\n\n"
               "set(CMAKE_C_STANDARD 17)\n"
               "set(CMAKE_C_STANDARD_REQUIRED ON)\n"
               "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
               "find_package(MPI REQUIRED)\n\n"
               "add_executable(%1 %2)\n"
               "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
               "target_link_libraries(%1 PRIVATE MPI::MPI_C)\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiFortran) {
    return QStringLiteral(
               "cmake_minimum_required(VERSION 3.20)\n"
               "project(%1 LANGUAGES Fortran)\n\n"
               "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
               "find_package(MPI REQUIRED)\n\n"
               "add_executable(%1 %2)\n"
               "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
               "target_link_libraries(%1 PRIVATE MPI::MPI_Fortran)\n")
        .arg(targetId, srcRelPath);
  }
  const bool withOmp = (tmpl == ProjectTemplateId::MpiOpenMpCpp);
  return QStringLiteral(
             "cmake_minimum_required(VERSION 3.20)\n"
             "project(%1 LANGUAGES CXX)\n\n"
             "set(CMAKE_CXX_STANDARD 23)\n"
             "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
             "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n\n"
             "find_package(MPI REQUIRED)\n%3\n"
             "add_executable(%1 %2)\n"
             "target_compile_options(%1 PRIVATE -g -O0 -Wall -Wextra)\n"
             "target_link_libraries(%1 PRIVATE MPI::MPI_CXX%4)\n")
      .arg(targetId,
           srcRelPath,
           withOmp ? QStringLiteral("find_package(OpenMP REQUIRED)\n") : QString(),
           withOmp ? QStringLiteral(" OpenMP::OpenMP_CXX") : QString());
}

QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::MpiC) {
    return QStringLiteral(
               "project('%1', 'c',\n"
               "  default_options : ['c_std=c17', 'optimization=0', 'debug=true', 'warning_level=2'])\n\n"
               "mpi_dep = dependency('mpi', language : 'c')\n"
               "executable('%1', '%2', dependencies : [mpi_dep])\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiFortran) {
    return QStringLiteral(
               "project('%1', 'fortran',\n"
               "  default_options : ['optimization=0', 'debug=true', 'warning_level=2'])\n\n"
               "mpi_dep = dependency('mpi', language : 'fortran')\n"
               "executable('%1', '%2', dependencies : [mpi_dep])\n")
        .arg(targetId, srcRelPath);
  }
  const bool withOmp = (tmpl == ProjectTemplateId::MpiOpenMpCpp);
  return QStringLiteral(
             "project('%1', 'cpp',\n"
             "  default_options : ['cpp_std=c++23', 'optimization=0', 'debug=true', 'warning_level=2'])\n\n"
             "mpi_dep = dependency('mpi', language : 'cpp')\n%3"
             "executable('%1', '%2', dependencies : [%4])\n")
      .arg(targetId,
           srcRelPath,
           withOmp ? QStringLiteral("omp_dep = dependency('openmp')\n") : QString(),
           withOmp ? QStringLiteral("mpi_dep, omp_dep") : QStringLiteral("mpi_dep"));
}

QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::MpiC) {
    return QStringLiteral(
               "CC ?= mpicc\n"
               "CFLAGS ?= -std=c17 -g -O0 -Wall -Wextra\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(CC) $(CFLAGS) $< -o $@\n\n"
               "clean:\n"
               "\trm -rf build\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiFortran) {
    return QStringLiteral(
               "FC ?= mpifort\n"
               "FFLAGS ?= -g -O0 -Wall -Wextra\n"
               "TARGET := build/%1\n\n"
               "all: $(TARGET)\n\n"
               "$(TARGET): %2\n"
               "\t@mkdir -p build\n"
               "\t$(FC) $(FFLAGS) $< -o $@\n\n"
               "clean:\n"
               "\trm -rf build *.mod\n\n"
               ".PHONY: all clean\n")
        .arg(targetId, srcRelPath);
  }
  const bool withOmp = (tmpl == ProjectTemplateId::MpiOpenMpCpp);
  return QStringLiteral(
             "CXX ?= mpicxx\n"
             "CXXFLAGS ?= -std=c++23%3 -g -O0 -Wall -Wextra\n"
             "TARGET := build/%1\n\n"
             "all: $(TARGET)\n\n"
             "$(TARGET): %2\n"
             "\t@mkdir -p build\n"
             "\t$(CXX) $(CXXFLAGS) $< -o $@\n\n"
             "clean:\n"
             "\trm -rf build\n\n"
             ".PHONY: all clean\n")
      .arg(targetId, srcRelPath, withOmp ? QStringLiteral(" -fopenmp") : QString());
}

QString buildGitIgnore() {
  return QStringLiteral(
      "build/\n"
      "builddir/\n"
      "build_*/\n"
      "compile_commands.json\n"
      "*.o\n"
      "*.mod\n"
      "gridlock_*.log\n"
      ".gridlock/sessions/\n");
}

QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget) {
  const SlurmSettings sl = ConfigManager::instance().slurmSettings();
  const QString jobName = ProjectScaffolder::sanitizeTargetIdentifier(spec.projectName);
  const int ranks = std::max(1, spec.mpiRanks);
  const QString partition = sl.partition.trimmed().isEmpty() ? QStringLiteral("batch") : sl.partition.trimmed();
  const QString wallTime = sl.wallTime.trimmed().isEmpty() ? QStringLiteral("00:30:00") : sl.wallTime.trimmed();
  const QString argsSuffix = spec.targetArguments.trimmed().isEmpty()
                                 ? QString()
                                 : (QLatin1Char(' ') + spec.targetArguments.trimmed());
  return QStringLiteral(
             "#!/bin/bash\n"
             "#SBATCH --job-name=%1\n"
             "#SBATCH --partition=%2\n"
             "#SBATCH --ntasks=%3\n"
             "#SBATCH --time=%4\n"
             "#SBATCH --output=gridlock_%j.log\n\n"
             "srun -n %3 %5%6\n")
      .arg(jobName, partition, QString::number(ranks), wallTime, relOrAbsTarget, argsSuffix);
}

QString computeDefaultRelativeBinary(const ProjectScaffoldSpec& spec, const QString& targetId) {
  if (!spec.targetBinaryPath.trimmed().isEmpty()) return spec.targetBinaryPath.trimmed();
  if (!ProjectScaffolder::isCreationTemplate(spec.templateId)) return QString();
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

QString primarySourceRelativePath(ProjectTemplateId tmpl) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiOpenMpCpp:
      return QStringLiteral("src/main.cpp");
    case ProjectTemplateId::MpiC:
      return QStringLiteral("src/main.c");
    case ProjectTemplateId::MpiFortran:
      return QStringLiteral("src/main.f90");
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return QString();
  }
  return QString();
}

int starterBreakpointLine(ProjectTemplateId tmpl) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp:
      return 14;
    case ProjectTemplateId::MpiC:
      return 13;
    case ProjectTemplateId::MpiOpenMpCpp:
      return 24;
    case ProjectTemplateId::MpiFortran:
      return 15;
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return 0;
  }
  return 0;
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
  }
  if (ProjectScaffolder::isCreationTemplate(id)) {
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
  if (mpirunPath.isEmpty() && mpiexecPath.isEmpty() && srunPath.isEmpty()) {
    missing << QStringLiteral("mpirun/mpiexec");
  }
  if (gdbPath.isEmpty() && lldbDapPath.isEmpty()) {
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
  for (QChar ch : rawName.trimmed()) {
    if (ch.isLetterOrNumber()) {
      out.append(ch.toLower());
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
  for (QChar c : name) {
    if (c.unicode() < 0x20U) {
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

  if (isCreationTemplate(spec.templateId)) {
    const QString srcRel = primarySourceRelativePath(spec.templateId);
    QString srcBody;
    switch (spec.templateId) {
      case ProjectTemplateId::MpiCpp: srcBody = buildMpiCppSource(targetId); break;
      case ProjectTemplateId::MpiC: srcBody = buildMpiCSource(targetId); break;
      case ProjectTemplateId::MpiOpenMpCpp: srcBody = buildMpiOpenMpCppSource(targetId); break;
      case ProjectTemplateId::MpiFortran: srcBody = buildMpiFortranSource(targetId); break;
      case ProjectTemplateId::ImportExisting:
      case ProjectTemplateId::ExistingBinarySlurm:
        break;
    }
    files.append({srcRel, srcBody, false});

    if (spec.buildSystem == BuildSystemKind::CMake) {
      files.append({QStringLiteral("CMakeLists.txt"), buildCMakeLists(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Meson) {
      files.append({QStringLiteral("meson.build"), buildMesonFile(spec.templateId, targetId, srcRel), false});
    } else if (spec.buildSystem == BuildSystemKind::Make) {
      files.append({QStringLiteral("Makefile"), buildMakefile(spec.templateId, targetId, srcRel), false});
    }

    if (spec.createGitIgnore) {
      files.append({QStringLiteral(".gitignore"), buildGitIgnore(), false});
    }
  }

  if (spec.generateSlurmBatchScript) {
    const QString batchBin = relBin.isEmpty() ? QStringLiteral("./a.out") : relBin;
    files.append({QStringLiteral("job.sbatch"), buildSlurmBatchScript(spec, batchBin), true});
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
    const QString absPath = QDir(res.resolvedProjectRoot).filePath(item.relativePath);
    if (QFileInfo::exists(absPath) && spec.allowNonEmptyDir) continue;
    const QString parentDir = QFileInfo(absPath).absolutePath();
    if (!QDir().mkpath(parentDir)) {
      res.errorMessage = QStringLiteral("Failed to create parent directory: %1").arg(parentDir);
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

  if (isCreationTemplate(spec.templateId)) {
    res.primarySourcePath = QDir(res.resolvedProjectRoot).filePath(primarySourceRelativePath(spec.templateId));
    res.suggestedBreakpointLine = starterBreakpointLine(spec.templateId);
  } else if (spec.templateId == ProjectTemplateId::ImportExisting) {
    res.primarySourcePath = discoverImportedPrimarySource(res.resolvedProjectRoot);
  }

  res.success = true;
  return res;
}

}  // namespace gridlock::core
