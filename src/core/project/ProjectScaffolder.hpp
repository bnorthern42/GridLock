/**
 * @file ProjectScaffolder.hpp
 * @brief Core HPC project template generator, validator, and host toolchain detector.
 *
 * Provides pure C++23 / QtCore project scaffolding across MPI C++23, MPI C17,
 * hybrid MPI + OpenMP, Fortran MPI, existing source imports, and pre-built ELF /
 * Slurm batch targets, alongside host compiler/launcher/build-tool probing.
 */

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/**
 * @enum ProjectTemplateId
 * @brief Supported project creation and import templates.
 */
enum class ProjectTemplateId {
  MpiCpp,               ///< MPI C++23 starter project (`src/main.cpp`).
  MpiC,                 ///< MPI C17 starter project (`src/main.c`).
  MpiOpenMpCpp,         ///< Hybrid MPI + OpenMP C++23 starter (`src/main.cpp`).
  MpiFortran,           ///< Fortran 2008 MPI starter (`src/main.f90`).
  ImportExisting,       ///< Import an existing C/C++/Fortran directory without overwriting sources.
  ExistingBinarySlurm,  ///< Configure an existing compiled ELF binary and optional Slurm script.
};

/**
 * @enum BuildSystemKind
 * @brief Supported build system generators for scaffolded HPC projects.
 */
enum class BuildSystemKind {
  CMake,       ///< `CMakeLists.txt` with `CMAKE_EXPORT_COMPILE_COMMANDS ON` and `-g -O0`.
  Meson,       ///< `meson.build` with debug symbols and `-O0` optimization.
  Make,        ///< Portable `Makefile` invoking MPI compiler wrappers with `-g -O0`.
  SingleFile,  ///< Direct single-source compilation without an external build manifest.
};

/**
 * @struct HostToolchainInfo
 * @brief Discovered paths for compilers, MPI launchers, build tools, debuggers, and Slurm utilities.
 */
struct HostToolchainInfo {
  QString mpicxxPath;
  QString mpiccPath;
  QString mpifortPath;
  QString mpirunPath;
  QString mpiexecPath;
  QString srunPath;
  QString cmakePath;
  QString mesonPath;
  QString ninjaPath;
  QString makePath;
  QString gdbPath;
  QString lldbDapPath;
  QString sbatchPath;

  /** @brief Returns the preferred discovered MPI launcher executable name or path. */
  [[nodiscard]] QString preferredMpiLauncher() const;

  /** @brief Returns true if the required language/MPI compiler wrapper for @p id is available. */
  [[nodiscard]] bool hasCompilerForTemplate(ProjectTemplateId id) const;

  /** @brief Returns true if the build tool required by @p kind is available on the host. */
  [[nodiscard]] bool hasBuildTool(BuildSystemKind kind) const;

  /** @brief Lists human-readable names of missing host tools for (@p id, @p buildSystem). */
  [[nodiscard]] QStringList missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const;
};

/**
 * @struct ProjectScaffoldSpec
 * @brief Complete input specification for previewing or generating a GridLock workspace.
 */
struct ProjectScaffoldSpec {
  ProjectTemplateId templateId = ProjectTemplateId::MpiCpp;
  BuildSystemKind buildSystem = BuildSystemKind::CMake;
  QString projectName;
  QString projectRootDir;
  QString targetBinaryPath;
  QString targetArguments;
  QString mpiLauncher;
  QString mpiLauncherFamily = QStringLiteral("auto");
  QString mpiExtraFlags;
  int mpiRanks = 4;
  bool createGitIgnore = true;
  bool generateSlurmBatchScript = false;
  bool allowNonEmptyDir = false;
};

/**
 * @struct ScaffoldedFilePreview
 * @brief In-memory preview of a file to be written during project scaffolding.
 */
struct ScaffoldedFilePreview {
  QString relativePath;
  QString content;
  bool executable = false;
};

/**
 * @struct ProjectScaffoldResult
 * @brief Outcome of `ProjectScaffolder::scaffoldProject()`.
 */
struct ProjectScaffoldResult {
  bool success = false;
  QString errorMessage;
  QString resolvedProjectRoot;
  QString primarySourcePath;
  QString configuredTargetBinaryPath;
  QStringList createdFiles;
  int suggestedBreakpointLine = 0;
};

/**
 * @class ProjectScaffolder
 * @brief Stateless service for host HPC toolchain probing, template previewing, and workspace scaffolding.
 */
class ProjectScaffolder {
 public:
  /** @brief Converts @p id to a stable lowercase configuration key. */
  [[nodiscard]] static QString templateKey(ProjectTemplateId id);

  /** @brief Parses a configuration key into `ProjectTemplateId` (defaults to `MpiCpp`). */
  [[nodiscard]] static ProjectTemplateId templateFromKey(const QString& key);

  /** @brief Returns a concise UI title for @p id. */
  [[nodiscard]] static QString templateDisplayName(ProjectTemplateId id);

  /** @brief Returns a one-sentence summary of @p id. */
  [[nodiscard]] static QString templateDescription(ProjectTemplateId id);

  /** @brief Returns true when @p id generates new starter source files on disk. */
  [[nodiscard]] static bool isCreationTemplate(ProjectTemplateId id);

  /** @brief Converts @p kind to a stable lowercase configuration key. */
  [[nodiscard]] static QString buildSystemKey(BuildSystemKind kind);

  /** @brief Parses a configuration key into `BuildSystemKind` (defaults to `CMake`). */
  [[nodiscard]] static BuildSystemKind buildSystemFromKey(const QString& key);

  /** @brief Returns a concise UI label for @p kind. */
  [[nodiscard]] static QString buildSystemDisplayName(BuildSystemKind kind);

  /** @brief Sanitizes @p rawName into a valid C/Fortran/build-target identifier. */
  [[nodiscard]] static QString sanitizeTargetIdentifier(const QString& rawName);

  /**
   * @brief Probes the host environment for MPI wrappers, build systems, debuggers, and Slurm tools.
   * @param searchPathsOverride Optional explicit directory list for hermetic unit testing; empty uses system PATH + ConfigManager.
   */
  [[nodiscard]] static HostToolchainInfo detectHostToolchain(const QStringList& searchPathsOverride = {});

  /**
   * @brief Validates @p spec before creation, populating @p errorOut on blocking errors and @p warningOut on non-fatal warnings.
   */
  [[nodiscard]] static bool validateSpec(const ProjectScaffoldSpec& spec,
                                         QString* errorOut = nullptr,
                                         QString* warningOut = nullptr);

  /**
   * @brief Synthesizes the exact files that `scaffoldProject()` would create on disk without touching the filesystem.
   */
  [[nodiscard]] static QList<ScaffoldedFilePreview> generatedFilePreview(const ProjectScaffoldSpec& spec);

  /**
   * @brief Validates @p spec, creates directories and starter files atomically, and persists `.gridlock/` TOML settings.
   */
  [[nodiscard]] static ProjectScaffoldResult scaffoldProject(const ProjectScaffoldSpec& spec);
};

}  // namespace gridlock::core
