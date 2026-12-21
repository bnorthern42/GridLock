/// @file ProjectScaffolder.hpp
/// @brief Core HPC project template generator, validator, and host toolchain detector.

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Supported project creation and import templates.
enum class ProjectTemplateId {
  /// @brief MPI C++23 starter project (`src/main.cpp`).
  MpiCpp,
  /// @brief MPI C17 starter project (`src/main.c`).
  MpiC,
  /// @brief Hybrid MPI + OpenMP C++23 starter (`src/main.cpp`).
  MpiOpenMpCpp,
  /// @brief Fortran 2008 MPI starter (`src/main.f90`).
  MpiFortran,
  /// @brief x86-64 GNU Assembly starter (`src/main.s`).
  AsmX86_64,
  /// @brief ARM64 / AArch64 GNU Assembly starter (`src/main.s`).
  AsmArm64,
  /// @brief User-defined global TOML or Lua template loaded from `<config-dir>/templates/`.
  Custom,
  /// @brief Import an existing C/C++/Fortran directory without overwriting sources.
  ImportExisting,
  /// @brief Configure an existing compiled ELF binary and optional Slurm batch script.
  ExistingBinarySlurm,
};

/// @brief Supported build system generators for scaffolded HPC projects.
enum class BuildSystemKind {
  /// @brief `CMakeLists.txt` exporting `compile_commands.json` with `-g -O0`.
  CMake,
  /// @brief `meson.build` configured with debug symbols and `-O0`.
  Meson,
  /// @brief Portable `Makefile` invoking MPI compiler wrappers with `-g -O0`.
  Make,
  /// @brief Direct single-source compilation without an external build manifest.
  SingleFile,
};

/// @brief Discovered host paths for compilers, MPI launchers, build tools, debuggers, and Slurm utilities.
struct HostToolchainInfo {
  /// @brief Resolved `mpicxx` executable path.
  QString mpicxxPath;
  /// @brief Resolved `mpicc` executable path.
  QString mpiccPath;
  /// @brief Resolved `mpifort` executable path.
  QString mpifortPath;
  /// @brief Resolved native C/assembler driver (`gcc`, `cc`, or `clang`).
  QString ccPath;
  /// @brief Resolved AArch64 C/assembler driver (`aarch64-linux-gnu-gcc` or native `ccPath` on ARM64).
  QString aarch64CcPath;
  /// @brief Resolved `mpirun` executable path.
  QString mpirunPath;
  /// @brief Resolved `mpiexec` executable path.
  QString mpiexecPath;
  /// @brief Resolved Slurm `srun` executable path.
  QString srunPath;
  /// @brief Resolved `cmake` executable path.
  QString cmakePath;
  /// @brief Resolved `meson` executable path.
  QString mesonPath;
  /// @brief Resolved `ninja` executable path.
  QString ninjaPath;
  /// @brief Resolved `make` executable path.
  QString makePath;
  /// @brief Resolved `gdb` executable path.
  QString gdbPath;
  /// @brief Resolved `lldb-dap` executable path.
  QString lldbDapPath;
  /// @brief Resolved Slurm `sbatch` executable path.
  QString sbatchPath;

  /// @brief Returns the preferred discovered MPI launcher executable name or path.
  /// @returns Preferred launcher path or command name.
  [[nodiscard]] QString preferredMpiLauncher() const;

  /// @brief Returns true when the language/MPI compiler wrapper required by `id` is available on the host.
  /// @param id Target project template identifier.
  /// @returns True if a compatible compiler wrapper was found.
  [[nodiscard]] bool hasCompilerForTemplate(ProjectTemplateId id) const;

  /// @brief Returns true when the build tool required by `kind` is available on the host.
  /// @param kind Selected build system generator kind.
  /// @returns True if the required build tool is present.
  [[nodiscard]] bool hasBuildTool(BuildSystemKind kind) const;

  /// @brief Lists human-readable names of missing host tools for `(id, buildSystem)`.
  /// @param id Target project template identifier.
  /// @param buildSystem Selected build system generator kind.
  /// @returns List of missing tool names.
  [[nodiscard]] QStringList missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const;
};

/// @brief Complete input specification for previewing or generating a GridLock workspace.
struct ProjectScaffoldSpec {
  /// @brief Selected starter or import template.
  ProjectTemplateId templateId = ProjectTemplateId::MpiCpp;
  /// @brief Build system manifest to generate for creation templates.
  BuildSystemKind buildSystem = BuildSystemKind::CMake;
  /// @brief Human-readable project name (sanitized into a build target identifier).
  QString projectName;
  /// @brief Target workspace root directory.
  QString projectRootDir;
  /// @brief Existing compiled binary path for `ExistingBinarySlurm` or custom targets.
  QString targetBinaryPath;
  /// @brief Default command-line arguments passed to the debugged binary.
  QString targetArguments;
  /// @brief Explicit MPI launcher binary override (empty uses `preferredMpiLauncher`).
  QString mpiLauncher;
  /// @brief MPI launcher family (`"auto"`, `"openmpi"`, `"mpich"`, `"slurm"`, etc.).
  QString mpiLauncherFamily = QStringLiteral("auto");
  /// @brief Additional launcher flags persisted in `.gridlock/workspace.toml`.
  QString mpiExtraFlags;
  /// @brief Default MPI rank count.
  int mpiRanks = 4;
  /// @brief Whether to generate a `.gitignore` file.
  bool createGitIgnore = true;
  /// @brief Whether to generate a starter Slurm `submit.sbatch` script.
  bool generateSlurmBatchScript = false;
  /// @brief Whether scaffolding may write into a non-empty destination directory.
  bool allowNonEmptyDir = false;
  /// @brief Custom template identifier when `templateId == ProjectTemplateId::Custom`.
  QString customTemplateId;
  /// @brief Optional override directory for custom template discovery (used by tests; empty uses global config dir).
  QString customTemplatesDirOverride;
};

