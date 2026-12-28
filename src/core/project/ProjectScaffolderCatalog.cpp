/**
 * @file ProjectScaffolderCatalog.cpp
 * @brief Host toolchain probing, template/build-system metadata, and compatibility matrix for `ProjectScaffolder`.
 */

#include "ProjectScaffolder.hpp"
#include "CustomProjectTemplateLoader.hpp"
#include "providers/BuildSystemRegistry.hpp"

#include "../managers/ConfigManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QStringList defaultHpcSearchPaths() {
  const QString envPath = qEnvironmentVariable("PATH");
  thread_local QString cachedEnvPath;
  thread_local QStringList cachedDirs;
  if (!cachedDirs.isEmpty() && cachedEnvPath == envPath) {
    return cachedDirs;
  }
  QStringList dirs = {
      QStringLiteral("/usr/lib64/openmpi/bin"),
      QStringLiteral("/usr/lib/openmpi/bin"),
      QStringLiteral("/usr/lib64/mpich/bin"),
      QStringLiteral("/usr/lib/mpich/bin"),
      QStringLiteral("/usr/local/bin"),
      QStringLiteral("/usr/bin"),
  };
  for (const QString& entry : envPath.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
    if (!dirs.contains(entry)) dirs.prepend(entry);
  }
  cachedEnvPath = envPath;
  cachedDirs = dirs;
  return cachedDirs;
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
    case ProjectTemplateId::MpiOpenMpC:
      return !mpiccPath.isEmpty();
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
      return !mpifortPath.isEmpty();
    case ProjectTemplateId::Cpp23:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::PthreadsCpp:
      return !cxxPath.isEmpty() || !mpicxxPath.isEmpty();
    case ProjectTemplateId::CApp:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::PthreadsC:
      return !ccPath.isEmpty() || !mpiccPath.isEmpty();
    case ProjectTemplateId::FortranFpm:
    case ProjectTemplateId::OpenMpFortran:
      return !fcPath.isEmpty() || !mpifortPath.isEmpty();
    case ProjectTemplateId::RustCargo:
      return !cargoPath.isEmpty();
    case ProjectTemplateId::OdinApp:
      return !odinPath.isEmpty();
    case ProjectTemplateId::ZigApp:
      return !zigPath.isEmpty();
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
    case BuildSystemKind::Bazel:
      return !bazelPath.isEmpty();
    case BuildSystemKind::Ninja:
      return !ninjaPath.isEmpty();
    case BuildSystemKind::Xmake:
      return !xmakePath.isEmpty();
    case BuildSystemKind::Fpm:
      return !fpmPath.isEmpty();
    case BuildSystemKind::Autotools:
      return !autoreconfPath.isEmpty() && !makePath.isEmpty();
    case BuildSystemKind::Make:
      return !makePath.isEmpty();
    case BuildSystemKind::Cargo:
      return !cargoPath.isEmpty();
    case BuildSystemKind::Odin:
      return !odinPath.isEmpty();
    case BuildSystemKind::Zig:
      return !zigPath.isEmpty();
    case BuildSystemKind::SingleFile:
    case BuildSystemKind::GenericScript:
      return true;
  }
  return true;
}

