/// @file PluginManifestParser.hpp
/// @brief Declarative `plugins.toml` manifest parser, multi-forge URL validator, and `plugins-lock.toml` provenance manager.

#pragma once

#include "../PluginInstaller.hpp"
#include "PluginManager.hpp"

#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

/// @brief Single `[[plugins]]` declaration parsed from `plugins.toml`.
struct PluginManifestEntry {
  /// @brief Raw repository spec (`owner/repo`, `gitlab:...`, `codeberg:...`, or full URL).
  QString repo;
  /// @brief Canonical validated Git clone URL.
  QString normalizedUrl;
  /// @brief Repository basename with any trailing `.git` stripped.
  QString repoSlug;
  /// @brief Optional branch, tag, or commit SHA (empty resolves remote default HEAD).
  QString ref;
  /// @brief Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  QString build = QStringLiteral("auto");
  /// @brief Whether `PluginInstaller::syncFromManifests()` should install or update this entry.
  bool enabled = true;
};

/// @brief Pinned build provenance stored in user-global `~/.config/gridlock/plugins-lock.toml`.
struct PluginLockEntry {
  /// @brief Canonical normalized Git clone URL.
  QString repo;
  /// @brief Installation scope token (`"global"` or `"workspace"`).
  QString scope;
  /// @brief Declared branch, tag, or commit ref recorded at install time.
  QString ref;
  /// @brief Resolved 40-character lowercase Git commit SHA (`git rev-parse HEAD`).
  QString commitSha;
  /// @brief Installed shared-library filename (for example `libmesh_probe.so`).
  QString binaryName;
  /// @brief Lowercase 64-character SHA-256 hex digest of the installed binary.
  QString binarySha256;
};

/// @brief Full inspection snapshot of `plugins-lock.toml` preserving incomplete or malformed entries for fail-closed verification.
struct PluginLockFileInspection {
  /// @brief True when the lockfile exists on disk.
  bool exists = false;
  /// @brief True when the file is absent or parsed as valid TOML with a valid `plugins` array.
  bool validToml = true;
  /// @brief True when any `[[plugins]]` element is malformed (non-table, unsafe/empty `binary_name`, or invalid `scope`).
  bool hasMalformedEntry = false;
  /// @brief Parse or I/O error message populated when `validToml` is false.
  QString errorMessage;
  /// @brief Every parsed `[[plugins]]` table entry, including entries with empty or malformed `binary_sha256`.
  QVector<PluginLockEntry> entries;
};

/// @brief Stateless helpers for multi-forge URL normalization, `plugins.toml` parsing, and atomic `plugins-lock.toml` persistence.
/// @par Security
/// All Git probes invoke `git` via shell-free `QProcess` argument vectors and reject leading `-`
/// flag injection or path traversal segments before network or filesystem access.
class PluginManifest {
 public:
  /// @brief Returns the user-global manifest path (`~/.config/gridlock/plugins.toml`).
  /// @returns Path to the user-global `plugins.toml`.
  static QString userManifestPath();

  /// @brief Returns the active workspace manifest path (`<workspace>/.gridlock/plugins.toml`), or empty when no workspace is open.
  /// @returns Path to the workspace `plugins.toml`, or empty string.
  static QString workspaceManifestPath();

  /// @brief Returns the user-global lockfile path (`~/.config/gridlock/plugins-lock.toml`).
  /// @returns Path to `plugins-lock.toml`.
  static QString userLockFilePath();

  /// @brief Converts `scope` to `"global"` or `"workspace"`.
  /// @param scope Plugin installation scope enum.
  /// @returns Canonical scope string.
  static QString scopeToString(PluginScope scope);

  /// @brief Normalizes and validates forge-prefixed (`github:`, `gitlab:`, `codeberg:`), shorthand, `https://`, `git@`, and `file://` URLs.
  /// @par Validation
  /// Rejects argument-injection prefixes, whitespace, and traversal segments.
  /// @param rawInput User-supplied repository specification or URL.
  /// @param defaultForge Default Git forge used when `rawInput` is an `owner/repo` shorthand.
  /// @param normalizedOut Optional output receiving the canonical clone URL.
  /// @param repoSlugOut Optional output receiving the stripped repository slug.
  /// @param errorOut Optional output receiving a validation error description.
  /// @returns True if `rawInput` is valid and normalized successfully.
  static bool normalizeGitUrl(const QString& rawInput,
                              GitForgeHost defaultForge,
                              QString* normalizedOut = nullptr,
                              QString* repoSlugOut = nullptr,
                              QString* errorOut = nullptr);

  /// @brief Formats `rawInput` with an explicit `gitlab:` or `codeberg:` prefix when needed for unambiguous `plugins.toml` persistence.
  /// @param rawInput User-supplied repository specification.
  /// @param defaultForge Selected default Git forge.
  /// @returns Unambiguous `plugins.toml` `repo` value.
  static QString formatManifestRepoSpec(const QString& rawInput, GitForgeHost defaultForge);

  /// @brief Validates a build mode string (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  /// @param rawBuild Input build mode string.
  /// @param normalizedOut Optional output receiving the lowercased canonical mode.
  /// @param errorOut Optional output receiving an error message on invalid input.
  /// @returns True if `rawBuild` is a supported build mode.
  static bool validateBuildMode(const QString& rawBuild,
                                QString* normalizedOut = nullptr,
                                QString* errorOut = nullptr);

