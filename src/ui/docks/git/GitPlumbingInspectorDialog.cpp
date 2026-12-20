/**
 * @file GitPlumbingInspectorDialog.cpp
 * @brief Implementation of GitPlumbingInspectorDialog and dynamic Git command catalog.
 */

#include "GitPlumbingInspectorDialog.hpp"
#include "GitDiffHighlighter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QStringList splitPathArgs(const QString& raw) {
  QString normalized = raw;
  normalized.replace(QLatin1Char(','), QLatin1Char(' '));
  return normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

}  // namespace

GitPlumbingInspectorDialog::GitPlumbingInspectorDialog(const QString& repoRoot,
                                                       int initialTab,
                                                       QWidget* parent)
    : QDialog(parent), m_repoRoot(repoRoot.trimmed()) {
  setObjectName(QStringLiteral("GitPlumbingInspectorDialog"));
  setWindowTitle(tr("Git Plumbing Inspector & Command Catalog"));

  if (QScreen* scr = screen()) {
    const QRect avail = scr->availableGeometry();
    resize((std::min)(900, avail.width() * 4 / 5), (std::min)(680, avail.height() * 4 / 5));
  } else {
    resize(840, 640);
  }

  m_service = new core::git::GitPlumbingService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(8);

  auto* headerRow = new QHBoxLayout();
  m_repoLabel = new QLabel(
      m_repoRoot.isEmpty() ? tr("Repository: (none open)")
                           : tr("Repository: %1").arg(m_repoRoot),
      this);
  m_repoLabel->setObjectName(QStringLiteral("gitPlumbingRepoLabel"));
  m_repoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

  m_exitBadge = new QLabel(tr("Exit: -"), this);
  m_exitBadge->setObjectName(QStringLiteral("gitPlumbingExitBadge"));
  m_exitBadge->setAccessibleName(tr("Last Git command exit code"));

  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("gitPlumbingCancelBtn"));
  m_cancelBtn->setAccessibleName(tr("Cancel running Git command"));
  m_cancelBtn->setEnabled(false);
  connect(m_cancelBtn, &QPushButton::clicked, this, [this]() {
    m_service->cancelAll();
    m_cancelBtn->setEnabled(false);
    m_statusLabel->setText(tr("Cancelled active Git command."));
  });

  headerRow->addWidget(m_repoLabel, 1);
  headerRow->addWidget(m_exitBadge);
  headerRow->addWidget(m_cancelBtn);
  root->addLayout(headerRow);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("gitPlumbingTabs"));
  m_tabs->addTab(buildPlumbingPage(), tr("Plumbing Inspector"));
  m_tabs->addTab(buildCatalogRunnerPage(), tr("Command Catalog && Runner"));
  root->addWidget(m_tabs, 1);

  auto* outHdr = new QLabel(tr("Command Output"), this);
  outHdr->setObjectName(QStringLiteral("gitPlumbingOutputHdr"));
  root->addWidget(outHdr);

  m_outputView = new QPlainTextEdit(this);
  m_outputView->setObjectName(QStringLiteral("gitPlumbingOutputView"));
  m_outputView->setReadOnly(true);
  m_outputView->setPlaceholderText(
      tr("Typed plumbing inspection output, command help, and safe argument-array execution transcripts appear here."));
  m_outputView->setAccessibleName(tr("Git plumbing command output"));
  new GitDiffHighlighter(m_outputView->document());
  root->addWidget(m_outputView, 1);

  m_statusLabel = new QLabel(tr("Ready (zero-shell argument-array execution)."), this);
  m_statusLabel->setObjectName(QStringLiteral("gitPlumbingStatusLabel"));
  root->addWidget(m_statusLabel);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  buttons->setObjectName(QStringLiteral("gitPlumbingButtonBox"));
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(buttons);

  connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
    if (idx == 1 && !m_catalogLoaded) {
      m_catalogLoaded = true;
      m_service->discoverCommands(m_repoRoot, false);
    }
  });

  connect(m_service, &core::git::GitPlumbingService::commandsDiscovered, this,
          [this](quint64, const QVector<core::git::GitCommandCatalogEntry>& cmds,
                 const core::git::GitPlumbingResult& res) {
            if (!res.ok) {
              m_statusLabel->setText(tr("Command discovery failed: %1").arg(res.errorMessage));
              return;
            }
            m_allCommands = cmds;
            applyCatalogFilter();
            m_statusLabel->setText(tr("Discovered %1 installed Git commands.").arg(cmds.size()));
          });

  connect(m_service, &core::git::GitPlumbingService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitPlumbingResult& res) {
            m_cancelBtn->setEnabled(m_service->activeRequestCount() > 0);
            if (op == QLatin1String("list-cmds")) return;
            updateExitBadge(res.ok, res.exitCode);
            const QString header =
                res.args.isEmpty() ? QStringLiteral("git %1").arg(op)
                                   : QStringLiteral("git %1").arg(res.args.join(QLatin1Char(' ')));
            QString body;
            if (!res.stdoutText.isEmpty()) body += res.stdoutText;
            if (!res.stderrText.isEmpty()) {
              if (!body.isEmpty() && !body.endsWith(QLatin1Char('\n'))) body += QLatin1Char('\n');
              body += QStringLiteral("[stderr]\n") + res.stderrText;
            }
            if (body.trimmed().isEmpty()) {
              body = res.ok ? tr("(completed with empty output)") : res.errorMessage;
            }
            m_outputView->setPlainText(body);
            m_statusLabel->setText(res.ok ? tr("%1 succeeded (exit %2).").arg(header).arg(res.exitCode)
                                          : tr("%1 failed (exit %2).").arg(header).arg(res.exitCode));
          });

  reloadStyle();
  updateRepoActionStates();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });

  selectTab(initialTab, initialTab == 1);
}