QStringList HostToolchainInfo::missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const {
  QStringList missing;
  if (id == ProjectTemplateId::MpiCpp || id == ProjectTemplateId::MpiOpenMpCpp) {
    if (mpicxxPath.isEmpty()) missing << QStringLiteral("mpicxx");
  } else if (id == ProjectTemplateId::MpiC || id == ProjectTemplateId::MpiOpenMpC) {
    if (mpiccPath.isEmpty()) missing << QStringLiteral("mpicc");
  } else if (id == ProjectTemplateId::MpiFortran || id == ProjectTemplateId::MpiOpenMpFortran) {
    if (mpifortPath.isEmpty()) missing << QStringLiteral("mpifort");
  } else if (id == ProjectTemplateId::Cpp23 || id == ProjectTemplateId::OpenMpCpp ||
             id == ProjectTemplateId::PthreadsCpp) {
    if (cxxPath.isEmpty() && mpicxxPath.isEmpty()) missing << QStringLiteral("g++/clang++");
  } else if (id == ProjectTemplateId::CApp || id == ProjectTemplateId::OpenMpC ||
             id == ProjectTemplateId::PthreadsC) {
    if (ccPath.isEmpty() && mpiccPath.isEmpty()) missing << QStringLiteral("gcc/clang");
  } else if (id == ProjectTemplateId::FortranFpm || id == ProjectTemplateId::OpenMpFortran) {
    if (fcPath.isEmpty() && mpifortPath.isEmpty()) missing << QStringLiteral("gfortran/ifx");
  } else if (id == ProjectTemplateId::RustCargo) {
    if (cargoPath.isEmpty()) missing << QStringLiteral("cargo");
  } else if (id == ProjectTemplateId::OdinApp) {
    if (odinPath.isEmpty()) missing << QStringLiteral("odin");
  } else if (id == ProjectTemplateId::ZigApp) {
    if (zigPath.isEmpty()) missing << QStringLiteral("zig");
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
    } else if (buildSystem == BuildSystemKind::Bazel) {
      if (bazelPath.isEmpty()) missing << QStringLiteral("bazel");
    } else if (buildSystem == BuildSystemKind::Ninja) {
      if (ninjaPath.isEmpty()) missing << QStringLiteral("ninja");
    } else if (buildSystem == BuildSystemKind::Xmake) {
      if (xmakePath.isEmpty()) missing << QStringLiteral("xmake");
    } else if (buildSystem == BuildSystemKind::Fpm) {
      if (fpmPath.isEmpty()) missing << QStringLiteral("fpm");
    } else if (buildSystem == BuildSystemKind::Autotools) {
      if (autoreconfPath.isEmpty()) missing << QStringLiteral("autoreconf");
      if (makePath.isEmpty()) missing << QStringLiteral("make");
    } else if (buildSystem == BuildSystemKind::Make) {
      if (makePath.isEmpty()) missing << QStringLiteral("make");
    } else if (buildSystem == BuildSystemKind::Cargo && !missing.contains(QStringLiteral("cargo"))) {
      if (cargoPath.isEmpty()) missing << QStringLiteral("cargo");
    } else if (buildSystem == BuildSystemKind::Odin && !missing.contains(QStringLiteral("odin"))) {
      if (odinPath.isEmpty()) missing << QStringLiteral("odin");
    } else if (buildSystem == BuildSystemKind::Zig && !missing.contains(QStringLiteral("zig"))) {
      if (zigPath.isEmpty()) missing << QStringLiteral("zig");
    }
  }
  if (ProjectScaffolder::templateUsesMpi(id) && mpirunPath.isEmpty() && mpiexecPath.isEmpty() && srunPath.isEmpty()) {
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
    case ProjectTemplateId::MpiOpenMpC: return QStringLiteral("mpi_openmp_c");
    case ProjectTemplateId::MpiFortran: return QStringLiteral("mpi_fortran");
    case ProjectTemplateId::MpiOpenMpFortran: return QStringLiteral("mpi_openmp_fortran");
    case ProjectTemplateId::OpenMpCpp: return QStringLiteral("openmp_cpp");
    case ProjectTemplateId::OpenMpC: return QStringLiteral("openmp_c");
    case ProjectTemplateId::OpenMpFortran: return QStringLiteral("openmp_fortran");
    case ProjectTemplateId::PthreadsCpp: return QStringLiteral("pthreads_cpp");
    case ProjectTemplateId::PthreadsC: return QStringLiteral("pthreads_c");
    case ProjectTemplateId::Cpp23: return QStringLiteral("cpp23");
    case ProjectTemplateId::CApp: return QStringLiteral("c_app");
    case ProjectTemplateId::FortranFpm: return QStringLiteral("fortran_fpm");
    case ProjectTemplateId::RustCargo: return QStringLiteral("rust_cargo");
    case ProjectTemplateId::OdinApp: return QStringLiteral("odin_app");
    case ProjectTemplateId::ZigApp: return QStringLiteral("zig_app");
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
  if (k == QStringLiteral("mpi_openmp_c")) return ProjectTemplateId::MpiOpenMpC;
  if (k == QStringLiteral("mpi_fortran")) return ProjectTemplateId::MpiFortran;
  if (k == QStringLiteral("mpi_openmp_fortran")) return ProjectTemplateId::MpiOpenMpFortran;
  if (k == QStringLiteral("openmp_cpp")) return ProjectTemplateId::OpenMpCpp;
  if (k == QStringLiteral("openmp_c")) return ProjectTemplateId::OpenMpC;
  if (k == QStringLiteral("openmp_fortran")) return ProjectTemplateId::OpenMpFortran;
  if (k == QStringLiteral("pthreads_cpp")) return ProjectTemplateId::PthreadsCpp;
  if (k == QStringLiteral("pthreads_c")) return ProjectTemplateId::PthreadsC;
  if (k == QStringLiteral("cpp23") || k == QStringLiteral("cpp")) return ProjectTemplateId::Cpp23;
  if (k == QStringLiteral("c_app") || k == QStringLiteral("c")) return ProjectTemplateId::CApp;
  if (k == QStringLiteral("fortran_fpm") || k == QStringLiteral("fpm")) return ProjectTemplateId::FortranFpm;
  if (k == QStringLiteral("rust_cargo") || k == QStringLiteral("rust")) return ProjectTemplateId::RustCargo;
  if (k == QStringLiteral("odin_app") || k == QStringLiteral("odin")) return ProjectTemplateId::OdinApp;
  if (k == QStringLiteral("zig_app") || k == QStringLiteral("zig")) return ProjectTemplateId::ZigApp;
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
    case ProjectTemplateId::MpiCpp: return QStringLiteral("MPI C++ Application");
    case ProjectTemplateId::MpiC: return QStringLiteral("MPI C Application");
    case ProjectTemplateId::MpiOpenMpCpp: return QStringLiteral("MPI + OpenMP Hybrid (C++)");
    case ProjectTemplateId::MpiOpenMpC: return QStringLiteral("MPI + OpenMP Hybrid (C)");
    case ProjectTemplateId::MpiFortran: return QStringLiteral("Fortran MPI Application");
    case ProjectTemplateId::MpiOpenMpFortran: return QStringLiteral("MPI + OpenMP Hybrid (Fortran)");
    case ProjectTemplateId::OpenMpCpp: return QStringLiteral("OpenMP C++ Application");
    case ProjectTemplateId::OpenMpC: return QStringLiteral("OpenMP C Application");
    case ProjectTemplateId::OpenMpFortran: return QStringLiteral("OpenMP Fortran Application");
    case ProjectTemplateId::PthreadsCpp: return QStringLiteral("Pthreads C++ Application");
    case ProjectTemplateId::PthreadsC: return QStringLiteral("Pthreads C Application");
    case ProjectTemplateId::Cpp23: return QStringLiteral("C++ Application");
    case ProjectTemplateId::CApp: return QStringLiteral("C Application");
    case ProjectTemplateId::FortranFpm: return QStringLiteral("Fortran Application (FPM)");
    case ProjectTemplateId::RustCargo: return QStringLiteral("Rust Application (Cargo)");
    case ProjectTemplateId::OdinApp: return QStringLiteral("Odin Application");
    case ProjectTemplateId::ZigApp: return QStringLiteral("Zig Application");
    case ProjectTemplateId::AsmX86_64: return QStringLiteral("x86-64 Assembly (GAS)");
    case ProjectTemplateId::AsmArm64: return QStringLiteral("ARM64 / AArch64 Assembly (GAS)");
    case ProjectTemplateId::Custom: return QStringLiteral("Custom Global Template");
    case ProjectTemplateId::ImportExisting: return QStringLiteral("Import Existing Source Tree");
    case ProjectTemplateId::ExistingBinarySlurm: return QStringLiteral("Existing Binary / Slurm Target");
  }
  return QStringLiteral("MPI C++ Application");
}

