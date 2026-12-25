#pragma once

/**
 * @file MakeAutotoolsTypes.hpp
 * @brief Data structures for GNU Make and GNU Autotools project detection, target/variable
 *        discovery, configure option parsing, compilation database generation, and settings.
 */

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core {

/// @brief High-level GNU Make / Autotools project classification.
enum class MakeAutotoolsProjectKind : uint8_t {
  None = 0,
  PlainMake = 1,
  AutotoolsUnconfigured = 2,
  AutotoolsConfigured = 3,
};

/// @brief Pure filesystem detection result for a Make or Autotools workspace/subtree.
struct MakeAutotoolsDetection {
  MakeAutotoolsProjectKind kind = MakeAutotoolsProjectKind::None;
  QString projectRoot;
  QString buildDirectory;
  QString makefilePath;
  QString configureAcPath;
  QString configureScriptPath;
  QString makefileAmPath;
  QString aclocalM4Path;
  QString makefileInPath;
  QString configHInPath;
  QString configStatusPath;
  bool isOutOfTree = false;
  bool hasConfigSubdirs = false;
  QStringList subprojectDirs;
};

/// @brief Discovered Make target (either statically parsed or introspected via `make -rRp -n`).
struct MakeTargetInfo {
  QString name;
  QStringList prerequisites;
  QString definingFile;
  int definingLine = 0;
  bool isPhony = false;
  bool isStatic = true;
};

/// @brief Discovered Make variable assignment.
struct MakeVariableInfo {
  QString name;
  QString value;
  QString definingFile;
  int definingLine = 0;
  QString origin;  ///< e.g. "static", "makefile", "environment", "command line"
};

/// @brief Result of static Makefile parsing or trusted GNU Make database introspection.
struct MakeParseResult {
  bool ok = false;
  bool fromIntrospection = false;
  QString errorMessage;
  QStringList warnings;
  QStringList includedFiles;
  QVector<MakeTargetInfo> targets;
  QVector<MakeVariableInfo> variables;
};

/// @brief Category of an option parsed from `./configure --help=short`.
enum class AutotoolsOptionCategory : uint8_t {
  Feature = 0,   ///< --enable-* / --disable-*
  Package = 1,   ///< --with-* / --without-*
  Standard = 2,  ///< --prefix, --bindir, --host, etc.
  EnvVar = 3,    ///< CC, CXX, FC, CFLAGS, CXXFLAGS, LDFLAGS, PKG_CONFIG_PATH, etc.
};

/// @brief Single structured entry parsed from `./configure --help=short`.
struct AutotoolsOptionInfo {
  QString flag;
  AutotoolsOptionCategory category = AutotoolsOptionCategory::Standard;
  QString argHint;
  QString description;
};

/// @brief Structured output of `./configure --help=short` (or `--help=recursive`).
struct AutotoolsConfigureHelp {
  bool ok = false;
  bool hasSubdirs = false;
  QString errorMessage;
  QVector<AutotoolsOptionInfo> options;
  QString rawHelp;
};

/// @brief Result of running `make -q` up-to-date probe.
enum class MakeUpToDateStatus : uint8_t {
  UpToDate = 0,      ///< Exit code 0
  NeedsRebuild = 1,  ///< Exit code 1
  Error = 2,         ///< Exit code 2 or spawn error
  Untrusted = 3,     ///< Refused because workspace is untrusted
};

/// @brief Workspace-local GNU Make & Autotools preferences persisted in `.gridlock/settings.toml`.
///        Trust decisions are NEVER stored here (always in global `config.toml`).
struct MakeAutotoolsWorkspaceSettings {
  QString buildDirectory;
  QString makefile;
  QString activeGoal;
  int jobs = 0;  ///< 0 = auto (ideal thread count)
  QString extraMakeVars;
  bool traceEnabled = false;
  bool dryRunEnabled = false;
  QString configureArgs;
  QMap<QString, QString> configureEnv;
  QString compileCommandsTool = QStringLiteral("auto");  ///< "auto", "bear", "compiledb"
  bool bearDryRun = false;
  bool autoreconfForce = false;
  bool autoreconfSymlink = false;
};

/// @brief Optional external tool availability snapshot (never mandatory).
struct MakeAutotoolsToolAvailability {
  bool hasMake = false;
  QString makePath;
  QString makeVersion;

  bool hasAutoconf = false;
  QString autoconfPath;
  bool hasAutomake = false;
  QString automakePath;
  bool hasAutoreconf = false;
  QString autoreconfPath;
  bool hasLibtoolize = false;
  QString libtoolizePath;

  bool hasBear = false;
  QString bearPath;
  QString bearVersion;
  bool bearSupportsParseSh = false;  ///< Bear 4.2+

  bool hasCompiledb = false;
  QString compiledbPath;

  bool hasAutotoolsLsp = false;
  QString autotoolsLspPath;
};

}  // namespace gridlock::core
