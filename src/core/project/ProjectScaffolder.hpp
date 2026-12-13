// Core HPC project template generator, validator, and host toolchain detector.
//
// Provides pure C++23 / QtCore project scaffolding across MPI C++23, MPI C17,
// hybrid MPI + OpenMP, Fortran MPI, existing source imports, and pre-built
// ELF / Slurm batch targets, alongside host compiler, launcher, and build-tool
// probing.

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core {

// Supported project creation and import templates.
enum class ProjectTemplateId {
  // MPI C++23 starter project (`src/main.cpp`).
  MpiCpp,
  // MPI C17 starter project (`src/main.c`).
  MpiC,
  // Hybrid MPI + OpenMP C++23 starter (`src/main.cpp`).
  MpiOpenMpCpp,
  // Fortran 2008 MPI starter (`src/main.f90`).
  MpiFortran,
  // Import an existing C/C++/Fortran directory without overwriting sources.
  ImportExisting,
  // Configure an existing compiled ELF binary and optional Slurm batch script.
  ExistingBinarySlurm,
};

// Supported build system generators for scaffolded HPC projects.
enum class BuildSystemKind {
  // `CMakeLists.txt` exporting `compile_commands.json` with `-g -O0`.
  CMake,
  // `meson.build` configured with debug symbols and `-O0`.
  Meson,
  // Portable `Makefile` invoking MPI compiler wrappers with `-g -O0`.
  Make,
  // Direct single-source compilation without an external build manifest.
  SingleFile,
};

// Discovered host paths for compilers, MPI launchers, build tools, debuggers,
// and Slurm utilities.
struct HostToolchainInfo {
  // Resolved `mpicxx` executable path.
  QString mpicxxPath;
  // Resolved `mpicc` executable path.
  QString mpiccPath;
  // Resolved `mpifort` executable path.
  QString mpifortPath;
  // Resolved `mpirun` executable path.
  QString mpirunPath;
  // Resolved `mpiexec` executable path.
  QString mpiexecPath;
  // Resolved Slurm `srun` executable path.
  QString srunPath;
  // Resolved `cmake` executable path.
  QString cmakePath;
  // Resolved `meson` executable path.
  QString mesonPath;
  // Resolved `ninja` executable path.
  QString ninjaPath;
  // Resolved `make` executable path.
  QString makePath;
  // Resolved `gdb` executable path.
  QString gdbPath;
  // Resolved `lldb-dap` executable path.
  QString lldbDapPath;
  // Resolved Slurm `sbatch` executable path.
  QString sbatchPath;

  // Returns the preferred discovered MPI launcher executable name or path.
  [[nodiscard]] QString preferredMpiLauncher() const;

  // Returns true when the language/MPI compiler wrapper required by `id` is
  // available on the host.
  [[nodiscard]] bool hasCompilerForTemplate(ProjectTemplateId id) const;

  // Returns true when the build tool required by `kind` is available on the
  // host.
  [[nodiscard]] bool hasBuildTool(BuildSystemKind kind) const;

  // Lists human-readable names of missing host tools for `(id, buildSystem)`.
  [[nodiscard]] QStringList missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const;
};

// Complete input specification for previewing or generating a GridLock
// workspace.
struct ProjectScaffoldSpec {
  // Selected starter or import template.
  ProjectTemplateId templateId = ProjectTemplateId::MpiCpp;
  // Build system manifest to generate for creation templates.
  BuildSystemKind buildSystem = BuildSystemKind::CMake;
  // Human-readable project name (sanitized into a build target identifier).
  QString projectName;
  // Target workspace root directory.
  QString projectRootDir;
  // Existing compiled binary path for `ExistingBinarySlurm` or custom targets.
  QString targetBinaryPath;
  // Default command-line arguments passed to the debugged binary.
  QString targetArguments;
  // Explicit MPI launcher binary override (empty uses `preferredMpiLauncher`).
  QString mpiLauncher;
  // MPI launcher family (`"auto"`, `"openmpi"`, `"mpich"`, `"slurm"`, etc.).
  QString mpiLauncherFamily = QStringLiteral("auto");
  // Additional launcher flags persisted in `.gridlock/workspace.toml`.
  QString mpiExtraFlags;
  // Default MPI rank count.
  int mpiRanks = 4;
  // Whether to generate a `.gitignore` file.
  bool createGitIgnore = true;
  // Whether to generate a starter Slurm `submit.sbatch` script.
  bool generateSlurmBatchScript = false;
  // Whether scaffolding may write into a non-empty destination directory.
  bool allowNonEmptyDir = false;
};

// In-memory preview of a file to be written during project scaffolding.
struct ScaffoldedFilePreview {
  // Workspace-relative output path.
  QString relativePath;
  // UTF-8 file contents to write.
  QString content;
  // True when owner/group execute bits should be set on POSIX filesystems.
  bool executable = false;
};

// Outcome returned by `ProjectScaffolder::scaffoldProject()`.
struct ProjectScaffoldResult {
  // True when validation, file creation, and `.gridlock/` persistence succeeded.
  bool success = false;
  // Human-readable error diagnostic when `success` is false.
  QString errorMessage;
  // Canonical resolved workspace root directory.
  QString resolvedProjectRoot;
  // Primary starter source file path to open in the editor.
  QString primarySourcePath;
  // Configured target executable path written to workspace settings.
  QString configuredTargetBinaryPath;
  // List of files created on disk.
  QStringList createdFiles;
  // Suggested 1-based line number for an initial starter breakpoint.
  int suggestedBreakpointLine = 0;
};

// Stateless service for host HPC toolchain probing, template previewing, and
// atomic workspace scaffolding.
class ProjectScaffolder {
 public:
  // Converts `id` to a stable lowercase configuration key.
  [[nodiscard]] static QString templateKey(ProjectTemplateId id);

  // Parses a configuration key into `ProjectTemplateId` (defaults to `MpiCpp`).
  [[nodiscard]] static ProjectTemplateId templateFromKey(const QString& key);

  // Returns a concise UI title for `id`.
  [[nodiscard]] static QString templateDisplayName(ProjectTemplateId id);

  // Returns a one-sentence summary of `id`.
  [[nodiscard]] static QString templateDescription(ProjectTemplateId id);

  // Returns true when `id` generates new starter source files on disk.
  [[nodiscard]] static bool isCreationTemplate(ProjectTemplateId id);

  // Converts `kind` to a stable lowercase configuration key.
  [[nodiscard]] static QString buildSystemKey(BuildSystemKind kind);

  // Parses a configuration key into `BuildSystemKind` (defaults to `CMake`).
  [[nodiscard]] static BuildSystemKind buildSystemFromKey(const QString& key);

  // Returns a concise UI label for `kind`.
  [[nodiscard]] static QString buildSystemDisplayName(BuildSystemKind kind);

  // Sanitizes `rawName` into a valid C, Fortran, and build-target identifier.
  [[nodiscard]] static QString sanitizeTargetIdentifier(const QString& rawName);

  // Probes the host environment for MPI wrappers, build systems, debuggers, and
  // Slurm utilities; non-empty `searchPathsOverride` restricts discovery to
  // explicit directories for hermetic tests.
  [[nodiscard]] static HostToolchainInfo detectHostToolchain(const QStringList& searchPathsOverride = {});

  // Validates `spec` before creation, writing blocking reasons to `errorOut`
  // and non-fatal advisories to `warningOut` when non-null.
  [[nodiscard]] static bool validateSpec(const ProjectScaffoldSpec& spec,
                                         QString* errorOut = nullptr,
                                         QString* warningOut = nullptr);

  // Synthesizes the exact files that `scaffoldProject()` would create without
  // touching the filesystem.
  [[nodiscard]] static QList<ScaffoldedFilePreview> generatedFilePreview(const ProjectScaffoldSpec& spec);

  // Validates `spec`, creates directories and starter files atomically, and
  // persists `.gridlock/` TOML workspace settings.
  [[nodiscard]] static ProjectScaffoldResult scaffoldProject(const ProjectScaffoldSpec& spec);
};

}  // namespace gridlock::core
