/**
 * @file GitSetupConfigDialog.hpp
 * @brief Compact Qt6 Widgets dialog for Git Init, Clone, Config, Aliases, Credentials, Help, and Bug Report.
 */

#pragma once

#include "../../../core/git/GitRepoLocator.hpp"
#include "../../../core/git/GitSetupConfigService.hpp"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class GitSetupConfigDialog
 * @brief Compact dialog exposing Git Init/Clone with live progress, local/global/system Config & Aliases,
 *        Credential Helpers inspection, Git Help lookup, and Bug Report / Diagnose export.
 */
class GitSetupConfigDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit GitSetupConfigDialog(const QString& repoRoot,
                                int initialPage = 0,
                                QWidget* parent = nullptr);
  ~GitSetupConfigDialog() override = default;

  void setRepositoryRoot(const QString& repoRoot);
  void selectPage(int index);
  void reloadStyle();

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] core::git::GitSetupConfigService* service() const noexcept { return m_service; }

  /** @brief Validates a proposed `git clone` destination for existing repo or non-empty collisions. */
  [[nodiscard]] static core::git::CloneDestinationCheck validateCloneDestination(
      const QString& destPath, const QString& repoUrl = QString());

 signals:
  void repositoryReady(const QString& repoPath);

 private:
  void buildInitClonePage(QWidget* page);
  void buildConfigAliasesPage(QWidget* page);
  void buildCredentialsDiagPage(QWidget* page);
  void refreshConfigAndAliases();
  void refreshCredentials();
  void updateInitButtonState();
  void triggerCloneWithValidation();
  [[nodiscard]] core::git::GitConfigScope selectedScope() const;

  QString m_repoRoot;
  core::git::GitSetupConfigService* m_service = nullptr;
  QTabWidget* m_tabs = nullptr;
  QLabel* m_statusLabel = nullptr;

  // Page 0: Init & Clone
  QLineEdit* m_initPathEdit = nullptr;
  QLineEdit* m_initBranchEdit = nullptr;
  QCheckBox* m_initBareCheck = nullptr;
  QPushButton* m_initRunBtn = nullptr;
  QLineEdit* m_cloneUrlEdit = nullptr;
  QLineEdit* m_cloneDestEdit = nullptr;
  QLineEdit* m_cloneBranchEdit = nullptr;
  QSpinBox* m_cloneDepthSpin = nullptr;
  QCheckBox* m_cloneRecursiveCheck = nullptr;
  QPlainTextEdit* m_progressLog = nullptr;

  // Page 1: Config & Aliases
  QComboBox* m_scopeCombo = nullptr;
  QTableWidget* m_configTable = nullptr;
  QLineEdit* m_cfgKeyEdit = nullptr;
  QLineEdit* m_cfgValEdit = nullptr;
  QTableWidget* m_aliasTable = nullptr;
  QLineEdit* m_aliasNameEdit = nullptr;
  QLineEdit* m_aliasCmdEdit = nullptr;

  // Page 2: Credentials & Diagnostics
  QTableWidget* m_credTable = nullptr;
  QCheckBox* m_diagnoseCheck = nullptr;
  QComboBox* m_helpTopicCombo = nullptr;
  QPlainTextEdit* m_diagOutput = nullptr;
};

}  // namespace gridlock::ui
