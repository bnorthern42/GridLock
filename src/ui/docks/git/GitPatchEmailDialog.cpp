/**
 * @file GitPatchEmailDialog.cpp
 * @brief Implementation of GitPatchEmailDialog for patch and mailing-list workflows.
 */

#include "GitPatchEmailDialog.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QStringList splitListField(const QString& raw, QChar sep) {
  QStringList out;
  for (const QString& part : raw.split(sep, Qt::SkipEmptyParts)) {
    const QString trimmed = part.trimmed();
    if (!trimmed.isEmpty()) out.append(trimmed);
  }
  return out;
}

QStringList pickExistingFiles(QWidget* parent,
                              const QString& title,
                              const QString& startDir,
                              const QString& filter) {
  QFileDialog dlg(parent, title, startDir, filter);
  dlg.setFileMode(QFileDialog::ExistingFiles);
  FileDialogHelper::configureFileDialog(&dlg, startDir);
  if (dlg.exec() == QDialog::Accepted) return dlg.selectedFiles();
  return {};
}

}  // namespace

GitPatchEmailDialog::GitPatchEmailDialog(const QString& repoRoot, int initialTab, QWidget* parent)
    : QDialog(parent), m_repoRoot(repoRoot.trimmed()) {
  setObjectName(QStringLiteral("GitPatchEmailDialog"));
  setWindowTitle(tr("Git Patches & Email Workflows"));

  if (QScreen* scr = screen()) {
    const QRect avail = scr->availableGeometry();
    resize((std::min)(840, avail.width() * 4 / 5), (std::min)(660, avail.height() * 4 / 5));
  } else {
    resize(780, 620);
  }

  m_service = new core::git::GitPatchEmailService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(8);

  auto* repoLbl = new QLabel(
      m_repoRoot.isEmpty() ? tr("Repository: (none open)")
                           : tr("Repository: %1").arg(m_repoRoot),
      this);
  repoLbl->setObjectName(QStringLiteral("gitPatchRepoLabel"));
  repoLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
  root->addWidget(repoLbl);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("gitPatchEmailTabs"));
  m_tabs->addTab(buildApplyMailboxPage(), tr("Apply && Mailbox"));
  m_tabs->addTab(buildFormatPullPage(), tr("Format Patch && Request-Pull"));
  m_tabs->addTab(buildEmailImapPage(), tr("Send Email && IMAP"));
  if (initialTab >= 0 && initialTab < m_tabs->count()) {
    m_tabs->setCurrentIndex(initialTab);
  }
  root->addWidget(m_tabs, 0);

  auto* previewHdr = new QLabel(tr("Preview & Command Output"), this);
  previewHdr->setObjectName(QStringLiteral("gitPatchPreviewHdr"));
  root->addWidget(previewHdr);

  m_previewPane = new QPlainTextEdit(this);
  m_previewPane->setObjectName(QStringLiteral("gitPatchPreviewPane"));
  m_previewPane->setReadOnly(true);
  m_previewPane->setPlaceholderText(tr("Patch previews, format-patch paths, request-pull summaries, and dry-run email transcripts appear here."));
  m_previewPane->setAccessibleName(tr("Patch and email output preview"));
  new GitDiffHighlighter(m_previewPane->document());
  root->addWidget(m_previewPane, 1);

  m_statusLabel = new QLabel(tr("Ready (send-email defaults to dry-run preview)."), this);
  m_statusLabel->setObjectName(QStringLiteral("gitPatchStatusLabel"));
  root->addWidget(m_statusLabel);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  buttons->setObjectName(QStringLiteral("gitPatchButtonBox"));
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(buttons);

  connect(m_service, &core::git::GitPatchEmailService::patchFormatted, this,
          [this](quint64, const QStringList& files, const core::git::GitPatchEmailResult& res) {
            if (!res.ok) {
              m_statusLabel->setText(tr("format-patch failed: %1").arg(res.errorMessage));
              m_previewPane->setPlainText(res.errorMessage);
              return;
            }
            m_statusLabel->setText(tr("Generated %1 patch file(s).").arg(files.size()));
            if (!files.isEmpty()) {
              m_emailPatchesEdit->setText(files.join(QStringLiteral("; ")));
              m_applyPatchesEdit->setText(files.join(QStringLiteral("; ")));
              loadFilePreview(files.first());
            } else {
              m_previewPane->setPlainText(tr("No patches generated for the selected range."));
            }
          });

  connect(m_service, &core::git::GitPatchEmailService::pullRequestReady, this,
          [this](quint64, const QString& summary, const core::git::GitPatchEmailResult& res) {
            if (!res.ok) {
              m_statusLabel->setText(tr("request-pull failed: %1").arg(res.errorMessage));
              m_previewPane->setPlainText(res.errorMessage);
              return;
            }
            m_statusLabel->setText(tr("Pull request summary generated."));
            m_previewPane->setPlainText(summary);
          });

  connect(m_service, &core::git::GitPatchEmailService::sendEmailAvailabilityReady, this,
          [this](quint64, bool avail, bool, const QString& detail,
                 const core::git::GitPatchEmailResult&) {
            m_statusLabel->setText(avail ? tr("git-send-email available.")
                                         : tr("git-send-email unavailable."));
            m_previewPane->setPlainText(detail);
          });

  connect(m_service, &core::git::GitPatchEmailService::imapSendAvailabilityReady, this,
          [this](quint64, bool avail, const QString& detail,
                 const core::git::GitPatchEmailResult&) {
            m_statusLabel->setText(avail ? tr("git-imap-send available.")
                                         : tr("git-imap-send unavailable."));
            m_previewPane->setPlainText(detail);
          });

  connect(m_service, &core::git::GitPatchEmailService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitPatchEmailResult& res) {
            if (op == QLatin1String("format-patch") || op == QLatin1String("request-pull") ||
                op == QLatin1String("send-email-check") || op == QLatin1String("imap-send-check")) {
              return;
            }
            if (res.ok) {
              m_statusLabel->setText(tr("%1 completed.").arg(op));
              const QString combined =
                  !res.stdoutText.trimmed().isEmpty()
                      ? res.stdoutText
                      : (!res.stderrText.isEmpty() ? res.stderrText
                                                   : tr("%1 succeeded with no output.").arg(op));
              m_previewPane->setPlainText(combined);
            } else {
              m_statusLabel->setText(tr("%1 failed: %2").arg(op, res.errorMessage));
              const QString body = res.stdoutText.isEmpty()
                                       ? res.errorMessage
                                       : (res.stdoutText + QStringLiteral("\n") + res.errorMessage);
              m_previewPane->setPlainText(body);
            }
          });

  reloadStyle();
  updateRepoActionStates();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
}

