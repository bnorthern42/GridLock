// Build profile command synthesis (`Meson`, `CMake`, `Make`, `SingleFileMPI`)
// and streaming compiler/assembler diagnostic parser.

#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

// Named compiler optimization and instrumentation preset.
enum class BuildProfile {
  // Unoptimized debug build (`-O0 -g`).
  Debug,
  // Optimized release build (`-O3`).
  Release,
  // Optimized build preserving DWARF debug info (`-O2 -g`).
  RelWithDebInfo,
  // Debug build instrumented with AddressSanitizer and UBSan.
  Sanitizers,
};

// Detected build backend driving configure, build, and clean commands.
enum class BuildToolKind {
  // Meson + Ninja project (`meson.build`).
  Meson,
  // CMake project (`CMakeLists.txt`).
  CMake,
  // GNU Make project (`Makefile` / `GNUmakefile`).
  Make,
  // Standalone single-file C, C++, Fortran, or Assembly compilation.
  SingleFileMPI,
};

// Severity tier parsed from compiler, assembler, CMake, or linker output.
enum class DiagnosticSeverity {
  // Fatal compile, assemble, or link error.
  Error,
  // Non-fatal warning diagnostic.
  Warning,
  // Supplemental note or location context line.
  Note,
};

// Single parsed build diagnostic linked to a source file and line/column.
struct CompilerDiagnostic {
  // Resolved absolute or workspace-relative source path.
  QString filePath;
  // 1-based line number (`0` if unavailable).
  int line = 0;
  // 1-based column number (`0` if unavailable).
  int column = 0;
  // Severity classification (`Error`, `Warning`, or `Note`).
  DiagnosticSeverity severity = DiagnosticSeverity::Error;
  // Human-readable diagnostic message text.
  QString message;
};

// Shell-free command invocation synthesized by `BuildProfileManager`.
struct BuildCommandSpec {
  // Selected build backend for this command.
  BuildToolKind buildSystem = BuildToolKind::SingleFileMPI;
  // Executable program name or path passed to `QProcess::start()`.
  QString program;
  // Explicit argument vector passed without shell interpolation.
  QStringList arguments;
  // Working directory for the subprocess.
  QString workingDirectory;
  // Human-readable shell-quoted command preview for build logs.
  QString shellCommand;
  // Resolved build output directory (for Meson/CMake out-of-tree builds).
  QString resolvedBuildDir;
};

// Synthesizes configure, reconfigure, build, and clean commands for GridLock
// build profiles across Meson, CMake, Make, and single-file C/C++/Fortran/ASM
// targets.
//
// For single-file `.s`/`.S`/`.asm` assembly sources, inspects directives to
// automatically select `-nostartfiles` when `_start` is defined without `main`
// and switches to `mpicc` when `MPI_Init` is referenced.
class BuildProfileManager {
 public:
  // Returns display names for all supported `BuildProfile` presets.
  static QStringList availableProfiles();
  // Formats `profile` as its canonical configuration string.
  static QString profileToString(BuildProfile profile);
  // Parses `text` into a `BuildProfile`, defaulting to `BuildProfile::Debug`.
  static BuildProfile profileFromString(const QString& text);
  // Returns compiler flag arguments corresponding to `profile`.
  static QStringList compilerFlagsForProfile(BuildProfile profile);

  // Source language classification for single-file builds.
  enum class SourceLanguage : uint8_t {
    // C++ source file (`.cpp`, `.cc`, `.cxx`).
    Cxx = 0,
    // C source file (`.c`).
    C = 1,
    // Fortran source file (`.f90`, `.f95`, `.f03`, `.f`, `.for`).
    Fortran = 2,
    // Assembly source file (`.s`, `.S`, `.asm`).
    Assembly = 3
  };

