/// @file BuildProfileManager.hpp
/// @brief Build profile command synthesis (`Meson`, `CMake`, `Make`, `SingleFileMPI`) and streaming compiler/assembler diagnostic parser.

#pragma once

#include <QMap>
#include <QMetaType>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

/// @brief Named compiler optimization and instrumentation preset.
enum class BuildProfile {
  /// @brief Unoptimized debug build (`-O0 -g`).
  Debug,
  /// @brief Optimized release build (`-O3`).
  Release,
  /// @brief Optimized build preserving DWARF debug info (`-O2 -g`).
  RelWithDebInfo,
  /// @brief Debug build instrumented with AddressSanitizer and UBSan.
  Sanitizers,
  /// @brief Debug build enabling hardware floating-point exception traps (invalid/zero/overflow).
  FpTrap,
};

/// @brief Supported HPC Fortran compiler toolchain families.
enum class FortranToolchain : uint8_t {
  Auto = 0,
  GFortran = 1,
  IntelIfx = 2,
  NvidiaNvfortran = 3,
  CrayFtn = 4,
};

/// @brief Detected build backend driving configure, build, and clean commands.
enum class BuildToolKind {
  /// @brief Meson + Ninja project (`meson.build`).
  Meson,
  /// @brief Bazel workspace (`MODULE.bazel`, `WORKSPACE`, `BUILD.bazel`).
  Bazel,
  /// @brief CMake project (`CMakeLists.txt`).
  CMake,
  /// @brief GNU Autotools project (`configure.ac`, `configure.in`, `config.status`).
  Autotools,
  /// @brief GNU Make project (`Makefile` / `GNUmakefile`).
  Make,
  /// @brief Rust Cargo workspace/crate (`Cargo.toml`) or standalone `rustc`.
  Cargo,
  /// @brief Odin package directory (`ols.json` / `.odin`) or single-file `-file` build.
  Odin,
  /// @brief Zig project (`build.zig` / `build.zig.zon`) or standalone `zig build-exe`.
  Zig,
  /// @brief Standalone single-file C, C++, Fortran, or Assembly compilation.
  SingleFileMPI,
  /// @brief Extensible custom build provider registered with `BuildSystemRegistry`.
  Custom,
};

/// @brief Severity tier parsed from compiler, assembler, CMake, or linker output.
enum class DiagnosticSeverity {
  /// @brief Fatal compile, assemble, or link error.
  Error,
  /// @brief Non-fatal warning diagnostic.
  Warning,
  /// @brief Supplemental note or location context line.
  Note,
};

/// @brief Single parsed build diagnostic linked to a source file and line/column.
struct CompilerDiagnostic {
  /// @brief Resolved absolute or workspace-relative source path.
  QString filePath;
  /// @brief 1-based line number (`0` if unavailable).
  int line = 0;
  /// @brief 1-based column number (`0` if unavailable).
  int column = 0;
  /// @brief Severity classification (`Error`, `Warning`, or `Note`).
  DiagnosticSeverity severity = DiagnosticSeverity::Error;
  /// @brief Human-readable diagnostic message text.
  QString message;
  /// @brief Optional compiler/linter diagnostic code (e.g. `"E01"`, `"E0425"`).
  QString code;
};

/// @brief Shell-free command invocation synthesized by `BuildProfileManager`.
struct BuildCommandSpec {
  /// @brief Selected build backend for this command.
  BuildToolKind buildSystem = BuildToolKind::SingleFileMPI;
  /// @brief Canonical `IBuildSystemProvider::id()` string (e.g. `"meson"`, `"bazel"`, `"just"`).
  QString providerId;
  /// @brief Executable program name or path passed to `QProcess::start()`.
  QString program;
  /// @brief Explicit argument vector passed without shell interpolation.
  QStringList arguments;
  /// @brief Working directory for the subprocess.
  QString workingDirectory;
  /// @brief Human-readable shell-quoted command preview for build logs (display-only).
  QString shellCommand;
  /// @brief Resolved build output directory (for Meson/CMake out-of-tree builds).
  QString resolvedBuildDir;
  /// @brief Optional environment variable overrides applied to the build subprocess (e.g. Autotools CC/CFLAGS).
  QMap<QString, QString> environmentOverrides;
  /// @brief Optional per-step status label when queued sequentially.
  QString displayLabel;
  /// @brief Optional follow-up build steps executed sequentially via direct argv (no `/bin/sh -c`).
  QVector<BuildCommandSpec> chainedSteps;
  /// @brief Optional workspace-contained file path removed directly via `QFile::remove` instead of spawning `rm -f`.
  QString fileToRemove;
  /// @brief Workspace root boundary enforced before removing `fileToRemove`.
  QString workspaceRoot;

  /// @brief Returns true when this spec has neither an executable program nor a validated file removal action.
  [[nodiscard]] bool isEmpty() const noexcept {
    return program.isEmpty() && fileToRemove.isEmpty();
  }
};