QWidget* GitPatchEmailDialog::buildApplyMailboxPage() {
  auto* page = new QWidget(this);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  auto* fileRow = new QHBoxLayout();
  fileRow->addWidget(new QLabel(tr("Patch / Mbox:"), page));
  m_applyPatchesEdit = new QLineEdit(page);
  m_applyPatchesEdit->setPlaceholderText(tr("Path(s) to .patch or .mbox files (semicolon-separated)"));
  m_applyPatchesEdit->setAccessibleName(tr("Patch or mailbox file paths"));
  auto* browseBtn = new QPushButton(tr("Browse..."), page);
  browseBtn->setAccessibleName(tr("Select patch or mailbox files"));
  connect(browseBtn, &QPushButton::clicked, this, [this]() {
    const QStringList files = pickExistingFiles(
        this, tr("Select Patch or Mailbox Files"), m_repoRoot,
        tr("Patch Files (*.patch *.diff *.mbox);;All Files (*)"));
    if (!files.isEmpty()) {
      m_applyPatchesEdit->setText(files.join(QStringLiteral("; ")));
      loadFilePreview(files.first());
    }
  });
  fileRow->addWidget(m_applyPatchesEdit, 1);
  fileRow->addWidget(browseBtn);
  lay->addLayout(fileRow);

  auto* optRow = new QHBoxLayout();
  m_applyCheckOnly = new QCheckBox(tr("Check only (--check)"), page);
  m_applyCheckOnly->setChecked(true);
  m_applyCached = new QCheckBox(tr("Index only (--cached)"), page);
  m_applyReverse = new QCheckBox(tr("Reverse (--reverse)"), page);
  m_applyThreeWay = new QCheckBox(tr("3-Way (--3way)"), page);
  m_applyThreeWay->setChecked(true);
  m_amSignOff = new QCheckBox(tr("Sign-off (--signoff)"), page);
  optRow->addWidget(m_applyCheckOnly);
  optRow->addWidget(m_applyCached);
  optRow->addWidget(m_applyReverse);
  optRow->addWidget(m_applyThreeWay);
  optRow->addWidget(m_amSignOff);
  optRow->addStretch(1);
  lay->addLayout(optRow);

  auto* actRow = new QHBoxLayout();
  auto* applyBtn = new QPushButton(tr("Run git apply"), page);
  applyBtn->setObjectName(QStringLiteral("gitPatchApplyBtn"));
  applyBtn->setAccessibleName(tr("Run git apply on selected patch"));
  connect(applyBtn, &QPushButton::clicked, this, &GitPatchEmailDialog::onApplyPatch);
  registerRepoActionButton(applyBtn);

  auto* amBtn = new QPushButton(tr("Apply Mailbox (git am)"), page);
  amBtn->setObjectName(QStringLiteral("gitPatchAmBtn"));
  amBtn->setAccessibleName(tr("Apply patch series with git am"));
  connect(amBtn, &QPushButton::clicked, this, &GitPatchEmailDialog::onApplyMailbox);
  registerRepoActionButton(amBtn);

  auto* contBtn = new QPushButton(tr("am --continue"), page);
  contBtn->setAccessibleName(tr("Continue git am session"));
  connect(contBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->amContinue(m_repoRoot);
  });
  registerRepoActionButton(contBtn);

  auto* skipBtn = new QPushButton(tr("am --skip"), page);
  skipBtn->setAccessibleName(tr("Skip current patch in git am"));
  connect(skipBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->amSkip(m_repoRoot);
  });
  registerRepoActionButton(skipBtn);

  auto* abortBtn = new QPushButton(tr("am --abort"), page);
  abortBtn->setAccessibleName(tr("Abort git am session"));
  connect(abortBtn, &QPushButton::clicked, this, [this]() {
    if (!m_repoRoot.isEmpty()) m_service->amAbort(m_repoRoot);
  });
  registerRepoActionButton(abortBtn);

  actRow->addWidget(applyBtn);
  actRow->addWidget(amBtn);
  actRow->addWidget(contBtn);
  actRow->addWidget(skipBtn);
  actRow->addWidget(abortBtn);
  actRow->addStretch(1);
  lay->addLayout(actRow);
  return page;
}

