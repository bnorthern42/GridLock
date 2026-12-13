// Declarative `plugins.toml` manifest parser, multi-forge URL validator, and
// `plugins-lock.toml` provenance manager.
//
// Parses `[[plugins]]` declarations from `~/.config/gridlock/plugins.toml` and
// `<workspace>/.gridlock/plugins.toml` across GitHub, GitLab, Codeberg, Gitea,
// and custom self-hosted Git URLs, validates git refs and build modes, and
// maintains user-global SHA-256 and commit-SHA pins in
// `~/.config/gridlock/plugins-lock.toml`.

#pragma once

#include "../PluginInstaller.hpp"
#include "PluginManager.hpp"

#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

// Single `[[plugins]]` declaration parsed from `plugins.toml`.
struct PluginManifestEntry {
  // Raw repository spec (`owner/repo`, `gitlab:...`, `codeberg:...`, or full
  // URL).
  QString repo;
  // Canonical validated Git clone URL.
  QString normalizedUrl;
  // Repository basename with any trailing `.git` stripped.
  QString repoSlug;
  // Optional branch, tag, or commit SHA (empty resolves remote default HEAD).
  QString ref;
  // Build mode (`"auto"`, `"meson"`, `"cmake"`, `"make"`, or `"single"`).
  QString build = QStringLiteral("auto");
  // Whether `PluginInstaller::syncFromManifests()` should install or update
  // this entry.
  bool enabled = true;
};

// Pinned build provenance stored in user-global
// `~/.config/gridlock/plugins-lock.toml`.
struct PluginLockEntry {
  // Canonical normalized Git clone URL.
  QString repo;
  // Installation scope token (`"global"` or `"workspace"`).
  QString scope;
  // Declared branch, tag, or commit ref recorded at install time.
  QString ref;
  // Resolved 40-character lowercase Git commit SHA (`git rev-parse HEAD`).
  QString commitSha;
  // Installed shared-library filename (for example `libmesh_probe.so`).
  QString binaryName;
  // Lowercase 64-character SHA-256 hex digest of the installed binary.
  QString binarySha256;
};

// Stateless helpers for multi-forge URL normalization, `plugins.toml` parsing,
// and atomic `plugins-lock.toml` persistence.
//
// All Git probes invoke `git` via shell-free `QProcess` argument vectors and
// reject leading `-` flag injection or path traversal segments before network
// or filesystem access.
class PluginManifest {
 public:
  // Returns the user-global manifest path (`~/.config/gridlock/plugins.toml`).
  static QString userManifestPath();

  // Returns the active workspace manifest path
  // (`<workspace>/.gridlock/plugins.toml`), or empty when no workspace is open.
  static QString workspaceManifestPath();

  // Returns the user-global lockfile path
  // (`~/.config/gridlock/plugins-lock.toml`).
  static QString userLockFilePath();

  // Converts `scope` to `"global"` or `"workspace"`.
  static QString scopeToString(PluginScope scope);

  // Normalizes and validates forge-prefixed (`github:`, `gitlab:`,
  // `codeberg:`), shorthand, `https://`, `git@`, and `file://` URLs.
  //
  // Rejects argument-injection prefixes, whitespace, and traversal segments.
  // Populates `normalizedOut`, `repoSlugOut`, and `errorOut` when non-null.
  static bool normalizeGitUrl(const QString& rawInput,
                              GitForgeHost defaultForge,
                              QString* normalizedOut = nullptr,
                              QString* repoSlugOut = nullptr,
                              QString* errorOut = nullptr);

  // Formats `rawInput` with an explicit `gitlab:` or `codeberg:` prefix when
  // needed for unambiguous `plugins.toml` persistence.
  static QString formatManifestRepoSpec(const QString& rawInput, GitForgeHost defaultForge);

  // Validates a build mode string (`"auto"`, `"meson"`, `"cmake"`, `"make"`,
  // or `"single"`), normalizing case into `normalizedOut` when non-null.
  static bool validateBuildMode(const QString& rawBuild,
                                QString* normalizedOut = nullptr,
                                QString* errorOut = nullptr);

  // Parses `[[plugins]]` entries from in-memory `tomlContent` into `outEntries`.
  static bool parseManifestToml(const QString& tomlContent,
                                QVector<PluginManifestEntry>* outEntries,
                                QString* errorOut = nullptr);

  // Loads `[[plugins]]` entries from `filePath`; a missing file yields an empty
  // list and returns true.
  static bool loadManifestFile(const QString& filePath,
                               QVector<PluginManifestEntry>* outEntries,
                               QString* errorOut = nullptr);

  // Creates a commented starter `plugins.toml` at `filePath` if it does not
  // already exist.
  static bool ensureManifestTemplate(const QString& filePath, QString* errorOut = nullptr);

  // Atomically inserts or updates `entry` (deduplicated by `normalizedUrl`) in
  // `filePath`.
  static bool upsertManifestEntry(const QString& filePath,
                                  const PluginManifestEntry& entry,
                                  QString* errorOut = nullptr);

  // Loads pinned `PluginLockEntry` records from user-global `lockFilePath`.
  static bool loadLockFile(const QString& lockFilePath,
                           QVector<PluginLockEntry>* outEntries,
                           QString* errorOut = nullptr);

  // Atomically inserts or updates `entry` (keyed by `repo` + `scope`) in
  // `lockFilePath`.
  static bool upsertLockEntry(const QString& lockFilePath,
                              const PluginLockEntry& entry,
                              QString* errorOut = nullptr);

  // Computes the lowercase SHA-256 hex digest of a regular file on disk.
  static QString computeFileSha256Hex(const QString& filePath);

  // Queries `git rev-parse HEAD` inside `repoDir` via shell-free `QProcess`.
  static QString queryLocalHeadSha(const QString& repoDir);

  // Queries `git ls-remote` for `normalizedUrl` and `gitRef` via shell-free
  // `QProcess`.
  static QString queryRemoteRefSha(const QString& normalizedUrl, const QString& gitRef);

  // Checks whether `entry` is already installed in `installDir`, matches its
  // locked binary SHA-256, and matches the current remote commit SHA.
  static bool isManifestEntryUpToDate(const PluginManifestEntry& entry,
                                      PluginScope scope,
                                      const QString& installDir,
                                      const QVector<PluginLockEntry>& lockEntries,
                                      QString* outCanonBinaryPath = nullptr,
                                      QString* outBinarySha256 = nullptr);
};

// Backward-compatible alias for `PluginManifest`.
using PluginManifestParser = PluginManifest;

}  // namespace gridlock::core::plugins
