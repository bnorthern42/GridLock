/**
 * @file BuildProfileManager.hpp
 * @brief Build profile command synthesis (Meson/CMake/Make/SingleFileMPI) and streaming compiler diagnostic parser.
 */

#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

enum class BuildProfile {
  Debug,
  Release,
  RelWithDebInfo,
  Sanitizers,
};

enum class BuildToolKind {
  Meson,
  CMake,
  Make,
  SingleFileMPI,
};

enum class DiagnosticSeverity {
  Error,
  Warning,
  Note,
};

struct CompilerDiagnostic {
  QString filePath;
  int line = 0;
  int column = 0;
  DiagnosticSeverity severity = DiagnosticSeverity::Error;
  QString message;
};

struct BuildCommandSpec {
  BuildToolKind buildSystem = BuildToolKind::SingleFileMPI;
  QString program;
  QStringList arguments;
  QString workingDirectory;
  QString shellCommand;
  QString resolvedBuildDir;
};

/**
 * @class BuildProfileManager
 * @brief Synthesizes configure, reconfigure, build, and clean commands for GridLock build profiles.
 */
class BuildProfileManager {
 public:
  static QStringList availableProfiles();
  static QString profileToString(BuildProfile profile);
  static BuildProfile profileFromString(const QString& text);
  static QStringList compilerFlagsForProfile(BuildProfile profile);

  enum class SourceLanguage : uint8_t { Cxx = 0, C = 1, Fortran = 2, Assembly = 3 };

  static bool isFortranSourceExt(const QString& extLower);
  static bool isAssemblySourceExt(const QString& extLower);
  static bool isCompilableSourceExt(const QString& extLower);
  static bool sourceFileUsesOpenMp(const QString& sourceFilePath);
  static bool assemblySourceUsesMpi(const QString& sourceFilePath);
  static bool assemblySourceDefinesStartWithoutMain(const QString& sourceFilePath);
  static QString resolveCompilerExecutable(SourceLanguage language);

  static BuildToolKind detectBuildSystem(const QString& targetPath, const QString& workspaceDir = QString());
  static QString buildSystemName(BuildToolKind kind);
  static QString resolveProjectRoot(const QString& targetPath, const QString& workspaceDir = QString());
  static QString resolveBuildDirectory(BuildToolKind kind,
                                       const QString& projectRoot,
                                       const QString& configuredBuildDir = QString());
  static bool isBuildDirectoryConfigured(BuildToolKind kind,
                                         const QString& projectRoot,
                                         const QString& configuredBuildDir = QString());

  static BuildCommandSpec configureCommand(BuildToolKind kind,
                                           const QString& projectRoot,
                                           BuildProfile profile,
                                           const QString& configuredBuildDir = QString(),
                                           bool reconfigure = false);
  static BuildCommandSpec reconfigureCommand(BuildToolKind kind,
                                             const QString& projectRoot,
                                             BuildProfile profile,
                                             const QString& configuredBuildDir = QString(),
                                             bool fallbackIfUnconfigured = false);
  static BuildCommandSpec buildCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       BuildProfile profile,
                                       const QString& configuredBuildDir = QString());
  static BuildCommandSpec cleanCommand(const QString& targetPath,
                                       const QString& workspaceDir,
                                       const QString& configuredBuildDir = QString());
};

/**
 * @class CompilerDiagnosticParser
 * @brief Streaming parser for GCC, Clang, GFortran, CMake, and linker diagnostics.
 */
class CompilerDiagnosticParser {
 public:
  explicit CompilerDiagnosticParser(QString baseDirectory = QString());

  void setBaseDirectory(const QString& baseDirectory);
  void clear();
  void feedChunk(const QString& chunk);
  void feedLine(const QString& line);
  QVector<CompilerDiagnostic> diagnostics() const { return m_diagnostics; }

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