  // Returns true if lowercased extension `extLower` is a Fortran source file.
  static bool isFortranSourceExt(const QString& extLower);
  // Returns true if lowercased extension `extLower` is an Assembly source file
  // (`s` or `asm`).
  static bool isAssemblySourceExt(const QString& extLower);
  // Returns true if `extLower` is a supported single-file C/C++/Fortran/ASM
  // source extension.
  static bool isCompilableSourceExt(const QString& extLower);
  // Scans `sourceFilePath` for OpenMP directives (`#pragma omp` or `!$omp`).
  static bool sourceFileUsesOpenMp(const QString& sourceFilePath);
  // Scans an assembly file for `MPI_Init` symbol references.
  static bool assemblySourceUsesMpi(const QString& sourceFilePath);
  // Returns true when an assembly file defines `_start` without defining `main`,
  // indicating bare entry linkage requiring `-nostartfiles`.
  static bool assemblySourceDefinesStartWithoutMain(const QString& sourceFilePath);
  // Resolves the preferred compiler or MPI wrapper executable for `language`.
  static QString resolveCompilerExecutable(SourceLanguage language);

  // Detects the build system governing `targetPath` within `workspaceDir`.
  static BuildToolKind detectBuildSystem(const QString& targetPath, const QString& workspaceDir = QString());
  // Returns the human-readable name for `kind`.
  static QString buildSystemName(BuildToolKind kind);
  // Walks upward from `targetPath` (bounded by `workspaceDir`) to locate the
  // project root containing `meson.build`, `CMakeLists.txt`, or `Makefile`.
  static QString resolveProjectRoot(const QString& targetPath, const QString& workspaceDir = QString());
  // Resolves the out-of-tree build directory path for `kind` under
  // `projectRoot`.
  static QString resolveBuildDirectory(BuildToolKind kind,
                                       const QString& projectRoot,
                                       const QString& configuredBuildDir = QString());
  // Returns true when the resolved build directory already contains configured
  // Meson (`build.ninja`) or CMake (`CMakeCache.txt`) metadata.
  static bool isBuildDirectoryConfigured(BuildToolKind kind,
                                         const QString& projectRoot,
                                         const QString& configuredBuildDir = QString());

  // Synthesizes a Meson or CMake configure (or reconfigure) command.
  static BuildCommandSpec configureCommand(BuildToolKind kind,
                                           const QString& projectRoot,
                                           BuildProfile profile,
                                           const QString& configuredBuildDir = QString(),
                                           bool reconfigure = false);
  // Synthesizes a reconfigure command, optionally falling back to initial
  // configure when `fallbackIfUnconfigured` is true.
  static BuildCommandSpec reconfigureCommand(BuildToolKind kind,
                                             const QString& projectRoot,
                                             BuildProfile profile,
                                             const QString& configuredBuildDir = QString(),
                                             bool fallbackIfUnconfigured = false);
  // Synthesizes the build invocation for `targetPath` under `profile`.
  static BuildCommandSpec buildCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       BuildProfile profile,
                                       const QString& configuredBuildDir = QString());
  // Synthesizes the clean invocation for `targetPath`.
  static BuildCommandSpec cleanCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       const QString& configuredBuildDir = QString());
};

// Streaming parser for GCC, Clang, GNU `as`, GFortran, CMake, and linker
// diagnostics.
//
// Buffers partial lines across arbitrary `QProcess` stdout/stderr chunks and
// stitches multi-line GFortran and CMake error blocks into structured
// `CompilerDiagnostic` records resolved against `m_baseDirectory`.
class CompilerDiagnosticParser {
 public:
  // Constructs a parser resolving relative diagnostic paths against
  // `baseDirectory`.
  explicit CompilerDiagnosticParser(QString baseDirectory = QString());

  // Updates the base directory used to resolve relative file paths.
  void setBaseDirectory(const QString& baseDirectory);
  // Resets buffered partial lines, multi-line state, and accumulated
  // diagnostics.
  void clear();
  // Feeds an arbitrary stdout/stderr text chunk, splitting complete lines for
  // parsing and retaining any trailing partial line.
  void feedChunk(const QString& chunk);
  // Parses a single complete line of compiler, assembler, or linker output.
  void feedLine(const QString& line);
  // Returns all diagnostics parsed since the last `clear()`.
  QVector<CompilerDiagnostic> diagnostics() const { return m_diagnostics; }

  // Convenience helper parsing a complete build transcript `text` in one pass.
  static QVector<CompilerDiagnostic> parseOutput(const QString& text, const QString& baseDirectory = QString());

 private:
  QString resolveDiagnosticPath(const QString& rawPath) const;
  void appendDiagnostic(const CompilerDiagnostic& diag);

  QString m_baseDirectory;
  QString m_pendingRemainder;
  QVector<CompilerDiagnostic> m_diagnostics;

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