QWidget* GitPlumbingInspectorDialog::buildPlumbingPage() {
  auto* page = new QWidget(this);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  // 1. Object / Revision inspection
  auto* objBox = new QGroupBox(tr("Object, Tree & Signature Inspection"), page);
  auto* objLay = new QVBoxLayout(objBox);
  auto* revRow = new QHBoxLayout();
  revRow->addWidget(new QLabel(tr("Object / Rev:"), objBox));
  m_revEdit = new QLineEdit(QStringLiteral("HEAD"), objBox);
  m_revEdit->setPlaceholderText(tr("HEAD, commit hash, tag, or treeish"));
  m_revEdit->setAccessibleName(tr("Git object or revision"));
  m_lsTreeRecursive = new QCheckBox(tr("Recursive ls-tree"), objBox);
  revRow->addWidget(m_revEdit, 1);
  revRow->addWidget(m_lsTreeRecursive);
  objLay->addLayout(revRow);

  auto* objBtns = new QHBoxLayout();
  auto addObjBtn = [&](const QString& label, const QString& acc, std::function<void()> fn) {
    auto* btn = new QPushButton(label, objBox);
    btn->setAccessibleName(acc);
    connect(btn, &QPushButton::clicked, this, [this, fn = std::move(fn)]() {
      if (m_repoRoot.isEmpty()) {
        m_statusLabel->setText(tr("Open a Git repository first."));
        return;
      }
      m_cancelBtn->setEnabled(true);
      fn();
    });
    registerRepoActionButton(btn);
    objBtns->addWidget(btn);
  };
  addObjBtn(tr("cat-file -p"), tr("Pretty-print object with git cat-file -p"),
            [this]() { m_service->catFile(m_repoRoot, m_revEdit->text(), true); });
  addObjBtn(tr("cat-file -t"), tr("Show object type with git cat-file -t"), [this]() {
    m_service->catFile(m_repoRoot, m_revEdit->text(), core::git::GitCatFileMode::Type);
  });
  addObjBtn(tr("cat-file -s"), tr("Show object size with git cat-file -s"), [this]() {
    m_service->catFile(m_repoRoot, m_revEdit->text(), core::git::GitCatFileMode::Size);
  });
  addObjBtn(tr("rev-parse"), tr("Resolve revision hash with git rev-parse"),
            [this]() { m_service->revParse(m_repoRoot, m_revEdit->text()); });
  addObjBtn(tr("ls-tree"), tr("List tree entries with git ls-tree"), [this]() {
    m_service->lsTree(m_repoRoot, m_revEdit->text(), m_lsTreeRecursive->isChecked());
  });
  addObjBtn(tr("verify-commit"), tr("Verify commit GPG signature"),
            [this]() { m_service->verifyCommit(m_repoRoot, m_revEdit->text()); });
  addObjBtn(tr("verify-tag"), tr("Verify tag GPG signature"),
            [this]() { m_service->verifyTag(m_repoRoot, m_revEdit->text()); });
  objBtns->addStretch(1);
  objLay->addLayout(objBtns);
  lay->addWidget(objBox);

  // 2. Ignore / Attributes / Index files
  auto* pathBox = new QGroupBox(tr("Ignore Rules, Attributes & Index"), page);
  auto* pathLay = new QVBoxLayout(pathBox);
  auto* pathRow = new QHBoxLayout();
  pathRow->addWidget(new QLabel(tr("Path(s):"), pathBox));
  m_pathsEdit = new QLineEdit(pathBox);
  m_pathsEdit->setPlaceholderText(tr("Space- or comma-separated repository paths"));
  m_pathsEdit->setAccessibleName(tr("Paths for check-ignore or check-attr"));
  pathRow->addWidget(m_pathsEdit, 2);
  pathRow->addWidget(new QLabel(tr("Attr:"), pathBox));
  m_attrEdit = new QLineEdit(QStringLiteral("--all"), pathBox);
  m_attrEdit->setAccessibleName(tr("Git attribute name for check-attr"));
  pathRow->addWidget(m_attrEdit, 1);
  pathLay->addLayout(pathRow);

  auto* pathBtns = new QHBoxLayout();
  auto* ignoreBtn = new QPushButton(tr("check-ignore -v"), pathBox);
  ignoreBtn->setAccessibleName(tr("Inspect gitignore matching rules"));
  connect(ignoreBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->checkIgnore(m_repoRoot, splitPathArgs(m_pathsEdit->text()));
  });
  registerRepoActionButton(ignoreBtn);
  auto* attrBtn = new QPushButton(tr("check-attr"), pathBox);
  attrBtn->setAccessibleName(tr("Inspect gitattributes for paths"));
  connect(attrBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->checkAttr(m_repoRoot, m_attrEdit->text(), splitPathArgs(m_pathsEdit->text()));
  });
  registerRepoActionButton(attrBtn);
  auto* lsFilesBtn = new QPushButton(tr("ls-files"), pathBox);
  lsFilesBtn->setAccessibleName(tr("List tracked index files with git ls-files"));
  connect(lsFilesBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->lsFiles(m_repoRoot, {QStringLiteral("--stage")});
  });
  registerRepoActionButton(lsFilesBtn);
  pathBtns->addWidget(ignoreBtn);
  pathBtns->addWidget(attrBtn);
  pathBtns->addWidget(lsFilesBtn);
  pathBtns->addStretch(1);
  pathLay->addLayout(pathBtns);
  lay->addWidget(pathBox);

  // 3. References & Rev-List
  auto* refBox = new QGroupBox(tr("References & Commit Graph"), page);
  auto* refRow = new QHBoxLayout(refBox);
  m_refFormatEdit = new QLineEdit(refBox);
  m_refFormatEdit->setPlaceholderText(tr("Optional for-each-ref format (e.g. %(refname:short) %(objectname:short))"));
  m_refFormatEdit->setAccessibleName(tr("for-each-ref format string"));
  auto* forEachBtn = new QPushButton(tr("for-each-ref"), refBox);
  forEachBtn->setAccessibleName(tr("List repository references with git for-each-ref"));
  connect(forEachBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->forEachRef(m_repoRoot, m_refFormatEdit->text());
  });
  registerRepoActionButton(forEachBtn);
  auto* showRefBtn = new QPushButton(tr("show-ref"), refBox);
  showRefBtn->setAccessibleName(tr("Show all repository references with git show-ref"));
  connect(showRefBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->showRef(m_repoRoot);
  });
  registerRepoActionButton(showRefBtn);
  auto* symRefBtn = new QPushButton(tr("symbolic-ref HEAD"), refBox);
  symRefBtn->setAccessibleName(tr("Inspect symbolic HEAD reference"));
  connect(symRefBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->symbolicRef(m_repoRoot, QStringLiteral("HEAD"));
  });
  registerRepoActionButton(symRefBtn);
  auto* revListBtn = new QPushButton(tr("rev-list -n 20"), refBox);
  revListBtn->setAccessibleName(tr("List recent 20 commits with git rev-list"));
  connect(revListBtn, &QPushButton::clicked, this, [this]() {
    if (m_repoRoot.isEmpty()) return;
    m_cancelBtn->setEnabled(true);
    m_service->revList(m_repoRoot, {QStringLiteral("-n"), QStringLiteral("20"),
                                    QStringLiteral("--oneline"), m_revEdit->text().trimmed().isEmpty()
                                                                     ? QStringLiteral("HEAD")
                                                                     : m_revEdit->text().trimmed()});
  });
  registerRepoActionButton(revListBtn);
  refRow->addWidget(m_refFormatEdit, 1);
  refRow->addWidget(forEachBtn);
  refRow->addWidget(showRefBtn);
  refRow->addWidget(symRefBtn);
  refRow->addWidget(revListBtn);
  lay->addWidget(refBox);
  lay->addStretch(1);
  return page;
}