/// @brief Synthesizes configure, reconfigure, build, and clean commands for GridLock build profiles.
/// @par Single-File Assembly Heuristics
/// For single-file `.s`/`.S`/`.asm` assembly sources, inspects directives to automatically select
/// `-nostartfiles` when `_start` is defined without `main` and switches to `mpicc` when `MPI_Init`
/// is referenced.
class BuildProfileManager {
 public:
  /// @brief Returns display names for all supported `BuildProfile` presets.
  static QStringList availableProfiles();
  /// @brief Formats `profile` as its canonical configuration string.
  static QString profileToString(BuildProfile profile);
  /// @brief Parses `text` into a `BuildProfile`, defaulting to `BuildProfile::Debug`.
  static BuildProfile profileFromString(const QString& text);
  /// @brief Returns compiler flag arguments corresponding to `profile`.
  static QStringList compilerFlagsForProfile(BuildProfile profile);
  /// @brief Detects the HPC Fortran compiler toolchain family from executable name (`gfortran`, `ifx`, `ifort`, `nvfortran`, `ftn`, `mpif90`/`mpifort`).
  static FortranToolchain detectFortranToolchain(const QString& compilerExe);
  /// @brief Returns Fortran compiler flag arguments for `profile` and `toolchain` (`Debug`, `Release`, `RelWithDebInfo`, `Sanitizers`, `FpTrap`).
  static QStringList fortranFlagsForProfile(BuildProfile profile,
                                            FortranToolchain toolchain = FortranToolchain::GFortran);

  /// @brief Source language classification for single-file builds.
  enum class SourceLanguage : uint8_t {
    /// @brief C++ source file (`.cpp`, `.cc`, `.cxx`).
    Cxx = 0,
    /// @brief C source file (`.c`).
    C = 1,
    /// @brief Fortran source file (`.f90`, `.f95`, `.f03`, `.f`, `.for`).
    Fortran = 2,
    /// @brief Assembly source file (`.s`, `.S`, `.asm`).
    Assembly = 3
  };

  /// @brief Returns true if lowercased extension `extLower` is a Fortran source file.
  static bool isFortranSourceExt(const QString& extLower);
  /// @brief Returns true if lowercased extension `extLower` is an Assembly source file (`s` or `asm`).
  static bool isAssemblySourceExt(const QString& extLower);
  /// @brief Returns true if `extLower` is a supported single-file C/C++/Fortran/ASM source extension.
  static bool isCompilableSourceExt(const QString& extLower);
  /// @brief Scans `sourceFilePath` for OpenMP directives (`#pragma omp` or `!$omp`).
  static bool sourceFileUsesOpenMp(const QString& sourceFilePath);
  /// @brief Scans an assembly file for `MPI_Init` symbol references.
  static bool assemblySourceUsesMpi(const QString& sourceFilePath);
  /// @brief Returns true when an assembly file defines `_start` without defining `main`, indicating bare entry linkage requiring `-nostartfiles`.
  static bool assemblySourceDefinesStartWithoutMain(const QString& sourceFilePath);
  /// @brief Resolves the preferred compiler or MPI wrapper executable for `language`.
  static QString resolveCompilerExecutable(SourceLanguage language);

  /// @brief Resolves the active build-system override for `workspaceDir` from the active
  ///        launch configuration (`providerOptions["build_system"]` or concrete native subtype)
  ///        with fallback to workspace toolchain settings (`buildSystemOverride`).
  [[nodiscard]] static QString resolveBuildSystemOverride(const QString& workspaceDir);

  /// @brief Detects the build system governing `targetPath` within `workspaceDir`.
  /// @param targetPath Target source file, binary, or directory.
  /// @param workspaceDir Optional workspace root boundary.
  /// @returns Detected `BuildToolKind`.
  static BuildToolKind detectBuildSystem(const QString& targetPath, const QString& workspaceDir = QString());

  /// @brief Returns the human-readable name for `kind`.
  static QString buildSystemName(BuildToolKind kind);

  /// @brief Walks upward from `startPath` until finding a `meson.build` whose first non-comment, non-blank statement starts with `project(`.
  static QString findMesonProjectRoot(const QString& startPath);

  /// @brief Walks upward from `targetPath` (bounded by `workspaceDir`) to locate the project root containing `meson.build`, `CMakeLists.txt`, or `Makefile`.
  static QString resolveProjectRoot(const QString& targetPath, const QString& workspaceDir = QString());

  /// @brief Resolves the out-of-tree build directory path for `kind` under `projectRoot`.
  static QString resolveBuildDirectory(BuildToolKind kind,
                                       const QString& projectRoot,
                                       const QString& configuredBuildDir = QString());

  /// @brief Returns true when the resolved build directory already contains configured Meson (`build.ninja`) or CMake (`CMakeCache.txt`) metadata.
  static bool isBuildDirectoryConfigured(BuildToolKind kind,
                                         const QString& projectRoot,
                                         const QString& configuredBuildDir = QString());