QString ProjectScaffolder::templateDescription(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
      return QStringLiteral("Scaffolds a C++ MPI collective starter with debug symbols (-g -O0).");
    case ProjectTemplateId::MpiC:
      return QStringLiteral("Scaffolds a C MPI starter program ready for multi-rank inspection.");
    case ProjectTemplateId::MpiOpenMpCpp:
      return QStringLiteral("Scaffolds an MPI_THREAD_FUNNELED + OpenMP parallel reduction starter in C++.");
    case ProjectTemplateId::MpiOpenMpC:
      return QStringLiteral("Scaffolds an MPI_THREAD_FUNNELED + OpenMP parallel reduction starter in C.");
    case ProjectTemplateId::MpiFortran:
      return QStringLiteral("Scaffolds a Fortran MPI starter program (.f90) with debug flags.");
    case ProjectTemplateId::MpiOpenMpFortran:
      return QStringLiteral("Scaffolds a Fortran hybrid MPI + OpenMP starter program (.f90) with debug flags.");
    case ProjectTemplateId::OpenMpCpp:
      return QStringLiteral("Scaffolds a multi-threaded C++ OpenMP parallel reduction starter with -fopenmp.");
    case ProjectTemplateId::OpenMpC:
      return QStringLiteral("Scaffolds a multi-threaded C OpenMP parallel reduction starter with -fopenmp.");
    case ProjectTemplateId::OpenMpFortran:
      return QStringLiteral("Scaffolds a multi-threaded Fortran OpenMP parallel loop starter with -fopenmp.");
    case ProjectTemplateId::PthreadsCpp:
      return QStringLiteral("Scaffolds a POSIX Threads (pthread_create/pthread_join) C++ starter with -pthread.");
    case ProjectTemplateId::PthreadsC:
      return QStringLiteral("Scaffolds a POSIX Threads (pthread_create/pthread_join) C starter with -pthread.");
    case ProjectTemplateId::Cpp23:
      return QStringLiteral("Scaffolds a standalone non-MPI C++ application (src/main.cpp) with debug symbols (-g -O0).");
    case ProjectTemplateId::CApp:
      return QStringLiteral("Scaffolds a standalone non-MPI C application (src/main.c) with debug symbols (-g -O0).");
    case ProjectTemplateId::FortranFpm:
      return QStringLiteral("Scaffolds a standalone Fortran application with module, executable (app/main.f90), and unit test.");
    case ProjectTemplateId::RustCargo:
      return QStringLiteral("Scaffolds a debug-ready Rust application (Cargo.toml, src/main.rs) with an example unit test.");
    case ProjectTemplateId::OdinApp:
      return QStringLiteral("Scaffolds a debug-ready Odin application (ols.json, src/main.odin).");
    case ProjectTemplateId::ZigApp:
      return QStringLiteral("Scaffolds a Zig application (build.zig, build.zig.zon, src/main.zig) with unit tests.");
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

bool ProjectScaffolder::templateUsesMpi(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::MpiOpenMpC:
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      return true;
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::OpenMpFortran:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::PthreadsC:
    case ProjectTemplateId::Cpp23:
    case ProjectTemplateId::CApp:
    case ProjectTemplateId::FortranFpm:
    case ProjectTemplateId::RustCargo:
    case ProjectTemplateId::OdinApp:
    case ProjectTemplateId::ZigApp:
    case ProjectTemplateId::AsmX86_64:
    case ProjectTemplateId::AsmArm64:
    case ProjectTemplateId::Custom:
      return false;
  }
  return false;
}