QWidget* GitPlumbingInspectorDialog::buildCatalogRunnerPage() {
  auto* page = new QWidget(this);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(8, 8, 8, 8);
  lay->setSpacing(6);

  auto* filterRow = new QHBoxLayout();
  filterRow->addWidget(new QLabel(tr("Filter Commands:"), page));
  m_filterEdit = new QLineEdit(page);
  m_filterEdit->setPlaceholderText(tr("Search installed Git main, extra, and plumbing commands..."));
  m_filterEdit->setAccessibleName(tr("Filter Git command catalog"));
  connect(m_filterEdit, &QLineEdit::textChanged, this, &GitPlumbingInspectorDialog::applyCatalogFilter);
  auto* refreshBtn = new QPushButton(tr("Refresh"), page);
  refreshBtn->setAccessibleName(tr("Refresh installed Git command list"));
  connect(refreshBtn, &QPushButton::clicked, this, [this]() {
    m_catalogLoaded = true;
    m_service->discoverCommands(m_repoRoot, true);
  });
  filterRow->addWidget(m_filterEdit, 1);
  filterRow->addWidget(refreshBtn);
  lay->addLayout(filterRow);

  m_catalogTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("Loading installed Git commands..."); }, page);
  m_catalogTable->setObjectName(QStringLiteral("gitCommandCatalogTable"));
  m_catalogTable->setColumnCount(2);
  m_catalogTable->setHorizontalHeaderLabels({tr("Command"), tr("Description")});
  m_catalogTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_catalogTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_catalogTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_catalogTable->setAlternatingRowColors(true);
  m_catalogTable->verticalHeader()->setVisible(false);
  m_catalogTable->horizontalHeader()->setStretchLastSection(true);
  m_catalogTable->setAccessibleName(tr("Installed Git commands table"));
  connect(m_catalogTable, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (auto* item = m_catalogTable->item(row, 0)) {
      m_cmdInput->setText(item->text() + QStringLiteral(" "));
      m_cmdInput->setFocus();
    }
  });
  connect(m_catalogTable, &QTableWidget::cellClicked, this, [this](int row, int) {
    if (auto* item = m_catalogTable->item(row, 0)) {
      if (m_cmdInput->text().trimmed().isEmpty()) {
        m_cmdInput->setText(item->text());
      }
    }
  });
  lay->addWidget(m_catalogTable, 1);

  auto* runRow = new QHBoxLayout();
  runRow->addWidget(new QLabel(tr("git"), page));
  m_cmdInput = new QLineEdit(page);
  m_cmdInput->setObjectName(QStringLiteral("gitPlumbingCmdInput"));
  m_cmdInput->setPlaceholderText(tr("Arguments (e.g. rev-parse --short HEAD or ls-tree -r HEAD)"));
  m_cmdInput->setAccessibleName(tr("Git command arguments (no shell)"));
  connect(m_cmdInput, &QLineEdit::returnPressed, this,
          &GitPlumbingInspectorDialog::onRunCustomCommand);

  auto* runBtn = new QPushButton(tr("Run"), page);
  runBtn->setObjectName(QStringLiteral("gitPlumbingRunBtn"));
  runBtn->setAccessibleName(tr("Run Git command directly via argument array"));
  connect(runBtn, &QPushButton::clicked, this, &GitPlumbingInspectorDialog::onRunCustomCommand);
  registerRepoActionButton(runBtn);

  auto* helpBtn = new QPushButton(tr("Help (-h)"), page);
  helpBtn->setObjectName(QStringLiteral("gitPlumbingHelpBtn"));
  helpBtn->setAccessibleName(tr("Show usage help for the selected Git command"));
  connect(helpBtn, &QPushButton::clicked, this, &GitPlumbingInspectorDialog::onFetchHelp);

  runRow->addWidget(m_cmdInput, 1);
  runRow->addWidget(runBtn);
  runRow->addWidget(helpBtn);
  lay->addLayout(runRow);
  return page;
}

