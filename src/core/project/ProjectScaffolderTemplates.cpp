/**
 * @file ProjectScaffolderTemplates.cpp
 * @brief Starter source-code, CMake/Meson/Makefile, .gitignore, and Slurm batch builders.
 */

#include "ProjectScaffolderTemplates.hpp"

#include "../managers/ConfigManager.hpp"

#include <algorithm>

namespace gridlock::core::detail {

namespace {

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

}  // namespace

QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId) {
  switch (tmpl) {
    case ProjectTemplateId::MpiCpp: return buildMpiCppSource(targetId);
    case ProjectTemplateId::MpiC: return buildMpiCSource(targetId);
    case ProjectTemplateId::MpiOpenMpCpp: return buildMpiOpenMpCppSource(targetId);
    case ProjectTemplateId::MpiFortran: return buildMpiFortranSource(targetId);
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return QString();
  }
  return QString();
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
  const int ranks = (std::max)(1, spec.mpiRanks);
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
    case ProjectTemplateId::MpiCpp: return 14;
    case ProjectTemplateId::MpiC: return 13;
    case ProjectTemplateId::MpiOpenMpCpp: return 24;
    case ProjectTemplateId::MpiFortran: return 15;
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return 0;
  }
  return 0;
}

}  // namespace gridlock::core::detail