QList<BuildSystemKind> ProjectScaffolder::supportedBuildSystemsForTemplate(ProjectTemplateId id) {
  QList<BuildSystemKind> candidates;
  switch (id) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::MpiOpenMpC:
      candidates = {BuildSystemKind::CMake, BuildSystemKind::Meson, BuildSystemKind::Bazel,
                    BuildSystemKind::Ninja, BuildSystemKind::Xmake, BuildSystemKind::Autotools,
                    BuildSystemKind::Make, BuildSystemKind::SingleFile, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::OpenMpFortran:
      candidates = {BuildSystemKind::CMake, BuildSystemKind::Meson, BuildSystemKind::Ninja,
                    BuildSystemKind::Autotools, BuildSystemKind::Make, BuildSystemKind::SingleFile,
                    BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::Cpp23:
    case ProjectTemplateId::CApp:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::PthreadsC:
      candidates = {BuildSystemKind::CMake, BuildSystemKind::Meson, BuildSystemKind::Bazel,
                    BuildSystemKind::Ninja, BuildSystemKind::Xmake, BuildSystemKind::Autotools,
                    BuildSystemKind::Make, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::FortranFpm:
      candidates = {BuildSystemKind::Fpm, BuildSystemKind::CMake, BuildSystemKind::Meson,
                    BuildSystemKind::Bazel, BuildSystemKind::Ninja, BuildSystemKind::Autotools,
                    BuildSystemKind::Make, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::RustCargo:
      candidates = {BuildSystemKind::Cargo, BuildSystemKind::Bazel, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::OdinApp:
      candidates = {BuildSystemKind::Odin, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::ZigApp:
      candidates = {BuildSystemKind::Zig, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::AsmX86_64:
    case ProjectTemplateId::AsmArm64:
      candidates = {BuildSystemKind::Make, BuildSystemKind::CMake, BuildSystemKind::Meson,
                    BuildSystemKind::Ninja, BuildSystemKind::GenericScript};
      break;
    case ProjectTemplateId::Custom:
    case ProjectTemplateId::ImportExisting:
    case ProjectTemplateId::ExistingBinarySlurm:
      candidates = {BuildSystemKind::CMake, BuildSystemKind::Meson, BuildSystemKind::Make,
                    BuildSystemKind::SingleFile};
      break;
  }

  const auto& reg = BuildSystemRegistry::instance();
  QList<BuildSystemKind> active;
  active.reserve(candidates.size());
  for (const BuildSystemKind kind : candidates) {
    if (reg.providerById(buildSystemProviderId(kind)) != nullptr) {
      active.append(kind);
    }
  }
  return active.isEmpty() ? candidates : active;
}

BuildSystemKind ProjectScaffolder::defaultBuildSystemForTemplate(ProjectTemplateId id) {
  const auto supported = supportedBuildSystemsForTemplate(id);
  return supported.isEmpty() ? BuildSystemKind::CMake : supported.first();
}

QStringList ProjectScaffolder::supportedLanguageStandardsForTemplate(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::Cpp23:
      return {QStringLiteral("c++23"), QStringLiteral("c++20"), QStringLiteral("c++17"),
              QStringLiteral("c++14"), QStringLiteral("c++11")};
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpC:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::PthreadsC:
    case ProjectTemplateId::CApp:
      return {QStringLiteral("c23"), QStringLiteral("c17"), QStringLiteral("c11"), QStringLiteral("c99")};
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::OpenMpFortran:
    case ProjectTemplateId::FortranFpm:
      return {QStringLiteral("f2018"), QStringLiteral("f2008"), QStringLiteral("f2003"), QStringLiteral("f95")};
    default:
      return {};
  }
}

QString ProjectScaffolder::defaultLanguageStandardForTemplate(ProjectTemplateId id) {
  switch (id) {
    case ProjectTemplateId::MpiCpp:
    case ProjectTemplateId::MpiOpenMpCpp:
    case ProjectTemplateId::OpenMpCpp:
    case ProjectTemplateId::PthreadsCpp:
    case ProjectTemplateId::Cpp23:
      return QStringLiteral("c++23");
    case ProjectTemplateId::MpiC:
    case ProjectTemplateId::MpiOpenMpC:
    case ProjectTemplateId::OpenMpC:
    case ProjectTemplateId::PthreadsC:
    case ProjectTemplateId::CApp:
      return QStringLiteral("c17");
    case ProjectTemplateId::MpiFortran:
    case ProjectTemplateId::MpiOpenMpFortran:
    case ProjectTemplateId::OpenMpFortran:
    case ProjectTemplateId::FortranFpm:
      return QStringLiteral("f2008");
    default:
      return {};
  }
}

QString ProjectScaffolder::languageStandardDisplayName(const QString& stdKey) {
  const QString k = stdKey.trimmed().toLower();
  if (k.startsWith(QLatin1String("c++"))) return QStringLiteral("C++") + k.mid(3);
  if (k.startsWith(QLatin1Char('c')) && k.size() > 1) return QStringLiteral("C") + k.mid(1);
  if (k == QLatin1String("f2018")) return QStringLiteral("Fortran 2018");
  if (k == QLatin1String("f2008")) return QStringLiteral("Fortran 2008");
  if (k == QLatin1String("f2003")) return QStringLiteral("Fortran 2003");
  if (k == QLatin1String("f95")) return QStringLiteral("Fortran 95");
  return stdKey;
}

QString ProjectScaffolder::buildSystemProviderId(BuildSystemKind kind) {
  switch (kind) {
    case BuildSystemKind::CMake: return QStringLiteral("cmake");
    case BuildSystemKind::Meson: return QStringLiteral("meson");
    case BuildSystemKind::Bazel: return QStringLiteral("bazel");
    case BuildSystemKind::Ninja: return QStringLiteral("ninja");
    case BuildSystemKind::Xmake: return QStringLiteral("xmake");
    case BuildSystemKind::Fpm: return QStringLiteral("fpm");
    case BuildSystemKind::Autotools: return QStringLiteral("autotools");
    case BuildSystemKind::Make: return QStringLiteral("make");
    case BuildSystemKind::SingleFile: return QStringLiteral("single_file_mpi");
    case BuildSystemKind::Cargo: return QStringLiteral("cargo");
    case BuildSystemKind::Odin: return QStringLiteral("odin");
    case BuildSystemKind::Zig: return QStringLiteral("zig");
    case BuildSystemKind::GenericScript: return QStringLiteral("generic_script");
  }
  return QStringLiteral("cmake");
}

QString ProjectScaffolder::buildSystemKey(BuildSystemKind kind) {
  switch (kind) {
    case BuildSystemKind::CMake: return QStringLiteral("cmake");
    case BuildSystemKind::Meson: return QStringLiteral("meson");
    case BuildSystemKind::Bazel: return QStringLiteral("bazel");
    case BuildSystemKind::Ninja: return QStringLiteral("ninja");
    case BuildSystemKind::Xmake: return QStringLiteral("xmake");
    case BuildSystemKind::Fpm: return QStringLiteral("fpm");
    case BuildSystemKind::Autotools: return QStringLiteral("autotools");
    case BuildSystemKind::Make: return QStringLiteral("make");
    case BuildSystemKind::SingleFile: return QStringLiteral("single_file");
    case BuildSystemKind::Cargo: return QStringLiteral("cargo");
    case BuildSystemKind::Odin: return QStringLiteral("odin");
    case BuildSystemKind::Zig: return QStringLiteral("zig");
    case BuildSystemKind::GenericScript: return QStringLiteral("generic_script");
  }
  return QStringLiteral("cmake");
}

BuildSystemKind ProjectScaffolder::buildSystemFromKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  if (k == QStringLiteral("meson")) return BuildSystemKind::Meson;
  if (k == QStringLiteral("bazel")) return BuildSystemKind::Bazel;
  if (k == QStringLiteral("ninja")) return BuildSystemKind::Ninja;
  if (k == QStringLiteral("xmake")) return BuildSystemKind::Xmake;
  if (k == QStringLiteral("fpm")) return BuildSystemKind::Fpm;
  if (k == QStringLiteral("autotools")) return BuildSystemKind::Autotools;
  if (k == QStringLiteral("make") || k == QStringLiteral("makefile")) return BuildSystemKind::Make;
  if (k == QStringLiteral("single_file") || k == QStringLiteral("singlefile") ||
      k == QStringLiteral("single_file_mpi")) {
    return BuildSystemKind::SingleFile;
  }
  if (k == QStringLiteral("cargo")) return BuildSystemKind::Cargo;
  if (k == QStringLiteral("odin")) return BuildSystemKind::Odin;
  if (k == QStringLiteral("zig")) return BuildSystemKind::Zig;
  if (k == QStringLiteral("generic_script") || k == QStringLiteral("generic")) {
    return BuildSystemKind::GenericScript;
  }
  return BuildSystemKind::CMake;
}

QString ProjectScaffolder::buildSystemDisplayName(BuildSystemKind kind) {
  switch (kind) {
    case BuildSystemKind::Make: return QStringLiteral("Makefile");
    case BuildSystemKind::SingleFile: return QStringLiteral("Single-File Compiler");
    case BuildSystemKind::Fpm: return QStringLiteral("FPM (Fortran Package Manager)");
    case BuildSystemKind::GenericScript: return QStringLiteral("Generic Script (.gridlock/workspace.toml)");
    default: break;
  }
  if (auto provider = BuildSystemRegistry::instance().providerById(buildSystemProviderId(kind))) {
    const QString name = provider->displayName().trimmed();
    if (!name.isEmpty()) return name;
  }
  switch (kind) {
    case BuildSystemKind::CMake: return QStringLiteral("CMake");
    case BuildSystemKind::Meson: return QStringLiteral("Meson");
    case BuildSystemKind::Bazel: return QStringLiteral("Bazel");
    case BuildSystemKind::Ninja: return QStringLiteral("Ninja");
    case BuildSystemKind::Xmake: return QStringLiteral("Xmake");
    case BuildSystemKind::Autotools: return QStringLiteral("GNU Autotools");
    case BuildSystemKind::Cargo: return QStringLiteral("Cargo");
    case BuildSystemKind::Odin: return QStringLiteral("Odin");
    case BuildSystemKind::Zig: return QStringLiteral("Zig");
    default: return QStringLiteral("CMake");
  }
}

QString ProjectScaffolder::defaultRelativeBinaryPath(const ProjectScaffoldSpec& spec, const QString& targetId) {
  if (!spec.targetBinaryPath.trimmed().isEmpty()) return spec.targetBinaryPath.trimmed();
  if (!isCreationTemplate(spec.templateId)) return QString();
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
    case BuildSystemKind::Ninja:
    case BuildSystemKind::Xmake:
    case BuildSystemKind::Fpm:
    case BuildSystemKind::Autotools:
    case BuildSystemKind::GenericScript:
      return QStringLiteral("build/") + targetId;
    case BuildSystemKind::Meson:
      return QStringLiteral("builddir/") + targetId;
    case BuildSystemKind::Bazel:
      return QStringLiteral("bazel-bin/") + targetId;
    case BuildSystemKind::SingleFile:
      return QStringLiteral("src/") + targetId;
    case BuildSystemKind::Cargo:
      return QStringLiteral("target/debug/") + targetId;
    case BuildSystemKind::Odin:
      return targetId;
    case BuildSystemKind::Zig:
      return QStringLiteral("zig-out/bin/") + targetId;
  }
  return QStringLiteral("build/") + targetId;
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
  info.cxxPath = probeTool(QString(), {QStringLiteral("g++"), QStringLiteral("c++"), QStringLiteral("clang++")}, searchPathsOverride, useOverride);
  info.ccPath = probeTool(QString(), {QStringLiteral("gcc"), QStringLiteral("cc"), QStringLiteral("clang")}, searchPathsOverride, useOverride);
  info.fcPath = probeTool(QString(), {QStringLiteral("gfortran"), QStringLiteral("ifx"), QStringLiteral("flang"), QStringLiteral("nvfortran")}, searchPathsOverride, useOverride);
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
  info.bazelPath = probeTool(QString(), {QStringLiteral("bazel"), QStringLiteral("bazelisk")}, searchPathsOverride, useOverride);
  info.ninjaPath = probeTool(QString(), {QStringLiteral("ninja"), QStringLiteral("ninja-build")}, searchPathsOverride, useOverride);
  info.xmakePath = probeTool(QString(), {QStringLiteral("xmake")}, searchPathsOverride, useOverride);
  info.fpmPath = probeTool(QString(), {QStringLiteral("fpm")}, searchPathsOverride, useOverride);
  info.autoreconfPath = probeTool(QString(), {QStringLiteral("autoreconf")}, searchPathsOverride, useOverride);
  info.makePath = probeTool(QString(), {QStringLiteral("make"), QStringLiteral("gmake")}, searchPathsOverride, useOverride);
  info.cargoPath = probeTool(QString(), {QStringLiteral("cargo")}, searchPathsOverride, useOverride);
  info.odinPath = probeTool(QString(), {QStringLiteral("odin")}, searchPathsOverride, useOverride);
  info.zigPath = probeTool(QString(), {QStringLiteral("zig")}, searchPathsOverride, useOverride);
  info.spackPath = probeTool(QString(), {QStringLiteral("spack")}, searchPathsOverride, useOverride);
  info.gdbPath = probeTool(ds.gdbPath, {QStringLiteral("gdb")}, searchPathsOverride, useOverride);
  info.lldbDapPath = probeTool(QString(), {QStringLiteral("lldb-dap"), QStringLiteral("lldb-vscode")}, searchPathsOverride, useOverride);
  info.sbatchPath = probeTool(sl.sbatchPath, {QStringLiteral("sbatch")}, searchPathsOverride, useOverride);
  return info;
}

}  // namespace gridlock::core