void GitPlumbingInspectorDialog::setRepositoryRoot(const QString& repoRoot) {
  m_repoRoot = repoRoot.trimmed();
  if (m_repoLabel) {
    m_repoLabel->setText(m_repoRoot.isEmpty() ? tr("Repository: (none open)")
                                              : tr("Repository: %1").arg(m_repoRoot));
  }
  updateRepoActionStates();
}

void GitPlumbingInspectorDialog::registerRepoActionButton(QPushButton* btn) {
  constexpr qsizetype kMaxRepoButtons = 64;
  if (btn && m_repoActionButtons.size() < kMaxRepoButtons && !m_repoActionButtons.contains(btn)) {
    m_repoActionButtons.append(btn);
  }
}

void GitPlumbingInspectorDialog::updateRepoActionStates() {
  const bool hasRepo = !m_repoRoot.isEmpty();
  const QString disabledTip = tr("Open a Git repository to run this command.");
  for (QPushButton* btn : m_repoActionButtons) {
    if (!btn) continue;
    btn->setEnabled(hasRepo);
    if (!hasRepo) btn->setToolTip(disabledTip);
    else if (btn->toolTip() == disabledTip) btn->setToolTip(QString());
  }
}

void GitPlumbingInspectorDialog::selectTab(int tabIndex, bool focusRunner) {
  if (!m_tabs) return;
  if (tabIndex >= 0 && tabIndex < m_tabs->count()) {
    m_tabs->setCurrentIndex(tabIndex);
  }
  if (tabIndex == 1 && !m_catalogLoaded) {
    m_catalogLoaded = true;
    m_service->discoverCommands(m_repoRoot, false);
  }
  if (focusRunner && m_cmdInput) {
    m_cmdInput->setFocus();
  }
}

