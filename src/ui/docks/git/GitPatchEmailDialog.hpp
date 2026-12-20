/**
 * @file GitPatchEmailDialog.hpp
 * @brief Compact Qt6 Widgets dialog for Git patch and mailing-list workflows
 *        (apply, format-patch, am, request-pull, send-email, imap-send).
 */

#pragma once

#include "../../../core/git/GitPatchEmailService.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;
class QTabWidget;

namespace gridlock::ui {

/**
 * @class GitPatchEmailDialog
 * @brief Non-blocking dialog providing Apply/Mailbox, Format-Patch/Request-Pull, and Send-Email/IMAP tabs
 *        with a code-font preview pane and explicit confirmation before real email dispatch.
 */
class GitPatchEmailDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit GitPatchEmailDialog(const QString& repoRoot,
                               int initialTab = 0,
                               QWidget* parent = nullptr);
  ~GitPatchEmailDialog() override = default;

  void reloadStyle();

  [[nodiscard]] QTabWidget* tabWidget() const noexcept { return m_tabs; }
  [[nodiscard]] QPlainTextEdit* previewPane() const noexcept { return m_previewPane; }
  [[nodiscard]] core::git::GitPatchEmailService* service() const noexcept { return m_service; }

 private:
  QWidget* buildApplyMailboxPage();
  QWidget* buildFormatPullPage();
  QWidget* buildEmailImapPage();

  void onApplyPatch();
  void onApplyMailbox();
  void onFormatPatch();
  void onRequestPull();
  void onSendEmail(bool dryRun);
  void onImapDryRun();
  void loadFilePreview(const QString& path);
  void registerRepoActionButton(QPushButton* btn);
  void updateRepoActionStates();

  QString m_repoRoot;
  core::git::GitPatchEmailService* m_service = nullptr;
  QVector<QPushButton*> m_repoActionButtons;

  QTabWidget* m_tabs = nullptr;
  QPlainTextEdit* m_previewPane = nullptr;
  QLabel* m_statusLabel = nullptr;

  // Tab 0: Apply & Mailbox
  QLineEdit* m_applyPatchesEdit = nullptr;
  QCheckBox* m_applyCheckOnly = nullptr;
  QCheckBox* m_applyCached = nullptr;
  QCheckBox* m_applyReverse = nullptr;
  QCheckBox* m_applyThreeWay = nullptr;
  QCheckBox* m_amSignOff = nullptr;

  // Tab 1: Format Patch & Request-Pull
  QLineEdit* m_formatRangeEdit = nullptr;
  QLineEdit* m_formatOutDirEdit = nullptr;
  QLineEdit* m_formatPrefixEdit = nullptr;
  QSpinBox* m_formatRerollSpin = nullptr;
  QCheckBox* m_formatCoverCheck = nullptr;
  QLineEdit* m_rpStartEdit = nullptr;
  QLineEdit* m_rpUrlEdit = nullptr;
  QLineEdit* m_rpEndEdit = nullptr;

  // Tab 2: Send Email & IMAP
  QLineEdit* m_emailPatchesEdit = nullptr;
  QLineEdit* m_emailToEdit = nullptr;
  QLineEdit* m_emailCcEdit = nullptr;
  QCheckBox* m_emailSmtpCheck = nullptr;
  QLineEdit* m_imapFolderEdit = nullptr;
};

}  // namespace gridlock::ui
