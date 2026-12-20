/**
 * @file SnippetRegistry.hpp
 * @brief Global, workspace-local, and imported pack `snippets.toml` registry with `tomlplusplus`
 *        round-trip serialization, first-run starter seeding, and `QFileSystemWatcher` auto-reload.
 */

#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::editor {

enum class SnippetOrigin : uint8_t {
  BuiltIn = 0,
  LegacyJson = 1,
  ImportedPack = 2,
  Global = 3,
  Workspace = 4,
};

struct SnippetPackMeta {
  QString slug;
  QString title;
  QString description;
  QString language;
  QString author;
  QString version = QStringLiteral("1.0.0");
  QString sourceUrl;
  QString relativePath;
  QString forgeType;
  QString gitRef;
  QString installedAt;
  QString filePath;
  bool isWorkspaceScoped = false;
};

struct SnippetTemplate {
  QString prefix;
  QString label;        ///< Display name (`name` in `[[snippet]]`); falls back to `prefix`.
  QString description;
  QString body;
  QString language;     ///< `"cpp"`, `"fortran"`, `"lua"`, or `"all"`.
  QString version = QStringLiteral("1.0.0");
  QString packSlug;
  QString chord;                ///< Optional multi-stroke chord notation (e.g. `"<leader> s h"`).
  QString sourceFilePath;
  int entryIndexInFile = -1;      ///< 0-based `[[snippet]]` index inside `sourceFilePath`.
  SnippetOrigin origin = SnippetOrigin::BuiltIn;
  bool enabled = true;
  bool hasDuplicateTrigger = false;  ///< True when another enabled snippet shares `(language, prefix)`.
};

struct SnippetPackDocument {
  SnippetPackMeta pack;
  bool hasPackHeader = false;
  QVector<SnippetTemplate> snippets;
};

class SnippetRegistry : public QObject {
  Q_OBJECT

 public:
  /// @brief Returns the process-wide `SnippetRegistry` singleton watching `snippets.toml` and `snippets.d/`.
  static SnippetRegistry& instance();

  explicit SnippetRegistry(QObject* parent = nullptr);
  ~SnippetRegistry() override = default;

  /// @brief Returns `~/.config/gridlock/snippets.toml` (honoring `ConfigManager::configDirectory()`).
  [[nodiscard]] static QString globalSnippetsTomlPath();

  /// @brief Returns `~/.config/gridlock/snippets.d` (honoring `ConfigManager::configDirectory()`).
  [[nodiscard]] static QString globalSnippetsPacksDir();

  /// @brief Returns `<workspaceRoot>/.gridlock/snippets.toml` (or empty if no workspace is active).
  [[nodiscard]] static QString workspaceSnippetsTomlPath(const QString& workspaceRoot = QString());

  /// @brief Returns `<workspaceRoot>/.gridlock/snippets.d` (or empty if no workspace is active).
  [[nodiscard]] static QString workspaceSnippetsPacksDir(const QString& workspaceRoot = QString());

  /// @brief Seeds `~/.config/gridlock/snippets.toml` on first run if missing with starter templates.
  static bool ensureGlobalSnippetsSeeded(const QString& pathOverride = QString(),
                                         QString* errorOut = nullptr);

  /// @brief Extracts `<slug>` from `snippets-<slug>.toml` (or sanitized filename stem).
  [[nodiscard]] static QString extractSlugFromFileName(const QString& fileNameOrPath);

  /// @brief Sanitizes an arbitrary string into a filesystem-safe `[a-z0-9_.-]+` pack slug.
  [[nodiscard]] static QString sanitizePackSlug(const QString& rawSlug);

  /// @brief Parses a `snippets.toml` or `snippets-<slug>.toml` payload via `tomlplusplus`.
  [[nodiscard]] static std::optional<SnippetPackDocument> parseTomlString(
      const QString& tomlContent,
      const QString& sourceFilePath = QString(),
      SnippetOrigin origin = SnippetOrigin::Global,
      QString* errorOut = nullptr);

  /// @brief Loads a `snippets.toml` or `snippets-<slug>.toml` file from disk.
  [[nodiscard]] static std::optional<SnippetPackDocument> loadTomlFile(
      const QString& filePath,
      SnippetOrigin origin = SnippetOrigin::Global,
      QString* errorOut = nullptr);