QWidget* GitPatchEmailDialog::buildFormatPullPage() {
  auto* page = new QWidget(this);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  auto* fmtBox = new QGroupBox(tr("Generate Patch Series (git format-patch)"), page);
  auto* fmtForm = new QFormLayout(fmtBox);
  m_formatRangeEdit = new QLineEdit(QStringLiteral("-1"), fmtBox);
  m_formatRangeEdit->setPlaceholderText(tr("-1 or origin/main..HEAD"));
  m_formatRangeEdit->setAccessibleName(tr("Commit range for format-patch"));
  fmtForm->addRow(tr("Range:"), m_formatRangeEdit);

  auto* outRow = new QHBoxLayout();
  m_formatOutDirEdit = new QLineEdit(
      m_repoRoot.isEmpty() ? QString() : QDir(m_repoRoot).filePath(QStringLiteral("patches")),
      fmtBox);
  m_formatOutDirEdit->setAccessibleName(tr("Output directory for generated patches"));
  auto* outBrowse = new QPushButton(tr("Browse..."), fmtBox);
  outBrowse->setAccessibleName(tr("Browse output directory for generated patches"));
  connect(outBrowse, &QPushButton::clicked, this, [this]() {
    const QString dir = FileDialogHelper::getExistingDirectory(
        this, tr("Select Patch Output Directory"), m_repoRoot);
    if (!dir.isEmpty()) m_formatOutDirEdit->setText(dir);
  });
  outRow->addWidget(m_formatOutDirEdit, 1);
  outRow->addWidget(outBrowse);
  fmtForm->addRow(tr("Output Dir:"), outRow);

  auto* fmtOpts = new QHBoxLayout();
  m_formatPrefixEdit = new QLineEdit(fmtBox);
  m_formatPrefixEdit->setPlaceholderText(tr("Optional subject prefix (e.g. RFC PATCH)"));
  m_formatPrefixEdit->setAccessibleName(tr("Subject prefix"));
  m_formatRerollSpin = new QSpinBox(fmtBox);
  m_formatRerollSpin->setRange(0, 99);
  m_formatRerollSpin->setPrefix(tr("v"));
  m_formatRerollSpin->setSpecialValueText(tr("None"));
  m_formatRerollSpin->setAccessibleName(tr("Patch series reroll version"));
  m_formatCoverCheck = new QCheckBox(tr("Cover letter"), fmtBox);
  auto* genBtn = new QPushButton(tr("Format Patches"), fmtBox);
  genBtn->setObjectName(QStringLiteral("gitPatchFormatBtn"));
  genBtn->setAccessibleName(tr("Generate patch files with git format-patch"));
  connect(genBtn, &QPushButton::clicked, this, &GitPatchEmailDialog::onFormatPatch);
  registerRepoActionButton(genBtn);
  fmtOpts->addWidget(m_formatPrefixEdit, 1);
  fmtOpts->addWidget(m_formatRerollSpin);
  fmtOpts->addWidget(m_formatCoverCheck);
  fmtOpts->addWidget(genBtn);
  fmtForm->addRow(tr("Options:"), fmtOpts);
  lay->addWidget(fmtBox);

  auto* rpBox = new QGroupBox(tr("Pull Request Summary (git request-pull)"), page);
  auto* rpRow = new QHBoxLayout(rpBox);
  m_rpStartEdit = new QLineEdit(QStringLiteral("HEAD~1"), rpBox);
  m_rpStartEdit->setPlaceholderText(tr("Start ref"));
  m_rpStartEdit->setAccessibleName(tr("Request-pull start ref"));
  m_rpUrlEdit = new QLineEdit(rpBox);
  m_rpUrlEdit->setPlaceholderText(tr("Public repo URL (e.g. https://example.org/repo.git)"));
  m_rpUrlEdit->setAccessibleName(tr("Request-pull public URL"));
  m_rpEndEdit = new QLineEdit(QStringLiteral("HEAD"), rpBox);
  m_rpEndEdit->setPlaceholderText(tr("End ref"));
  m_rpEndEdit->setAccessibleName(tr("Request-pull end ref"));
  auto* rpBtn = new QPushButton(tr("Request Pull"), rpBox);
  rpBtn->setObjectName(QStringLiteral("gitPatchRequestPullBtn"));
  rpBtn->setAccessibleName(tr("Generate git request-pull summary"));
  connect(rpBtn, &QPushButton::clicked, this, &GitPatchEmailDialog::onRequestPull);
  registerRepoActionButton(rpBtn);
  rpRow->addWidget(m_rpStartEdit);
  rpRow->addWidget(m_rpUrlEdit, 2);
  rpRow->addWidget(m_rpEndEdit);
  rpRow->addWidget(rpBtn);
  lay->addWidget(rpBox);
  return page;
}