  /// @brief Checks whether `workspaceRoot` is trusted in global `config.toml` (`[plugins] trusted_workspaces`).
  [[nodiscard]] static bool checkWorkspaceTrust(const QString& workspaceRoot, QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated Meson or CMake configure (or reconfigure) command.
  static BuildCommandSpec configureCommand(BuildToolKind kind,
                                           const QString& projectRoot,
                                           BuildProfile profile,
                                           const QString& configuredBuildDir = QString(),
                                           bool reconfigure = false,
                                           QString* errorOut = nullptr);

  /// @brief Synthesizes a trust-gated reconfigure command, optionally falling back to initial configure when `fallbackIfUnconfigured` is true.
  static BuildCommandSpec reconfigureCommand(BuildToolKind kind,
                                             const QString& projectRoot,
                                             BuildProfile profile,
                                             const QString& configuredBuildDir = QString(),
                                             bool fallbackIfUnconfigured = false,
                                             QString* errorOut = nullptr);

  /// @brief Synthesizes the trust-gated build invocation for `targetPath` under `profile`.
  static BuildCommandSpec buildCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       BuildProfile profile,
                                       const QString& configuredBuildDir = QString(),
                                       QString* errorOut = nullptr);

  /// @brief Synthesizes the trust-gated clean invocation for `targetPath`.
  static BuildCommandSpec cleanCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       const QString& configuredBuildDir = QString(),
                                       QString* errorOut = nullptr);
};

/// @brief Streaming parser for GCC, Clang, GNU `as`, GFortran, CMake, and linker diagnostics.
/// @par Stream Buffering
/// Buffers partial lines across arbitrary `QProcess` stdout/stderr chunks and stitches multi-line
/// GFortran and CMake error blocks into structured `CompilerDiagnostic` records resolved against
/// `m_baseDirectory`.
class CompilerDiagnosticParser {
 public:
  /// @brief Constructs a parser resolving relative diagnostic paths against `baseDirectory`.
  /// @param baseDirectory Base directory used to resolve relative source paths.
  explicit CompilerDiagnosticParser(QString baseDirectory = QString());

  /// @brief Updates the base directory used to resolve relative file paths.
  /// @param baseDirectory Base directory path.
  void setBaseDirectory(const QString& baseDirectory);

  /// @brief Resets buffered partial lines, multi-line state, and accumulated diagnostics.
  void clear();

  /// @brief Feeds an arbitrary stdout/stderr text chunk, splitting complete lines for parsing and retaining any trailing partial line.
  /// @param chunk Raw compiler stdout/stderr text chunk.
  void feedChunk(const QString& chunk);

  /// @brief Parses a single complete line of compiler, assembler, or linker output.
  /// @param line Single complete output line without trailing newline.
  void feedLine(const QString& line);

  /// @brief Processes any buffered unterminated trailing line and resets pending multi-line state.
  void flush();

  /// @brief Returns all diagnostics parsed since the last `clear()`.
  /// @returns Accumulated `CompilerDiagnostic` list.
  QVector<CompilerDiagnostic> diagnostics() const { return m_diagnostics; }

  /// @brief Returns executable artifact paths captured from Cargo `--message-format=json*` output.
  QStringList builtExecutables() const { return m_builtExecutables; }

  /// @brief Convenience helper parsing a complete build transcript `text` in one pass.
  /// @param text Full compiler output text.
  /// @param baseDirectory Optional base directory for resolving relative paths.
  /// @returns Parsed diagnostics.
  static QVector<CompilerDiagnostic> parseOutput(const QString& text, const QString& baseDirectory = QString());

 private:
  QString resolveDiagnosticPath(const QString& rawPath) const;
  void appendDiagnostic(const CompilerDiagnostic& diag);

  QString m_baseDirectory;
  QStringList m_directoryStack;
  QString m_pendingRemainder;
  QVector<CompilerDiagnostic> m_diagnostics;
  QSet<QString> m_seenDiagnostics;
  QStringList m_builtExecutables;

  // Multi-line JSON accumulation (e.g. Odin `-json-errors` pretty-printed stderr).
  bool m_inJsonBlock = false;
  int m_jsonBraceDepth = 0;
  QString m_jsonBuffer;

  // Multi-line rustc text fallback (`error[E...]: msg` followed by `--> file:line:col`).
  bool m_hasPendingRustDiag = false;
  DiagnosticSeverity m_pendingRustSeverity = DiagnosticSeverity::Error;
  QString m_pendingRustMessage;

  // Multi-line GFortran / CMake pending context.
  bool m_hasPendingFortranLoc = false;
  QString m_pendingFortranFile;
  int m_pendingFortranLine = 0;
  int m_pendingFortranCol = 0;

  bool m_hasPendingCmakeLoc = false;
  QString m_pendingCmakeFile;
  int m_pendingCmakeLine = 0;
  DiagnosticSeverity m_pendingCmakeSeverity = DiagnosticSeverity::Error;
};

}  // namespace gridlock::core

Q_DECLARE_METATYPE(gridlock::core::CompilerDiagnostic)
Q_DECLARE_METATYPE(QVector<gridlock::core::CompilerDiagnostic>)