  /// @brief Parses `[[plugins]]` entries from in-memory `tomlContent` into `outEntries`.
  /// @param tomlContent Raw TOML document string.
  /// @param outEntries Destination vector populated with parsed entries.
  /// @param errorOut Optional output receiving TOML parse or validation errors.
  /// @returns True on successful parse.
  static bool parseManifestToml(const QString& tomlContent,
                                QVector<PluginManifestEntry>* outEntries,
                                QString* errorOut = nullptr);

  /// @brief Loads `[[plugins]]` entries from `filePath`; a missing file yields an empty list and returns true.
  /// @param filePath Path to `plugins.toml`.
  /// @param outEntries Destination vector populated with parsed entries.
  /// @param errorOut Optional output receiving read or parse errors.
  /// @returns True on success or when `filePath` does not exist.
  static bool loadManifestFile(const QString& filePath,
                               QVector<PluginManifestEntry>* outEntries,
                               QString* errorOut = nullptr);

  /// @brief Creates a commented starter `plugins.toml` at `filePath` if it does not already exist.
  /// @param filePath Target manifest file path.
  /// @param errorOut Optional output receiving write errors.
  /// @returns True if the file exists or was created cleanly.
  static bool ensureManifestTemplate(const QString& filePath, QString* errorOut = nullptr);

  /// @brief Atomically inserts or updates `entry` (deduplicated by `normalizedUrl`) in `filePath`.
  /// @param filePath Target manifest file path.
  /// @param entry Manifest entry to insert or update.
  /// @param errorOut Optional output receiving write errors.
  /// @returns True on atomic write success.
  static bool upsertManifestEntry(const QString& filePath,
                                  const PluginManifestEntry& entry,
                                  QString* errorOut = nullptr);

  /// @brief Loads pinned `PluginLockEntry` records from user-global `lockFilePath`.
  /// @param lockFilePath Path to `plugins-lock.toml`.
  /// @param outEntries Destination vector populated with complete, valid lock entries.
  /// @param errorOut Optional output receiving parse errors.
  /// @returns True on success or when `lockFilePath` does not exist.
  static bool loadLockFile(const QString& lockFilePath,
                           QVector<PluginLockEntry>* outEntries,
                           QString* errorOut = nullptr);

  /// @brief Inspects `lockFilePath` without dropping incomplete/malformed entries so loaders can fail closed.
  /// @param lockFilePath Path to `plugins-lock.toml`.
  /// @returns Inspection snapshot including parse status, malformed-entry flag, and raw entries.
  static PluginLockFileInspection inspectLockFile(const QString& lockFilePath);

  /// @brief Returns true iff `hex` is a 64-character hexadecimal SHA-256 digest (case-insensitive).
  static bool isValidSha256Hex(const QString& hex);

  /// @brief Constant-time case-insensitive equality check for two 64-character hexadecimal SHA-256 digests.
  static bool constantTimeHexEquals(const QString& lhs, const QString& rhs);

  /// @brief Atomically inserts or updates `entry` (keyed by `repo` + `scope`) in `lockFilePath`.
  /// @param lockFilePath Target lockfile path.
  /// @param entry Lock provenance entry to persist.
  /// @param errorOut Optional output receiving write errors.
  /// @returns True on atomic write success.
  static bool upsertLockEntry(const QString& lockFilePath,
                              const PluginLockEntry& entry,
                              QString* errorOut = nullptr);

  /// @brief Computes the lowercase SHA-256 hex digest of a regular file on disk.
  /// @param filePath Path to the file to hash.
  /// @returns 64-character lowercase hex digest, or empty on read failure.
  static QString computeFileSha256Hex(const QString& filePath);

  /// @brief Queries `git rev-parse HEAD` inside `repoDir` via shell-free `QProcess`.
  /// @param repoDir Local Git checkout directory.
  /// @returns 40-character commit SHA, or empty on failure.
  static QString queryLocalHeadSha(const QString& repoDir);

  /// @brief Queries `git ls-remote` for `normalizedUrl` and `gitRef` via shell-free `QProcess`.
  /// @param normalizedUrl Validated remote Git repository URL.
  /// @param gitRef Branch, tag, or ref name (empty queries `HEAD`).
  /// @returns Resolved commit SHA, or empty on failure.
  static QString queryRemoteRefSha(const QString& normalizedUrl, const QString& gitRef);

  /// @brief Checks whether `entry` is already installed in `installDir`, matches its locked binary SHA-256, and matches the current remote commit SHA.
  /// @param entry Manifest entry to check.
  /// @param scope Target installation scope.
  /// @param installDir Plugin installation directory.
  /// @param lockEntries Loaded lockfile entries.
  /// @param outCanonBinaryPath Optional output receiving the canonical installed binary path.
  /// @param outBinarySha256 Optional output receiving the verified binary SHA-256 digest.
  /// @returns True if installed and up to date.
  static bool isManifestEntryUpToDate(const PluginManifestEntry& entry,
                                      PluginScope scope,
                                      const QString& installDir,
                                      const QVector<PluginLockEntry>& lockEntries,
                                      QString* outCanonBinaryPath = nullptr,
                                      QString* outBinarySha256 = nullptr);
};

/// @brief Backward-compatible alias for `PluginManifest`.
using PluginManifestParser = PluginManifest;

}  // namespace gridlock::core::plugins