  /// @brief Serializes `[pack]` + `[[snippet]]` entries using `'''...'''` multiline literal bodies.
  [[nodiscard]] static QString serializeTomlString(const SnippetPackDocument& doc);

  /// @brief Atomically writes `doc` to `filePath` via `QSaveFile`.
  static bool saveTomlFileAtomically(const QString& filePath,
                                     const SnippetPackDocument& doc,
                                     QString* errorOut = nullptr);

  /// @brief Returns built-in starter snippets for `language` (`"cpp"`, `"fortran"`, `"lua"`, or `""` for all).
  [[nodiscard]] static QVector<SnippetTemplate> builtInSnippets(const QString& language = QString());

  /// @brief Loads legacy JSON user snippets from `directoryPath` (defaults to `<configDir>/snippets`).
  [[nodiscard]] static QVector<SnippetTemplate> loadUserSnippets(
      const QString& language,
      const QString& directoryPath = QString());

  /// @brief Resolves merged snippets (`Workspace > Global > Imported Packs > Legacy JSON > Built-In`).
  /// @param includeDisabled When true, includes `enabled = false` entries (for Preferences UI).
  [[nodiscard]] static QVector<SnippetTemplate> allResolvedSnippets(
      const QString& workspaceRoot = QString(),
      bool includeDisabled = false,
      const QString& legacyJsonDir = QString());

  /// @brief Lists every editable snippet across Workspace, Global, and Imported Packs without collapsing
  ///        conflicting triggers, annotating `hasDuplicateTrigger` when enabled triggers collide.
  [[nodiscard]] static QVector<SnippetTemplate> allEditableSnippets(
      const QString& workspaceRoot = QString(),
      const QString& legacyJsonDir = QString());

  /// @brief Marks `hasDuplicateTrigger` across `snippets` whenever two enabled entries share a trigger.
  static void annotateDuplicateTriggers(QVector<SnippetTemplate>& snippets);

  /// @brief Returns a non-colliding trigger prefix (`<base>_2`, `<base>_3`, ...) for duplicating or resolving conflicts.
  [[nodiscard]] static QString suggestUniqueTrigger(
      const QString& basePrefix,
      const QString& language,
      const QVector<SnippetTemplate>& existing);

  /// @brief Updates (including trigger rename) or deletes a snippet inside its owning `.toml` file.
  static bool updateSnippetInTomlFile(const QString& filePath,
                                      int entryIndexInFile,
                                      const SnippetTemplate& updated,
                                      QString* errorOut = nullptr);

  /// @brief Deletes the `[[snippet]]` at `entryIndexInFile` from `filePath`.
  static bool deleteSnippetFromTomlFile(const QString& filePath,
                                        int entryIndexInFile,
                                        QString* errorOut = nullptr);

  /// @brief Lists all installed `snippets-*.toml` packs across global and optional workspace `snippets.d/`.
  [[nodiscard]] static QVector<SnippetPackDocument> discoverInstalledPacks(
      const QString& workspaceRoot = QString());

  /// @brief Registers an additional snippet file (`.toml` / `.json`) or directory (e.g. from `init.lua`).
  static bool registerExtraSnippetPath(const QString& fileOrDirPath);

  /// @brief Clears all runtime-registered extra snippet files and directories.
  static void clearExtraSnippetPaths();

  /// @brief Returns all currently registered extra snippet files and directories.
  [[nodiscard]] static QStringList extraSnippetPaths();

  /// @brief Returns enabled snippets matching `prefix` for `filePath`'s detected language.
  [[nodiscard]] static QVector<SnippetTemplate> matchingSnippetsForFile(
      const QString& filePath,
      const QString& prefix,
      const QString& userSnippetsDir = QString(),
      const QString& workspaceRoot = QString());

  /// @brief Maps a file extension to `"cpp"`, `"fortran"`, `"lua"`, or empty string.
  [[nodiscard]] static QString languageKeyForFile(const QString& filePath);

  /// @brief Refreshes watched paths and emits `snippetsChanged()`.
  void reloadAndWatch(const QString& workspaceRoot = QString());

 signals:
  void snippetsChanged();

 private:
  void rebuildWatchList(const QString& workspaceRoot);

  QFileSystemWatcher* m_watcher = nullptr;
  QString m_watchedWorkspaceRoot;
};

}  // namespace gridlock::core::editor
