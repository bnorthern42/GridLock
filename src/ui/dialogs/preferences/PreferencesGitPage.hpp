/**
 * @file PreferencesGitPage.hpp
 * @brief PreferencesDialog Git page managing VCS settings and local `.git/info/exclude` patterns.
 */

#pragma once

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class PreferencesGitPage
 * @brief Settings page for Git/VCS preferences and local per-repository `.git/info/exclude`
 *        pattern management without ever touching tracked `.gitignore` files.
 */
class PreferencesGitPage final : public QWidget {
  Q_OBJECT

 public:
  explicit PreferencesGitPage(const QString& activeWorkspaceDir = QString(),
                              QWidget* parent = nullptr);

  /** @brief Resolves `<gitDir>/info/exclude` for @p workspaceDir (supporting `.git` dir or gitdir file). */
  [[nodiscard]] static QString resolveGitInfoExcludePath(const QString& workspaceDir);

  /** @brief Extracts GridLock-managed patterns from a `.git/info/exclude` file's contents. */
  [[nodiscard]] static QStringList parseManagedExcludePatterns(const QString& fileContent);

  /**
   * @brief Merges @p desiredPatterns into existing `.git/info/exclude` contents while preserving
   *        all unrelated lines and comments, avoiding duplicate patterns, and emitting LF endings.
   */
  [[nodiscard]] static QString mergeExcludeFileContent(const QString& existingContent,
                                                       const QStringList& desiredPatterns);

  /** @brief Writes @p patterns to `<gitDir>/info/exclude` (creating `info/` if missing). */
  static bool writeExcludePatternsToRepo(const QString& workspaceDir,
                                         const QStringList& patterns,
                                         QString* outError = nullptr,
                                         QString* outExcludePath = nullptr);

  /** @brief Updates the target workspace directory used for `.git/info/exclude` detection. */
  void setActiveWorkspaceDirectory(const QString& workspaceDir);
  [[nodiscard]] QString resolvedExcludeFilePath() const { return m_excludeFilePath; }

  [[nodiscard]] bool showVcsStatusBadge() const;
  [[nodiscard]] QString vcsExecutablePath() const;
  [[nodiscard]] QStringList localExcludePatterns() const;

  void addExcludePattern(const QString& rawPattern);
  void removeSelectedPatterns();
  bool applyExcludesToCurrentRepo();

  void loadFromSettings();
  void applySettings();
  void reloadStyle();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void refreshRepoStateUi();
  void updateRemoveButtonState();
  void setPatternList(const QStringList& patterns);

  QString m_workspaceDir;
  QString m_excludeFilePath;

  QCheckBox* m_showVcsBadgeCheck = nullptr;
  QLineEdit* m_vcsExecutableEdit = nullptr;
  QPushButton* m_vcsBrowseBtn = nullptr;

  QLabel* m_excludePathLabel = nullptr;
  QLineEdit* m_patternEdit = nullptr;
  QPushButton* m_addPatternBtn = nullptr;
  QListWidget* m_patternList = nullptr;
  QPushButton* m_removePatternBtn = nullptr;
  QPushButton* m_applyToRepoBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