QWidget* GitPatchEmailDialog::buildEmailImapPage() {
  auto* page = new QWidget(this);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  auto* form = new QFormLayout();
  auto* patchRow = new QHBoxLayout();
  m_emailPatchesEdit = new QLineEdit(page);
  m_emailPatchesEdit->setPlaceholderText(tr("Patch file(s) to send (semicolon-separated)"));
  m_emailPatchesEdit->setAccessibleName(tr("Email patch files"));
  auto* browseBtn = new QPushButton(tr("Browse..."), page);
  browseBtn->setAccessibleName(tr("Browse patch files to email"));
  connect(browseBtn, &QPushButton::clicked, this, [this]() {
    const QStringList files = pickExistingFiles(
        this, tr("Select Patch Files to Email"), m_repoRoot,
        tr("Patch Files (*.patch *.mbox);;All Files (*)"));
    if (!files.isEmpty()) {
      m_emailPatchesEdit->setText(files.join(QStringLiteral("; ")));
      loadFilePreview(files.first());
    }
  });
  patchRow->addWidget(m_emailPatchesEdit, 1);
  patchRow->addWidget(browseBtn);
  form->addRow(tr("Patches:"), patchRow);

  m_emailToEdit = new QLineEdit(page);
  m_emailToEdit->setPlaceholderText(tr("maintainer@example.org (comma-separated)"));
  m_emailToEdit->setAccessibleName(tr("To recipients"));
  form->addRow(tr("To:"), m_emailToEdit);

  m_emailCcEdit = new QLineEdit(page);
  m_emailCcEdit->setPlaceholderText(tr("list@example.org (optional, comma-separated)"));
  m_emailCcEdit->setAccessibleName(tr("Cc recipients"));
  form->addRow(tr("Cc:"), m_emailCcEdit);

  m_imapFolderEdit = new QLineEdit(page);
  m_imapFolderEdit->setPlaceholderText(tr("Optional IMAP drafts folder (for imap-send dry-run)"));
  m_imapFolderEdit->setAccessibleName(tr("IMAP folder"));
  form->addRow(tr("IMAP Folder:"), m_imapFolderEdit);
  lay->addLayout(form);

  auto* actRow = new QHBoxLayout();
  m_emailSmtpCheck = new QCheckBox(tr("Verify SMTP config"), page);
  m_emailSmtpCheck->setChecked(true);
  auto* checkEmailBtn = new QPushButton(tr("Check send-email"), page);
  checkEmailBtn->setAccessibleName(tr("Check git send-email availability"));
  connect(checkEmailBtn, &QPushButton::clicked, this,
          [this]() { m_service->checkSendEmailAvailability(m_repoRoot); });

  auto* dryRunBtn = new QPushButton(tr("Dry-Run Preview"), page);
  dryRunBtn->setAccessibleName(tr("Preview git send-email with --dry-run"));
  connect(dryRunBtn, &QPushButton::clicked, this, [this]() { onSendEmail(true); });
  registerRepoActionButton(dryRunBtn);

  auto* sendBtn = new QPushButton(tr("Send Emails..."), page);
  sendBtn->setAccessibleName(tr("Send patches with git send-email after confirmation"));
  connect(sendBtn, &QPushButton::clicked, this, [this]() { onSendEmail(false); });
  registerRepoActionButton(sendBtn);

  auto* imapCheckBtn = new QPushButton(tr("Check imap-send"), page);
  imapCheckBtn->setAccessibleName(tr("Check git imap-send availability"));
  connect(imapCheckBtn, &QPushButton::clicked, this,
          [this]() { m_service->imapSendCheck(m_repoRoot); });

  auto* imapDryBtn = new QPushButton(tr("IMAP Dry-Run"), page);
  imapDryBtn->setAccessibleName(tr("Run git imap-send dry-run check"));
  connect(imapDryBtn, &QPushButton::clicked, this, &GitPatchEmailDialog::onImapDryRun);
  registerRepoActionButton(imapDryBtn);

  actRow->addWidget(m_emailSmtpCheck);
  actRow->addWidget(checkEmailBtn);
  actRow->addWidget(dryRunBtn);
  actRow->addWidget(sendBtn);
  actRow->addWidget(imapCheckBtn);
  actRow->addWidget(imapDryBtn);
  actRow->addStretch(1);
  lay->addLayout(actRow);
  return page;
}