/// @brief In-memory preview of a file to be written during project scaffolding.
struct ScaffoldedFilePreview {
  /// @brief Workspace-relative output path.
  QString relativePath;
  /// @brief UTF-8 file contents to write.
  QString content;
  /// @brief True when owner/group execute bits should be set on POSIX filesystems.
  bool executable = false;
};

/// @brief Outcome returned by `ProjectScaffolder::scaffoldProject()`.
struct ProjectScaffoldResult {
  /// @brief True when validation, file creation, and `.gridlock/` persistence succeeded.
  bool success = false;
  /// @brief Human-readable error diagnostic when `success` is false.
  QString errorMessage;
  /// @brief Canonical resolved workspace root directory.
  QString resolvedProjectRoot;
  /// @brief Primary starter source file path to open in the editor.
  QString primarySourcePath;
  /// @brief Configured target executable path written to workspace settings.
  QString configuredTargetBinaryPath;
  /// @brief List of files created on disk.
  QStringList createdFiles;
  /// @brief Suggested 1-based line number for an initial starter breakpoint.
  int suggestedBreakpointLine = 0;
};

/// @brief Stateless service for host HPC toolchain probing, template previewing, and atomic workspace scaffolding.
class ProjectScaffolder {
 public:
  /// @brief Converts `id` to a stable lowercase configuration key.
  [[nodiscard]] static QString templateKey(ProjectTemplateId id);

  /// @brief Parses a configuration key into `ProjectTemplateId` (defaults to `MpiCpp`).
  [[nodiscard]] static ProjectTemplateId templateFromKey(const QString& key);

  /// @brief Returns a concise UI title for `id`.
  [[nodiscard]] static QString templateDisplayName(ProjectTemplateId id);

  /// @brief Returns a one-sentence summary of `id`.
  [[nodiscard]] static QString templateDescription(ProjectTemplateId id);

  /// @brief Returns true when `id` generates new starter source files on disk.
  [[nodiscard]] static bool isCreationTemplate(ProjectTemplateId id);

  /// @brief Converts `kind` to a stable lowercase configuration key.
  [[nodiscard]] static QString buildSystemKey(BuildSystemKind kind);

  /// @brief Parses a configuration key into `BuildSystemKind` (defaults to `CMake`).
  [[nodiscard]] static BuildSystemKind buildSystemFromKey(const QString& key);

  /// @brief Returns a concise UI label for `kind`.
  [[nodiscard]] static QString buildSystemDisplayName(BuildSystemKind kind);

  /// @brief Sanitizes `rawName` into a valid C, Fortran, and build-target identifier.
  [[nodiscard]] static QString sanitizeTargetIdentifier(const QString& rawName);

  /// @brief Probes the host environment for MPI wrappers, build systems, debuggers, and Slurm utilities.
  /// @param searchPathsOverride Non-empty list restricts discovery to explicit directories for hermetic tests.
  /// @returns Discovered `HostToolchainInfo` record.
  [[nodiscard]] static HostToolchainInfo detectHostToolchain(const QStringList& searchPathsOverride = {});

  /// @brief Validates `spec` before creation, writing blocking reasons to `errorOut` and non-fatal advisories to `warningOut`.
  /// @param spec Scaffold input specification.
  /// @param errorOut Optional blocking validation error output.
  /// @param warningOut Optional non-fatal advisory output.
  /// @returns True if `spec` is valid for scaffolding.
  [[nodiscard]] static bool validateSpec(const ProjectScaffoldSpec& spec,
                                         QString* errorOut = nullptr,
                                         QString* warningOut = nullptr);

  /// @brief Synthesizes the exact files that `scaffoldProject()` would create without touching the filesystem.
  /// @param spec Scaffold input specification.
  /// @returns Ordered list of file previews.
  [[nodiscard]] static QList<ScaffoldedFilePreview> generatedFilePreview(const ProjectScaffoldSpec& spec);

  /// @brief Validates `spec`, creates directories and starter files atomically, and persists `.gridlock/` TOML workspace settings.
  /// @param spec Scaffold input specification.
  /// @returns Outcome containing created file paths and configured workspace metadata.
  [[nodiscard]] static ProjectScaffoldResult scaffoldProject(const ProjectScaffoldSpec& spec);
};

}  // namespace gridlock::core
