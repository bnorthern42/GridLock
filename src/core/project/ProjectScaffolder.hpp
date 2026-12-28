/// @file ProjectScaffolder.hpp
/// @brief Core project template generator, validator, and host toolchain detector.

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Supported project creation and import templates.
enum class ProjectTemplateId {
  /// @brief MPI C++ starter project (`src/main.cpp`).
  MpiCpp,
  /// @brief MPI C starter project (`src/main.c`).
  MpiC,
  /// @brief Hybrid MPI + OpenMP C++ starter (`src/main.cpp`).
  MpiOpenMpCpp,
  /// @brief Hybrid MPI + OpenMP C starter (`src/main.c`).
  MpiOpenMpC,
  /// @brief Fortran MPI starter (`src/main.f90`).
  MpiFortran,
  /// @brief Hybrid MPI + OpenMP Fortran starter (`src/main.f90`).
  MpiOpenMpFortran,
  /// @brief OpenMP parallel C++ starter (`src/main.cpp`).
  OpenMpCpp,
  /// @brief OpenMP parallel C starter (`src/main.c`).
  OpenMpC,
  /// @brief OpenMP parallel Fortran starter (`src/main.f90`).
  OpenMpFortran,
  /// @brief POSIX Threads (Pthreads) C++ starter (`src/main.cpp`).
  PthreadsCpp,
  /// @brief POSIX Threads (Pthreads) C starter (`src/main.c`).
  PthreadsC,
  /// @brief Standalone non-MPI C++ starter (`src/main.cpp`).
  Cpp23,
  /// @brief Standalone non-MPI C starter (`src/main.c`).
  CApp,
  /// @brief Standalone Fortran application starter (`fpm.toml`, `app/main.f90`, `src/<name>.f90`, `test/check.f90`).
  FortranFpm,
  /// @brief Rust application starter (`Cargo.toml`, `src/main.rs`).
  RustCargo,
  /// @brief Odin application starter (`ols.json`, `src/main.odin`).
  OdinApp,
  /// @brief Zig application starter (`build.zig`, `build.zig.zon`, `src/main.zig`).
  ZigApp,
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

/// @brief Supported build system generators for scaffolded projects.
enum class BuildSystemKind {
  /// @brief `CMakeLists.txt` exporting `compile_commands.json` with `-g -O0`.
  CMake,
  /// @brief `meson.build` configured with debug symbols and `-O0`.
  Meson,
  /// @brief `MODULE.bazel`, `BUILD.bazel`, and `.bazelrc`.
  Bazel,
  /// @brief Standalone `build.ninja` build manifest.
  Ninja,
  /// @brief `xmake.lua` build manifest.
  Xmake,
  /// @brief Fortran Package Manager (`fpm.toml`).
  Fpm,
  /// @brief GNU Autotools (`configure.ac`, `Makefile.am`).
  Autotools,
  /// @brief Portable `Makefile` with `-g -O0`.
  Make,
  /// @brief Direct single-source compilation without an external build manifest.
  SingleFile,
  /// @brief Rust Cargo (`Cargo.toml`).
  Cargo,
  /// @brief Odin project (`ols.json`).
  Odin,
  /// @brief Zig build system (`build.zig` + `build.zig.zon`).
  Zig,
  /// @brief Opt-in argv-only `[build.generic]` script in `.gridlock/workspace.toml`.
  GenericScript,
};

/// @brief Discovered host paths for compilers, MPI launchers, build tools, debuggers, and Slurm utilities.
struct HostToolchainInfo {
  QString mpicxxPath;
  QString mpiccPath;
  QString mpifortPath;
  QString cxxPath;
  QString ccPath;
  QString fcPath;
  QString aarch64CcPath;
  QString mpirunPath;
  QString mpiexecPath;
  QString srunPath;
  QString cmakePath;
  QString mesonPath;
  QString bazelPath;
  QString ninjaPath;
  QString xmakePath;
  QString fpmPath;
  QString autoreconfPath;
  QString makePath;
  QString cargoPath;
  QString odinPath;
  QString zigPath;
  QString spackPath;
  QString gdbPath;
  QString lldbDapPath;
  QString sbatchPath;