void GitPatchEmailDialog::onApplyPatch() {
  const QStringList paths = splitListField(m_applyPatchesEdit->text(), QLatin1Char(';'));
  if (paths.isEmpty() || m_repoRoot.isEmpty()) {
    m_statusLabel->setText(tr("Open a Git repository and select a patch file first."));
    return;
  }
  m_service->applyPatch(m_repoRoot, paths.first(), m_applyCheckOnly->isChecked(),
                        m_applyCached->isChecked(), m_applyReverse->isChecked(),
                        m_applyThreeWay->isChecked());
}

void GitPatchEmailDialog::onApplyMailbox() {
  const QStringList paths = splitListField(m_applyPatchesEdit->text(), QLatin1Char(';'));
  if (paths.isEmpty() || m_repoRoot.isEmpty()) {
    m_statusLabel->setText(tr("Open a Git repository and select patch or mbox files first."));
    return;
  }
  m_service->applyMailbox(m_repoRoot, paths, m_applyThreeWay->isChecked(),
                          m_amSignOff->isChecked());
}

void GitPatchEmailDialog::onFormatPatch() {
  if (m_repoRoot.isEmpty()) {
    m_statusLabel->setText(tr("Open a Git repository first."));
    return;
  }
  m_service->formatPatch(m_repoRoot, m_formatRangeEdit->text(), m_formatOutDirEdit->text(),
                         m_formatCoverCheck->isChecked(), m_formatRerollSpin->value(),
                         m_formatPrefixEdit->text());
}

void GitPatchEmailDialog::onRequestPull() {
  if (m_repoRoot.isEmpty()) {
    m_statusLabel->setText(tr("Open a Git repository first."));
    return;
  }
  m_service->requestPull(m_repoRoot, m_rpStartEdit->text(), m_rpUrlEdit->text(),
                         m_rpEndEdit->text());
}