void GitPlumbingInspectorDialog::applyCatalogFilter() {
  if (!m_catalogTable) return;
  const QString needle = m_filterEdit ? m_filterEdit->text().trimmed().toLower() : QString();
  m_catalogTable->setRowCount(0);
  for (const auto& entry : m_allCommands) {
    if (!needle.isEmpty() && !entry.name.toLower().contains(needle) &&
        !entry.description.toLower().contains(needle)) {
      continue;
    }
    const int row = m_catalogTable->rowCount();
    m_catalogTable->insertRow(row);
    m_catalogTable->setItem(row, 0, new QTableWidgetItem(entry.name));
    m_catalogTable->setItem(row, 1, new QTableWidgetItem(entry.description));
  }
  m_catalogTable->resizeColumnToContents(0);
}

void GitPlumbingInspectorDialog::updateExitBadge(bool ok, int exitCode) {
  if (!m_exitBadge) return;
  const auto pal = core::ThemeManager::activePalette();
  const QString bg = ok ? pal.accentHex : pal.errorHex;
  const QString fg = ok ? pal.accentTextHex : pal.contrastTextFor(pal.errorHex);
  m_exitBadge->setText(tr("Exit: %1").arg(exitCode));
  m_exitBadge->setStyleSheet(
      QStringLiteral("QLabel#gitPlumbingExitBadge { background-color: %1; color: %2; "
                     "border-radius: 3px; padding: 2px 8px; font-weight: 600; }")
          .arg(bg, fg));
}