  /// @brief Returns the preferred discovered MPI launcher executable name or path.
  [[nodiscard]] QString preferredMpiLauncher() const;

  /// @brief Returns true when the language/MPI compiler wrapper required by `id` is available on the host.
  [[nodiscard]] bool hasCompilerForTemplate(ProjectTemplateId id) const;

  /// @brief Returns true when the build tool required by `kind` is available on the host.
  [[nodiscard]] bool hasBuildTool(BuildSystemKind kind) const;

  /// @brief Lists human-readable names of missing host tools for `(id, buildSystem)`.
  [[nodiscard]] QStringList missingToolsFor(ProjectTemplateId id, BuildSystemKind buildSystem) const;
};

/// @brief Target execution / run environment configured by the New Project Wizard.
enum class ProjectRunEnvironment {
  /// @brief Build and run directly on the local host (default).
  LocalHost,
  /// @brief Run inside a Docker container (Dockerfile, docker-compose.yml, or existing image).
  Docker,
  /// @brief Run inside a Podman container (Containerfile, compose.yaml, or existing image).
  Podman,
  /// @brief Run inside an LXD (`lxc exec`) or LXC (`lxc-attach`) container instance.
  LxdLxc,
  /// @brief Run and debug inside a QEMU virtual machine / emulator via GDB and SSH.
  QemuVm,
};

/// @brief Container scaffolding mode when `runEnvironment` is `Docker` or `Podman`.
enum class ContainerInitMode {
  /// @brief Generate a starter `Dockerfile` (Docker) or `Containerfile` (Podman) from `containerImage`.
  Dockerfile,
  /// @brief Generate a `docker-compose.yml` (Docker) or `compose.yaml` (Podman) referencing `containerImage`.
  Compose,
  /// @brief Generate both `Dockerfile`/`Containerfile` and `docker-compose.yml`/`compose.yaml`.
  DockerfileAndCompose,
  /// @brief Use `containerImage` directly without generating container manifest files.
  ExistingImageOnly,
};

/// @brief Complete input specification for previewing or generating a GridLock workspace.
struct ProjectScaffoldSpec {
  ProjectTemplateId templateId = ProjectTemplateId::MpiCpp;
  BuildSystemKind buildSystem = BuildSystemKind::CMake;
  QString languageStandard;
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
  bool generateSpackEnvironment = false;
  bool allowNonEmptyDir = false;
  QString customTemplateId;
  QString customTemplatesDirOverride;
  ProjectRunEnvironment runEnvironment = ProjectRunEnvironment::LocalHost;
  ContainerInitMode containerInitMode = ContainerInitMode::Dockerfile;
  QString containerImage;
  QString lxdBackendMode = QStringLiteral("lxd");
  QString lxdInstanceName;
  QString lxdProject = QStringLiteral("default");
  QString lxdRemote = QStringLiteral("local");
  QString qemuArch;
  QString qemuVmImagePath;
  int qemuGdbPort = 1234;
  int qemuSshPort = 2222;
};

/// @brief In-memory preview of a file to be written during project scaffolding.
struct ScaffoldedFilePreview {
  QString relativePath;
  QString content;
  bool executable = false;
};

/// @brief Outcome returned by `ProjectScaffolder::scaffoldProject()`.
struct ProjectScaffoldResult {
  bool success = false;
  QString errorMessage;
  QString resolvedProjectRoot;
  QString primarySourcePath;
  QString configuredTargetBinaryPath;
  QStringList createdFiles;
  int suggestedBreakpointLine = 0;
};

/// @brief Stateless service for host toolchain probing, template previewing, and atomic workspace scaffolding.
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

  /// @brief Returns true when `id` targets an MPI parallel workflow.
  [[nodiscard]] static bool templateUsesMpi(ProjectTemplateId id);

  /// @brief Returns the ordered list of compatible `BuildSystemKind` values for `id`.
  [[nodiscard]] static QList<BuildSystemKind> supportedBuildSystemsForTemplate(ProjectTemplateId id);

  /// @brief Returns the default `BuildSystemKind` for `id`.
  [[nodiscard]] static BuildSystemKind defaultBuildSystemForTemplate(ProjectTemplateId id);