void GitPatchEmailDialog::onSendEmail(bool dryRun) {
  const QStringList patches = splitListField(m_emailPatchesEdit->text(), QLatin1Char(';'));
  const QStringList to = splitListField(m_emailToEdit->text(), QLatin1Char(','));
  const QStringList cc = splitListField(m_emailCcEdit->text(), QLatin1Char(','));
  if (!dryRun) {
    const auto ans = QMessageBox::warning(
        this, tr("Confirm Sending Patch Emails"),
        tr("Send %1 patch file(s) via git send-email to:\n%2\n\nThis sends real email via your configured SMTP server.")
            .arg(patches.size())
            .arg(to.join(QStringLiteral(", "))),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) return;
  }
  m_service->sendEmail(m_repoRoot, patches, to, cc, dryRun, m_emailSmtpCheck->isChecked());
}

void GitPatchEmailDialog::onImapDryRun() {
  const QStringList patches = splitListField(m_emailPatchesEdit->text(), QLatin1Char(';'));
  if (patches.isEmpty()) {
    m_statusLabel->setText(tr("Select an mbox or patch file first."));
    return;
  }
  m_service->imapSendDryRun(m_repoRoot, patches.first(), m_imapFolderEdit->text());
}

void GitPatchEmailDialog::loadFilePreview(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return;
  const QByteArray bytes = f.read(256 * 1024);
  m_previewPane->setPlainText(QString::fromUtf8(bytes));
}

void GitPatchEmailDialog::registerRepoActionButton(QPushButton* btn) {
  constexpr qsizetype kMaxRepoButtons = 64;
  if (btn && m_repoActionButtons.size() < kMaxRepoButtons && !m_repoActionButtons.contains(btn)) {
    m_repoActionButtons.append(btn);
  }
}

void GitPatchEmailDialog::updateRepoActionStates() {
  const bool hasRepo = !m_repoRoot.isEmpty();
  const QString disabledTip = tr("Open a Git repository to run this command.");
  for (QPushButton* btn : m_repoActionButtons) {
    if (!btn) continue;
    btn->setEnabled(hasRepo);
    if (!hasRepo) btn->setToolTip(disabledTip);
    else if (btn->toolTip() == disabledTip) btn->setToolTip(QString());
  }
}

void GitPatchEmailDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const qreal baseCodePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 9.0;
  const QString uiPt = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString codePt = QString::number((std::max)(8.0, baseCodePt), 'f', 1);
  const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);

  if (m_previewPane) m_previewPane->setFont(codeF);

  setStyleSheet(QStringLiteral(
      "QDialog#GitPatchEmailDialog { background-color: %1; color: %2; font-family: %7; font-size: %9pt; }"
      "QDialog#GitPatchEmailDialog QGroupBox { border: 1px solid %4; border-radius: 3px; margin-top: 8px; padding-top: 6px; font-weight: 600; }"
      "QDialog#GitPatchEmailDialog QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; }"
      "QDialog#GitPatchEmailDialog QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 9px; min-height: %11px; font-family: %7; font-size: %9pt; font-weight: 600; }"
      "QDialog#GitPatchEmailDialog QPushButton:hover { background-color: %5; border-color: %6; }"
      "QDialog#GitPatchEmailDialog QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QDialog#GitPatchEmailDialog QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QDialog#GitPatchEmailDialog QPushButton:disabled { background-color: %12; color: %13; border-color: %4; }"
      "QDialog#GitPatchEmailDialog QLineEdit, QDialog#GitPatchEmailDialog QSpinBox { background-color: %14; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 2px 6px; min-height: %11px; font-family: %7; font-size: %9pt; }"
      "QDialog#GitPatchEmailDialog QLineEdit:focus, QDialog#GitPatchEmailDialog QSpinBox:focus { border: 1.5px solid %6; }"
      "QPlainTextEdit#gitPatchPreviewPane { background-color: %14; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; font-family: %8; font-size: %10pt; }"
      "QPlainTextEdit#gitPatchPreviewPane:focus { border: 1.5px solid %6; }"
      "QLabel#gitPatchStatusLabel { color: %15; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, uiStack, codeStack, uiPt)
                    .arg(codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