void GitPlumbingInspectorDialog::onRunCustomCommand() {
  const QString line = m_cmdInput ? m_cmdInput->text().trimmed() : QString();
  if (line.isEmpty()) {
    m_statusLabel->setText(tr("Enter Git arguments to execute."));
    return;
  }
  m_cancelBtn->setEnabled(true);
  m_service->runCommandLine(m_repoRoot, line);
}

void GitPlumbingInspectorDialog::onFetchHelp() {
  QString cmd;
  if (m_cmdInput) {
    const QStringList tokens = core::git::GitPlumbingService::tokenizeArguments(m_cmdInput->text());
    if (!tokens.isEmpty()) {
      cmd = (tokens.first() == QLatin1String("git") && tokens.size() > 1) ? tokens[1] : tokens[0];
    }
  }
  if (cmd.isEmpty() && m_catalogTable && m_catalogTable->currentRow() >= 0) {
    if (auto* item = m_catalogTable->item(m_catalogTable->currentRow(), 0)) {
      cmd = item->text().trimmed();
    }
  }
  if (cmd.isEmpty()) {
    m_statusLabel->setText(tr("Select a command or type a command name first."));
    return;
  }
  m_cancelBtn->setEnabled(true);
  m_service->fetchCommandHelp(m_repoRoot, cmd);
}

void GitPlumbingInspectorDialog::reloadStyle() {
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

  if (m_outputView) m_outputView->setFont(codeF);
  if (m_catalogTable) m_catalogTable->verticalHeader()->setDefaultSectionSize(ctrlH);

  setStyleSheet(QStringLiteral(
      "QDialog#GitPlumbingInspectorDialog { background-color: %1; color: %2; font-family: %7; font-size: %9pt; }"
      "QDialog#GitPlumbingInspectorDialog QGroupBox { border: 1px solid %4; border-radius: 3px; margin-top: 8px; padding-top: 6px; font-weight: 600; }"
      "QDialog#GitPlumbingInspectorDialog QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; }"
      "QDialog#GitPlumbingInspectorDialog QPushButton { background-color: %3; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; padding: 2px 9px; min-height: %11px; font-family: %7; font-size: %9pt; font-weight: 600; }"
      "QDialog#GitPlumbingInspectorDialog QPushButton:hover { background-color: %5; border-color: %6; }"
      "QDialog#GitPlumbingInspectorDialog QPushButton:pressed { background-color: %4; border-color: %6; }"
      "QDialog#GitPlumbingInspectorDialog QPushButton:focus { border: 1.5px solid %6; outline: none; }"
      "QDialog#GitPlumbingInspectorDialog QPushButton:disabled { background-color: %12; color: %13; border-color: %4; }"
      "QDialog#GitPlumbingInspectorDialog QLineEdit { background-color: %14; color: %2; "
      "  border: 1px solid %4; border-radius: 3px; padding: 2px 6px; min-height: %11px; font-family: %7; font-size: %9pt; }"
      "QDialog#GitPlumbingInspectorDialog QLineEdit:focus { border: 1.5px solid %6; }"
      "QTableWidget#gitCommandCatalogTable { background-color: %1; alternate-background-color: %3; color: %2; "
      "  border: 1px solid %4; font-family: %8; font-size: %10pt; }"
      "QTableWidget#gitCommandCatalogTable:focus { border: 1.5px solid %6; }"
      "QPlainTextEdit#gitPlumbingOutputView { background-color: %14; color: %2; border: 1px solid %4; "
      "  border-radius: 3px; font-family: %8; font-size: %10pt; }"
      "QPlainTextEdit#gitPlumbingOutputView:focus { border: 1.5px solid %6; }"
      "QLabel#gitPlumbingStatusLabel { color: %15; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, uiStack, codeStack, uiPt)
                    .arg(codePt)
                    .arg(ctrlH)
                    .arg(pal.disabledBgHex, pal.disabledTextHex, pal.inputHex, pal.mutedTextHex));
}

}  // namespace gridlock::ui