  /// @brief Returns supported language standard keys (e.g. `c++23`, `c++20`, `c17`) for `id`, or empty if not applicable.
  [[nodiscard]] static QStringList supportedLanguageStandardsForTemplate(ProjectTemplateId id);

  /// @brief Returns the default language standard key for `id`, or empty if not applicable.
  [[nodiscard]] static QString defaultLanguageStandardForTemplate(ProjectTemplateId id);

  /// @brief Returns a human-readable display label (e.g. `C++20`, `C17`, `Fortran 2008`) for `stdKey`.
  [[nodiscard]] static QString languageStandardDisplayName(const QString& stdKey);

  /// @brief Maps `kind` to its corresponding `BuildSystemRegistry` provider ID.
  [[nodiscard]] static QString buildSystemProviderId(BuildSystemKind kind);

  /// @brief Converts `kind` to a stable lowercase configuration key.
  [[nodiscard]] static QString buildSystemKey(BuildSystemKind kind);

  /// @brief Parses a configuration key into `BuildSystemKind` (defaults to `CMake`).
  [[nodiscard]] static BuildSystemKind buildSystemFromKey(const QString& key);

  /// @brief Returns a concise UI label for `kind` (consulting `BuildSystemRegistry` display names).
  [[nodiscard]] static QString buildSystemDisplayName(BuildSystemKind kind);

  /// @brief Converts `env` to a stable lowercase configuration key.
  [[nodiscard]] static QString runEnvironmentKey(ProjectRunEnvironment env);

  /// @brief Parses a configuration key into `ProjectRunEnvironment` (defaults to `LocalHost`).
  [[nodiscard]] static ProjectRunEnvironment runEnvironmentFromKey(const QString& key);

  /// @brief Returns a concise UI label for `env`.
  [[nodiscard]] static QString runEnvironmentDisplayName(ProjectRunEnvironment env);

  /// @brief Converts `mode` to a stable lowercase configuration key.
  [[nodiscard]] static QString containerInitModeKey(ContainerInitMode mode);

  /// @brief Parses a configuration key into `ContainerInitMode` (defaults to `Dockerfile`).
  [[nodiscard]] static ContainerInitMode containerInitModeFromKey(const QString& key);

  /// @brief Returns a curated default container image for `id` (e.g. `ubuntu:24.04`, `rust:latest`).
  [[nodiscard]] static QString defaultContainerImageForTemplate(ProjectTemplateId id);

  /// @brief Returns the default QEMU target architecture for `id` (`aarch64` for ARM64 assembly, `x86_64` otherwise).
  [[nodiscard]] static QString defaultQemuArchForTemplate(ProjectTemplateId id);

  /// @brief Returns the default workspace-relative binary path for `(spec, targetId)`.
  [[nodiscard]] static QString defaultRelativeBinaryPath(const ProjectScaffoldSpec& spec, const QString& targetId);

  /// @brief Sanitizes `rawName` into a valid C, Fortran, and build-target identifier.
  [[nodiscard]] static QString sanitizeTargetIdentifier(const QString& rawName);

  /// @brief Probes the host environment for compilers, MPI wrappers, build systems, debuggers, and Slurm utilities.
  [[nodiscard]] static HostToolchainInfo detectHostToolchain(const QStringList& searchPathsOverride = {});

  /// @brief Validates `spec` before creation, writing blocking reasons to `errorOut` and non-fatal advisories to `warningOut`.
  [[nodiscard]] static bool validateSpec(const ProjectScaffoldSpec& spec,
                                         QString* errorOut = nullptr,
                                         QString* warningOut = nullptr);

  /// @brief Synthesizes the exact files that `scaffoldProject()` would create without touching the filesystem.
  [[nodiscard]] static QList<ScaffoldedFilePreview> generatedFilePreview(const ProjectScaffoldSpec& spec);

  /// @brief Validates `spec`, creates directories and starter files atomically, and persists `.gridlock/` TOML workspace settings.
  [[nodiscard]] static ProjectScaffoldResult scaffoldProject(const ProjectScaffoldSpec& spec);
};

}  // namespace gridlock::core
