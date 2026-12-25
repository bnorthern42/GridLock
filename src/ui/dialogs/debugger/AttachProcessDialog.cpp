/**
 * @file AttachProcessDialog.cpp
 * @brief Implementation of the two-tab local `/proc` and remote `gdbserver`/QEMU attach dialog.
 */

#include <QGuiApplication>
#include <QScreen>
#include "AttachProcessDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../mainwindow/MainWindowDocCaptureHelpers.hpp"

#include <unistd.h>

#include <algorithm>

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHash>
#include <QPainter>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

namespace gridlock::ui {

namespace {

constexpr int kRolePid = Qt::UserRole;
constexpr int kRoleIsGroup = Qt::UserRole + 1;
constexpr int kRoleJobTag = Qt::UserRole + 2;

RemoteTargetDialogState& fallbackRemoteDialogState() {
  static RemoteTargetDialogState s_state;
  return s_state;
}

MainWindow* resolveHostMainWindow(QWidget* w) {
  for (QWidget* cur = w; cur != nullptr; cur = cur->parentWidget()) {
    if (auto* mw = qobject_cast<MainWindow*>(cur)) return mw;
  }
  return nullptr;
}

}  // namespace

AttachProcessDialog::AttachProcessDialog(QWidget* parent,
                                         const QString& procRoot,
                                         const QString& sysctlPath)
    : QDialog(parent), m_procRoot(procRoot), m_sysctlPath(sysctlPath) {
  setWindowTitle(tr("Attach to Running Process / Remote GDB Target"));
  int minW = 740, minH = 460, targetW = 840, targetH = 520;
  if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
    const QRect avail = scr->availableGeometry();
    if (avail.width() > 0 && avail.height() > 0) {
      const int maxW = (std::max)(480, avail.width() - 40);
      const int maxH = (std::max)(340, avail.height() - 40);
      minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
      targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(12, 12, 12, 12);
  rootLayout->setSpacing(8);

  m_tabWidget = new QTabWidget(this);
  m_tabWidget->setObjectName(QStringLiteral("attachModeTabWidget"));
  m_tabWidget->tabBar()->setExpanding(false);
  m_tabWidget->tabBar()->setUsesScrollButtons(false);
  rootLayout->addWidget(m_tabWidget, 1);

  // ==========================================================================
  // Tab 1: Local Processes (/proc)
  // ==========================================================================
  auto* localPage = new QWidget(m_tabWidget);
  auto* localLayout = new QVBoxLayout(localPage);
  localLayout->setContentsMargins(8, 8, 8, 8);
  localLayout->setSpacing(8);

  const QFont uiFont = core::ThemeManager::uiFont();
  const int ctrlMinH = (std::max)(24, QFontMetrics(uiFont).height() + 8);
  m_ptraceBanner = new QWidget(localPage);
  m_ptraceBanner->setObjectName(QStringLiteral("attachPtraceWarningBanner"));
  auto syncPtraceBannerTheme = [this]() {
    if (!m_ptraceBanner) return;
    const auto warnPal = core::ThemeManager::activePalette();
    const QFont curUiFont = core::ThemeManager::uiFont();
    const double uiPt = curUiFont.pointSizeF() > 0.0 ? curUiFont.pointSizeF() : 9.0;
    m_ptraceBanner->setStyleSheet(
        QStringLiteral("QWidget#attachPtraceWarningBanner { background-color: %1; border: 1px solid %2; border-radius: 4px; }"
                       "QLabel { color: %2; font-size: %3pt; }")
            .arg(warnPal.warningBgHex, warnPal.warningHex, QString::number((std::max)(8.0, uiPt - 0.5), 'f', 1)));
  };
  syncPtraceBannerTheme();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged, this,
          [syncPtraceBannerTheme](const QString&) { syncPtraceBannerTheme(); });
  auto* bannerLayout = new QHBoxLayout(m_ptraceBanner);
  bannerLayout->setContentsMargins(10, 6, 10, 6);
  bannerLayout->setSpacing(8);
  m_ptraceLabel = new QLabel(m_ptraceBanner);
  m_ptraceLabel->setObjectName(QStringLiteral("attachPtraceWarningLabel"));
  m_ptraceLabel->setWordWrap(true);
  m_copySysctlBtn = new QPushButton(tr("Copy sysctl Fix"), m_ptraceBanner);
  m_copySysctlBtn->setObjectName(QStringLiteral("attachCopySysctlFixBtn"));
  m_copySysctlBtn->setMinimumHeight(ctrlMinH);
  bannerLayout->addWidget(m_ptraceLabel, 1);
  bannerLayout->addWidget(m_copySysctlBtn);
  localLayout->addWidget(m_ptraceBanner);

  connect(m_copySysctlBtn, &QPushButton::clicked, this, [this]() {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
      cb->setText(QStringLiteral("echo 0 | sudo tee /proc/sys/kernel/yama/ptrace_scope"));
    }
    m_copySysctlBtn->setText(tr("Copied!"));
    QPointer<QPushButton> btnPtr(m_copySysctlBtn);
    QTimer::singleShot(1500, this, [btnPtr]() {
      if (btnPtr) btnPtr->setText(tr("Copy sysctl Fix"));
    });
  });

  auto* filterRow = new QHBoxLayout();
  filterRow->setContentsMargins(0, 0, 0, 0);
  filterRow->setSpacing(8);
  auto* filterLabel = new QLabel(tr("Filter:"), localPage);
  m_filterEdit = new QLineEdit(localPage);
  m_filterEdit->setObjectName(QStringLiteral("attachProcessFilterEdit"));
  m_filterEdit->setPlaceholderText(tr("Filter by PID, process name, command line, or MPI job..."));
  m_filterEdit->setClearButtonEnabled(true);
  m_filterEdit->setMinimumHeight(ctrlMinH);
  m_myProcessesCheck = new QCheckBox(tr("My Processes Only"), localPage);
  m_myProcessesCheck->setObjectName(QStringLiteral("attachMyProcessesOnlyCheck"));
  m_myProcessesCheck->setChecked(true);
  m_refreshBtn = new QPushButton(tr("Refresh"), localPage);
  m_refreshBtn->setObjectName(QStringLiteral("attachProcessRefreshBtn"));
  m_refreshBtn->setMinimumHeight(ctrlMinH);
  filterRow->addWidget(filterLabel);
  filterRow->addWidget(m_filterEdit, 1);
  filterRow->addWidget(m_myProcessesCheck);
  filterRow->addWidget(m_refreshBtn);
  localLayout->addLayout(filterRow);

  m_processTree = new EmptyStateItemView<QTreeWidget>(
      [this]() {
        if (m_scanInFlight) return tr("Scanning running processes...");
        const QString q = m_filterEdit ? m_filterEdit->text().trimmed() : QString();
        if (!q.isEmpty()) return tr("No running processes match \"%1\".").arg(q);
        return tr("No attachable local processes found.");
      },
      localPage);
  m_processTree->setObjectName(QStringLiteral("attachProcessTree"));
  m_processTree->setColumnCount(4);
  m_processTree->setHeaderLabels({QStringLiteral("PID"), QStringLiteral("Rank"), QStringLiteral("Process / Command"), QStringLiteral("Executable")});
  m_processTree->setAlternatingRowColors(true);
  m_processTree->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_processTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_processTree->setUniformRowHeights(true);
  m_processTree->header()->setMinimumSectionSize(56);
  m_processTree->header()->setStretchLastSection(true);
  m_processTree->setColumnWidth(0, 120);
  m_processTree->setColumnWidth(1, 90);
  m_processTree->setColumnWidth(2, 340);
  localLayout->addWidget(m_processTree, 1);

  m_processTable = new QTableWidget(0, 4, localPage);
  m_processTable->setObjectName(QStringLiteral("attachProcessTable"));
  m_processTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_processTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_processTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_processTable->setHorizontalHeaderLabels({QStringLiteral("PID"), QStringLiteral("PROCESS"), QStringLiteral("USER"), QStringLiteral("COMMAND")});
  m_processTable->setVisible(false);

  m_tabWidget->addTab(localPage, QStringLiteral("Local Processes (/proc)"));

  // Tab 2: Remote Target (gdbserver / QEMU)
  auto* remotePage = new QWidget(m_tabWidget);
  auto* remoteLayout = new QVBoxLayout(remotePage);
  remoteLayout->setContentsMargins(12, 12, 12, 12);
  remoteLayout->setSpacing(10);

  auto* presetRow = new QHBoxLayout();
  presetRow->setContentsMargins(0, 0, 0, 0);
  presetRow->setSpacing(8);
  auto* presetLabel = new QLabel(tr("Target Preset:"), remotePage);
  m_remoteImportTomlBtn = new QPushButton(tr("IMPORT REMOTE.TOML..."), remotePage);
  m_remoteImportTomlBtn->setObjectName(QStringLiteral("remoteImportTomlBtn"));
  m_remoteImportTomlBtn->setMinimumHeight(ctrlMinH);
  m_remoteExportTomlBtn = new QPushButton(tr("EXPORT..."), remotePage);
  m_remoteExportTomlBtn->setObjectName(QStringLiteral("remoteExportTomlBtn"));
  m_remoteExportTomlBtn->setMinimumHeight(ctrlMinH);
  presetRow->addWidget(presetLabel);
  presetRow->addWidget(m_remoteImportTomlBtn);
  presetRow->addWidget(m_remoteExportTomlBtn);
  presetRow->addStretch(1);
  remoteLayout->addLayout(presetRow);

  connect(m_remoteImportTomlBtn, &QPushButton::clicked, this, [this]() {
    const QString picked = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import remote.toml Configuration"),
        QDir::currentPath(), QStringLiteral("TOML Config (*.toml);;All Files (*)"));
    if (!picked.isEmpty()) importRemoteTomlFile(picked);
  });
  connect(m_remoteExportTomlBtn, &QPushButton::clicked, this, [this]() {
    const QString picked = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export remote.toml Configuration"),
        QDir::current().filePath(QStringLiteral("remote.toml")),
        QStringLiteral("TOML Config (*.toml);;All Files (*)"));
    if (!picked.isEmpty()) exportRemoteTomlFile(picked);
  });

  auto* formLayout = new QFormLayout();
  formLayout->setSpacing(10);

  m_remoteEndpointEdit = new QLineEdit(QStringLiteral("localhost:1234"), remotePage);
  m_remoteEndpointEdit->setObjectName(QStringLiteral("remoteEndpointEdit"));
  m_remoteEndpointEdit->setMinimumHeight(ctrlMinH);
  m_remoteEndpointEdit->setPlaceholderText(tr("localhost:1234 or localhost:1234..1237 or node0:1234, node1:1234"));
  formLayout->addRow(tr("Endpoint(s):"), m_remoteEndpointEdit);

  auto* symRow = new QHBoxLayout();
  symRow->setContentsMargins(0, 0, 0, 0);
  symRow->setSpacing(6);
  const QString defaultBin = QString::fromStdString(
      gridlock::core::ConfigManager::instance().loadProjectSettings().targetBinary);
  m_remoteSymbolBinaryEdit = new QLineEdit(defaultBin, remotePage);
  m_remoteSymbolBinaryEdit->setObjectName(QStringLiteral("remoteSymbolBinaryEdit"));
  m_remoteSymbolBinaryEdit->setMinimumHeight(ctrlMinH);
  m_remoteSymbolBinaryEdit->setPlaceholderText(tr("/path/to/local/unstripped/binary (for DWARF symbols)"));
  m_remoteSymbolBrowseBtn = new QPushButton(tr("Browse..."), remotePage);
  m_remoteSymbolBrowseBtn->setObjectName(QStringLiteral("remoteSymbolBrowseBtn"));
  m_remoteSymbolBrowseBtn->setMinimumHeight(ctrlMinH);
  symRow->addWidget(m_remoteSymbolBinaryEdit, 1);
  symRow->addWidget(m_remoteSymbolBrowseBtn);
  formLayout->addRow(tr("Local Symbol Binary (ELF):"), symRow);

  connect(m_remoteSymbolBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString picked = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Local ELF Symbol Binary"),
        m_remoteSymbolBinaryEdit->text());
    if (!picked.isEmpty()) m_remoteSymbolBinaryEdit->setText(picked);
  });

  m_remoteGdbCombo = new QComboBox(remotePage);
  m_remoteGdbCombo->setObjectName(QStringLiteral("remoteGdbBinaryCombo"));
  m_remoteGdbCombo->setEditable(true);
  m_remoteGdbCombo->setMinimumHeight(ctrlMinH);
  for (const QString& cand : {QStringLiteral("gdb"), QStringLiteral("gdb-multiarch"),
                              QStringLiteral("aarch64-linux-gnu-gdb"), QStringLiteral("riscv64-linux-gnu-gdb")}) {
    m_remoteGdbCombo->addItem(cand, cand);
  }
  const QString cfgGdb = gridlock::core::ConfigManager::instance().gdbPath().trimmed();
  if (!cfgGdb.isEmpty() && m_remoteGdbCombo->findText(cfgGdb) < 0) {
    m_remoteGdbCombo->insertItem(0, cfgGdb, cfgGdb);
    m_remoteGdbCombo->setCurrentIndex(0);
  }
  formLayout->addRow(tr("GDB Binary:"), m_remoteGdbCombo);

  m_remoteProtocolCombo = new QComboBox(remotePage);
  m_remoteProtocolCombo->setObjectName(QStringLiteral("remoteProtocolModeCombo"));
  m_remoteProtocolCombo->setMinimumHeight(ctrlMinH);
  m_remoteProtocolCombo->addItem(QStringLiteral("remote (qemu-user -g / gdbserver)"), false);
  m_remoteProtocolCombo->addItem(QStringLiteral("extended-remote (gdbserver --multi)"), true);
  formLayout->addRow(tr("Protocol Mode:"), m_remoteProtocolCombo);

  remoteLayout->addLayout(formLayout);

  m_remoteValidationLabel = new QLabel(remotePage);
  m_remoteValidationLabel->setObjectName(QStringLiteral("remoteEndpointValidationLabel"));
  remoteLayout->addWidget(m_remoteValidationLabel);

  m_remoteHintLabel = new QLabel(
      QStringLiteral("Examples:\n"
                     "  • QEMU user-mode stub:  qemu-aarch64 -g 1234 ./guest_binary\n"
                     "  • Single gdbserver:     gdbserver :1234 ./target_binary\n"
                     "  • Multi-rank port range: localhost:1234..1237 (attaches Rank 0..3)"),
      remotePage);
  m_remoteHintLabel->setObjectName(QStringLiteral("remoteCommandHintLabel"));
  m_remoteHintLabel->setWordWrap(true);
  remoteLayout->addWidget(m_remoteHintLabel);
  remoteLayout->addStretch(1);

  m_tabWidget->addTab(remotePage, QStringLiteral("Remote Target (gdbserver / QEMU)"));

  // Footer Action Bar
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->setObjectName(QStringLiteral("attachDialogFooterBox"));
  m_attachBtn = buttons->button(QDialogButtonBox::Ok);
  if (m_attachBtn) {
    m_attachBtn->setObjectName(QStringLiteral("attachSelectedBtn"));
    m_attachBtn->setText(QStringLiteral("Attach to Selected"));
  }
  for (QAbstractButton* btn : buttons->buttons()) btn->setMinimumHeight(ctrlMinH);
  rootLayout->addWidget(buttons);

  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(m_refreshBtn, &QPushButton::clicked, this, &AttachProcessDialog::refreshProcesses);
  connect(m_myProcessesCheck, &QCheckBox::toggled, this, [this](bool) { refreshProcesses(); });
  connect(m_filterEdit, &QLineEdit::textChanged, this, &AttachProcessDialog::filterProcesses);
  connect(m_processTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int) { accept(); });
  connect(m_processTree, &QTreeWidget::itemSelectionChanged, this, [this]() {
    m_tableExplicitlySelected = false;
    updateRemoteEndpointValidation();
  });
  connect(m_processTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem*, QTreeWidgetItem*) {
    m_tableExplicitlySelected = false;
    updateRemoteEndpointValidation();
  });
  connect(m_processTable, &QTableWidget::itemSelectionChanged, this, [this]() {
    m_tableExplicitlySelected = true;
    updateRemoteEndpointValidation();
  });
  connect(m_remoteEndpointEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateRemoteEndpointValidation(); });
  connect(m_remoteGdbCombo, &QComboBox::currentTextChanged, this, [this](const QString&) { updateRemoteEndpointValidation(); });
  connect(m_remoteProtocolCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateRemoteEndpointValidation(); });
  connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int) { updateRemoteEndpointValidation(); });

  restoreRemoteDialogState();
  refreshProcesses();
  updateRemoteEndpointValidation();
}

AttachProcessDialog::~AttachProcessDialog() = default;

void AttachProcessDialog::done(int result) {
  if (result == QDialog::Accepted) persistRemoteDialogState(true);
  QDialog::done(result);
}

bool AttachProcessDialog::isRemoteTargetTabActive() const { return m_tabWidget && m_tabWidget->currentIndex() == 1; }
void AttachProcessDialog::setRemoteTargetTabActive(bool active) { if (m_tabWidget) m_tabWidget->setCurrentIndex(active ? 1 : 0); }
QString AttachProcessDialog::remoteEndpointText() const { return m_remoteEndpointEdit ? m_remoteEndpointEdit->text() : QString(); }
QString AttachProcessDialog::localSymbolBinaryText() const { return m_remoteSymbolBinaryEdit ? m_remoteSymbolBinaryEdit->text() : QString(); }
QString AttachProcessDialog::gdbBinaryText() const { return m_remoteGdbCombo ? m_remoteGdbCombo->currentText() : QStringLiteral("gdb"); }
bool AttachProcessDialog::isExtendedRemoteProtocol() const { return m_remoteProtocolCombo && m_remoteProtocolCombo->currentData().toBool(); }

void AttachProcessDialog::setRemoteTargetFields(const QString& endpoints, const QString& localSymbolBinary,
                                                const QString& gdbBinary, bool extendedRemote) {
  m_restoringRemoteState = true;
  if (m_remoteEndpointEdit) m_remoteEndpointEdit->setText(endpoints);
  if (m_remoteSymbolBinaryEdit) m_remoteSymbolBinaryEdit->setText(localSymbolBinary);
  if (m_remoteGdbCombo && !gdbBinary.trimmed().isEmpty()) {
    const int idx = m_remoteGdbCombo->findText(gdbBinary.trimmed());
    if (idx >= 0) m_remoteGdbCombo->setCurrentIndex(idx);
    else m_remoteGdbCombo->setEditText(gdbBinary.trimmed());
  }
  if (m_remoteProtocolCombo) m_remoteProtocolCombo->setCurrentIndex(extendedRemote ? 1 : 0);
  m_restoringRemoteState = false;
  updateRemoteEndpointValidation();
}

void AttachProcessDialog::restoreRemoteDialogState() {
  MainWindow* mw = resolveHostMainWindow(parentWidget());
  if (mw && !mw->remoteTargetDialogState().initialized) mw->loadRemoteTargetDialogState();
  const RemoteTargetDialogState& saved = mw ? mw->remoteTargetDialogState() : fallbackRemoteDialogState();
  if (!saved.initialized) return;
  m_restoringRemoteState = true;
  m_remoteTargetName = saved.targetName;
  m_remoteAutoConnect = saved.autoConnect;
  m_remotePathSubstitutions = saved.pathSubstitutions;
  if (m_remoteEndpointEdit) { QSignalBlocker b(m_remoteEndpointEdit); m_remoteEndpointEdit->setText(saved.endpoints); }
  if (m_remoteSymbolBinaryEdit) { QSignalBlocker b(m_remoteSymbolBinaryEdit); m_remoteSymbolBinaryEdit->setText(saved.localSymbolBinary); }
  if (m_remoteGdbCombo && !saved.gdbBinary.trimmed().isEmpty()) {
    QSignalBlocker b(m_remoteGdbCombo);
    const int idx = m_remoteGdbCombo->findText(saved.gdbBinary.trimmed());
    if (idx >= 0) m_remoteGdbCombo->setCurrentIndex(idx);
    else m_remoteGdbCombo->setEditText(saved.gdbBinary.trimmed());
  }
  if (m_remoteProtocolCombo) { QSignalBlocker b(m_remoteProtocolCombo); m_remoteProtocolCombo->setCurrentIndex(saved.extendedRemote ? 1 : 0); }
  if (m_tabWidget) { QSignalBlocker b(m_tabWidget); m_tabWidget->setCurrentIndex(saved.remoteTabActive ? 1 : 0); }
  m_restoringRemoteState = false;
}

void AttachProcessDialog::persistRemoteDialogState(bool flushToQSettings) const {
  if (m_restoringRemoteState || !m_remoteEndpointEdit) return;
  RemoteTargetDialogState st;
  st.targetName = m_remoteTargetName;
  st.endpoints = remoteEndpointText();
  st.localSymbolBinary = localSymbolBinaryText();
  st.gdbBinary = gdbBinaryText();
  st.extendedRemote = isExtendedRemoteProtocol();
  st.autoConnect = m_remoteAutoConnect;
  st.remoteTabActive = isRemoteTargetTabActive();
  st.initialized = true;
  st.pathSubstitutions = m_remotePathSubstitutions;
  if (MainWindow* mw = resolveHostMainWindow(parentWidget())) {
    if (flushToQSettings) mw->saveRemoteTargetDialogState(st);
    else mw->setRemoteTargetDialogState(st);
  } else {
    fallbackRemoteDialogState() = st;
    if (flushToQSettings) {
      QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      s.beginGroup(QStringLiteral("RemoteTarget"));
      s.setValue(QStringLiteral("target_name"), st.targetName);
      s.setValue(QStringLiteral("endpoints"), st.endpoints);
      s.setValue(QStringLiteral("symbol_binary"), st.localSymbolBinary);
      s.setValue(QStringLiteral("gdb_binary"), st.gdbBinary);
      s.setValue(QStringLiteral("protocol_mode"), st.extendedRemote ? QStringLiteral("extended-remote") : QStringLiteral("remote"));
      s.setValue(QStringLiteral("auto_connect"), st.autoConnect);
      s.setValue(QStringLiteral("remote_tab_active"), st.remoteTabActive);
      s.endGroup();
      s.sync();
    }
  }
}

bool AttachProcessDialog::importRemoteTomlFile(const QString& filePath) {
  RemoteTargetDialogState parsed;
  QString errMsg;
  if (!ProcessScanner::parseRemoteTomlFile(filePath, &parsed, &errMsg)) {
    if (m_remoteValidationLabel) {
      m_remoteValidationLabel->setText(QStringLiteral("remote.toml error: %1").arg(errMsg));
      m_remoteValidationLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(core::ThemeManager::activePalette().errorHex));
    }
    return false;
  }
  m_remoteTargetName = parsed.targetName;
  m_remoteAutoConnect = parsed.autoConnect;
  m_remotePathSubstitutions = parsed.pathSubstitutions;
  setRemoteTargetTabActive(true);
  setRemoteTargetFields(parsed.endpoints, parsed.localSymbolBinary, parsed.gdbBinary, parsed.extendedRemote);
  if (m_remoteValidationLabel) {
    const QList<RemoteTargetSpec> specs = selectedRemoteTargets();
    const QString namePrefix = parsed.targetName.isEmpty() ? QStringLiteral("Imported preset") : QStringLiteral("Imported '%1'").arg(parsed.targetName);
    const QString subSuffix = parsed.pathSubstitutions.isEmpty() ? QString() : QStringLiteral(" (%1 path mapping%2)").arg(parsed.pathSubstitutions.size()).arg(parsed.pathSubstitutions.size() > 1 ? QStringLiteral("s") : QString());
    m_remoteValidationLabel->setText(QStringLiteral("%1: %2 rank endpoint(s) ready%3").arg(namePrefix).arg(specs.size()).arg(subSuffix));
    m_remoteValidationLabel->setStyleSheet(QStringLiteral("color: %1;").arg(core::ThemeManager::activePalette().successHex));
  }
  return true;
}

bool AttachProcessDialog::exportRemoteTomlFile(const QString& filePath) const {
  RemoteTargetDialogState st;
  st.targetName = m_remoteTargetName; st.endpoints = remoteEndpointText();
  st.localSymbolBinary = localSymbolBinaryText(); st.gdbBinary = gdbBinaryText();
  st.extendedRemote = isExtendedRemoteProtocol(); st.autoConnect = m_remoteAutoConnect;
  st.pathSubstitutions = m_remotePathSubstitutions;
  QString errMsg;
  if (!ProcessScanner::exportRemoteTomlFile(filePath, st, &errMsg)) {
    if (m_remoteValidationLabel) {
      m_remoteValidationLabel->setText(QStringLiteral("Export error: %1").arg(errMsg));
      m_remoteValidationLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(core::ThemeManager::activePalette().errorHex));
    }
    return false;
  }
  return true;
}

QString AttachProcessDialog::remoteValidationText() const {
  return m_remoteValidationLabel ? m_remoteValidationLabel->text() : QString();
}

QList<RemoteTargetSpec> AttachProcessDialog::selectedRemoteTargets() const {
  if (!m_remoteEndpointEdit) return {};
  const QString symBin = m_remoteSymbolBinaryEdit ? m_remoteSymbolBinaryEdit->text().trimmed() : QString();
  const QString gdbBin = m_remoteGdbCombo ? m_remoteGdbCombo->currentText().trimmed() : QStringLiteral("gdb");
  const bool extRemote = m_remoteProtocolCombo && m_remoteProtocolCombo->currentData().toBool();
  return ProcessScanner::expandRemoteEndpoints(
      m_remoteEndpointEdit->text(), symBin, gdbBin, extRemote, m_remotePathSubstitutions);
}

void AttachProcessDialog::updateRemoteEndpointValidation() {
  const QList<RemoteTargetSpec> specs = selectedRemoteTargets();
  const auto pal = core::ThemeManager::activePalette();
  if (m_remoteValidationLabel) {
    if (specs.isEmpty()) {
      m_remoteValidationLabel->setText(QStringLiteral("Invalid endpoint format (expected host:port or host:start..end)"));
      m_remoteValidationLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(pal.errorHex));
    } else {
      m_remoteValidationLabel->setText(
          QStringLiteral("Resolved %1 remote rank endpoint(s): %2%3")
              .arg(specs.size())
              .arg(specs.first().endpoint)
              .arg(specs.size() > 1 ? QStringLiteral(" .. %1").arg(specs.last().endpoint) : QString()));
      m_remoteValidationLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.successHex));
    }
  }
  if (m_attachBtn) {
    if (isRemoteTargetTabActive()) {
      m_attachBtn->setText(QStringLiteral("Connect Remote Target"));
      m_attachBtn->setEnabled(!specs.isEmpty());
      m_attachBtn->setToolTip(specs.isEmpty() ? tr("Enter a valid host:port remote endpoint") : QString());
    } else {
      const bool hasSel = !selectedProcesses().isEmpty();
      m_attachBtn->setText(QStringLiteral("Attach to Selected"));
      m_attachBtn->setEnabled(hasSel);
      m_attachBtn->setToolTip(hasSel ? QString() : tr("Select a running process or MPI job to attach"));
    }
  }
}

void AttachProcessDialog::setProcPaths(const QString& procRoot,
                                       const QString& sysctlPath) {
  m_procRoot = procRoot;
  m_sysctlPath = sysctlPath;
  refreshProcesses();
}

void AttachProcessDialog::setProcRoot(const QString& procRoot) {
  setProcPaths(procRoot, m_sysctlPath);
}

bool AttachProcessDialog::captureDocumentationPreviews(QWidget* parentWindow, const QString& outputDir,
                                                       const QString& fileSuffix) {
  if (!parentWindow) return false;
  QDir outDir(outputDir);
  if (!outDir.exists() && !outDir.mkpath(QStringLiteral("."))) return false;
  QTemporaryDir fakeProcDir;
  if (!fakeProcDir.isValid()) return false;
  const uid_t myUid = ::geteuid();
  auto writeFakeProc = [&](int pid, int ppid, const QString& comm, const QStringList& argv, const QStringList& env) {
    const QString pidDir = fakeProcDir.filePath(QString::number(pid));
    QDir().mkpath(pidDir);
    if (QFile commF(pidDir + QStringLiteral("/comm")); commF.open(QIODevice::WriteOnly)) commF.write((comm + QLatin1Char('\n')).toUtf8());
    if (QFile statusF(pidDir + QStringLiteral("/status")); statusF.open(QIODevice::WriteOnly))
      statusF.write(QStringLiteral("Name:\t%1\nPPid:\t%2\nUid:\t%3\t%3\t%3\t%3\n").arg(comm).arg(ppid).arg(myUid).toUtf8());
    if (QFile cmdF(pidDir + QStringLiteral("/cmdline")); cmdF.open(QIODevice::WriteOnly)) {
      QByteArrayList parts; for (const QString& a : argv) parts.append(a.toUtf8()); cmdF.write(parts.join('\0') + '\0');
    }
    if (QFile envF(pidDir + QStringLiteral("/environ")); envF.open(QIODevice::WriteOnly)) {
      QByteArrayList parts; for (const QString& e : env) parts.append(e.toUtf8()); envF.write(parts.join('\0') + '\0');
    }
  };
  for (int r = 0; r < 4; ++r) {
    writeFakeProc(41010 + r, 41000, QStringLiteral("wave_solver"),
                  {QStringLiteral("/workspace/hpc/build/wave_solver"), QStringLiteral("--grid"), QStringLiteral("512x512"), QStringLiteral("--cfl"), QStringLiteral("0.45")},
                  {QStringLiteral("OMPI_COMM_WORLD_RANK=%1").arg(r), QStringLiteral("OMPI_COMM_WORLD_SIZE=4"), QStringLiteral("OMPI_MCA_ess_base_jobid=41000"), QStringLiteral("USER=researcher")});
  }
  writeFakeProc(41088, 39200, QStringLiteral("mesh_partitioner"),
                {QStringLiteral("/workspace/hpc/build/mesh_partitioner"), QStringLiteral("--domains"), QStringLiteral("4"), QStringLiteral("--input"), QStringLiteral("wing_3d.msh")},
                {QStringLiteral("USER=researcher")});
  const QString sysctlPath = fakeProcDir.filePath(QStringLiteral("ptrace_scope"));
  if (QFile sysctlF(sysctlPath); sysctlF.open(QIODevice::WriteOnly)) sysctlF.write("1\n");

  MainWindow* hostMw = resolveHostMainWindow(parentWindow);
  const RemoteTargetDialogState savedBeforePreview = hostMw ? hostMw->remoteTargetDialogState() : fallbackRemoteDialogState();
  struct PreviewStateGuard {
    MainWindow* mw; RemoteTargetDialogState prev;
    ~PreviewStateGuard() { if (mw) mw->setRemoteTargetDialogState(prev); else fallbackRemoteDialogState() = prev; }
  } previewGuard{hostMw, savedBeforePreview};

  AttachProcessDialog dlg(parentWindow, fakeProcDir.path(), sysctlPath);
  dlg.resize(860, 520); dlg.show();
  for (int i = 0; i < 300 && dlg.isScanningProcesses(); ++i) QApplication::processEvents(QEventLoop::AllEvents, 10);
  if (dlg.m_processTable) {
    for (int r = 0; r < dlg.m_processTable->rowCount(); ++r)
      if (QTableWidgetItem* uItem = dlg.m_processTable->item(r, 2)) uItem->setText(QStringLiteral("researcher"));
  }
  if (dlg.m_processTree && dlg.m_processTree->topLevelItemCount() > 0) {
    QTreeWidgetItem* topGroup = dlg.m_processTree->topLevelItem(0);
    topGroup->setText(3, QStringLiteral("/workspace/hpc/build/wave_solver"));
    for (int i = 0; i < topGroup->childCount(); ++i) topGroup->child(i)->setText(3, QStringLiteral("/workspace/hpc/build/wave_solver"));
    if (dlg.m_processTree->topLevelItemCount() > 1) dlg.m_processTree->topLevelItem(1)->setText(3, QStringLiteral("/workspace/hpc/build/mesh_partitioner"));
    dlg.m_processTree->setCurrentItem(topGroup); topGroup->setSelected(true);
  }
  QApplication::processEvents();
  auto compositeAndSave = [&](const QString& baseName) -> bool {
    const auto pal = core::managers::ThemeManager::activePalette();
    const QPixmap shot = doc_capture::compositeCenteredDialogSpotlight(
        parentWindow->grab(), dlg.grab(), QColor(pal.accentHex), pal.isDark);
    return shot.save(outDir.filePath(baseName + fileSuffix + QStringLiteral(".png")), "PNG", 88);
  };
  if (!compositeAndSave(QStringLiteral("attach_process"))) { dlg.hide(); return false; }
  dlg.setRemoteTargetTabActive(true);
  if (dlg.m_remoteEndpointEdit) dlg.m_remoteEndpointEdit->setText(QStringLiteral("localhost:1234..1237"));
  if (dlg.m_remoteSymbolBinaryEdit) dlg.m_remoteSymbolBinaryEdit->setText(QStringLiteral("/workspace/hpc/build/wave_solver"));
  if (dlg.m_remoteGdbCombo) { if (const int idx = dlg.m_remoteGdbCombo->findText(QStringLiteral("gdb-multiarch")); idx >= 0) dlg.m_remoteGdbCombo->setCurrentIndex(idx); }
  if (dlg.m_remoteProtocolCombo) dlg.m_remoteProtocolCombo->setCurrentIndex(0);
  dlg.updateRemoteEndpointValidation();
  QApplication::processEvents();
  const bool ok = compositeAndSave(QStringLiteral("attach_remote"));
  dlg.hide();
  return ok;
}

void AttachProcessDialog::refreshProcesses() {
  const uint64_t gen = ++m_scanGeneration;
  m_scanInFlight = true;
  if (m_refreshBtn) { m_refreshBtn->setEnabled(false); m_refreshBtn->setText(tr("Scanning...")); }
  if (auto* et = dynamic_cast<EmptyStateItemView<QTreeWidget>*>(m_processTree)) et->syncEmptyStateProperty();
  if (m_processTree && m_processTree->viewport()) m_processTree->viewport()->update();
  const QString procRoot = m_procRoot;
  const QString sysctlPath = m_sysctlPath;
  const bool userOnly = m_myProcessesCheck ? m_myProcessesCheck->isChecked() : true;
  auto* watcher = new QFutureWatcher<ProcScanResult>();
  connect(watcher, &QFutureWatcherBase::finished, watcher, &QObject::deleteLater);
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, gen]() {
    if (gen != m_scanGeneration) return;
    m_scanInFlight = false;
    if (m_refreshBtn) { m_refreshBtn->setEnabled(true); m_refreshBtn->setText(tr("Refresh")); }
    applyScanResult(watcher->result());
  });
  watcher->setFuture(QtConcurrent::run([procRoot, sysctlPath, userOnly]() -> ProcScanResult {
    return {ProcessScanner::checkPtraceScope(sysctlPath),
            ProcessScanner::scanRunningProcesses(procRoot, userOnly)};
  }));
}

void AttachProcessDialog::applyScanResult(const ProcScanResult& result) {
  m_ptraceScope = result.ptraceScope;
  if (m_ptraceBanner && m_ptraceLabel) {
    const bool restricted = (m_ptraceScope > 0);
    m_ptraceBanner->setVisible(restricted);
    if (restricted) {
      m_ptraceLabel->setText(
          QStringLiteral("Warning: kernel.yama.ptrace_scope = %1. Attaching to non-child processes "
                         "may fail with EPERM unless ptrace_scope is set to 0.").arg(m_ptraceScope));
    }
  }
  m_entries = result.entries;
  m_tableExplicitlySelected = false;
  m_mpiJobGroupCount = 0;

  if (m_processTable) {
    m_processTable->blockSignals(true);
    m_processTable->setRowCount(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
      const ProcessEntry& e = m_entries[i];
      m_processTable->setItem(i, 0, new QTableWidgetItem(QString::number(e.pid)));
      m_processTable->setItem(i, 1, new QTableWidgetItem(e.name));
      m_processTable->setItem(i, 2, new QTableWidgetItem(e.user));
      m_processTable->setItem(i, 3, new QTableWidgetItem(e.cmdline));
    }
    m_processTable->blockSignals(false);
  }

  if (!m_processTree) return;
  m_processTree->blockSignals(true);
  m_processTree->clear();

  QHash<QString, QList<ProcessEntry>> mpiGroups;
  QList<ProcessEntry> standalone;
  for (const ProcessEntry& e : m_entries) {
    if (e.isMpiProcess() && !e.mpiJobTag.isEmpty()) {
      mpiGroups[e.mpiJobTag].append(e);
    } else {
      standalone.append(e);
    }
  }

  QFont boldFont = m_processTree->font();
  boldFont.setBold(true);

  for (auto it = mpiGroups.cbegin(); it != mpiGroups.cend(); ++it) {
    const QList<ProcessEntry>& ranks = it.value();
    if (ranks.isEmpty()) continue;
    ++m_mpiJobGroupCount;
    const QString binName = !ranks.first().executablePath.isEmpty()
                                ? QFileInfo(ranks.first().executablePath).fileName()
                                : ranks.first().name;
    auto* groupItem = new QTreeWidgetItem(m_processTree);
    groupItem->setText(0, QStringLiteral("MPI Job (%1 ranks)").arg(ranks.size()));
    groupItem->setText(1, QStringLiteral("0..%1").arg(ranks.size() - 1));
    groupItem->setText(2, QStringLiteral("MPI Job (%1 ranks) - %2").arg(ranks.size()).arg(binName));
    groupItem->setText(3, ranks.first().executablePath);
    groupItem->setData(0, kRolePid, static_cast<qlonglong>(ranks.first().pid));
    groupItem->setData(0, kRoleIsGroup, true);
    groupItem->setData(0, kRoleJobTag, it.key());
    for (int c = 0; c < 4; ++c) {
      groupItem->setFont(c, boldFont);
      groupItem->setForeground(c, QColor(core::ThemeManager::activePalette().infoHex));
    }

    for (const ProcessEntry& r : ranks) {
      auto* rankItem = new QTreeWidgetItem(groupItem);
      rankItem->setText(0, QString::number(r.pid));
      rankItem->setText(1, r.mpiWorldSize > 0 ? QStringLiteral("Rank %1/%2").arg(r.mpiRank).arg(r.mpiWorldSize) : QStringLiteral("Rank %1").arg(r.mpiRank));
      rankItem->setText(2, r.cmdline);
      rankItem->setText(3, r.executablePath);
      rankItem->setData(0, kRolePid, static_cast<qlonglong>(r.pid));
      rankItem->setData(0, kRoleIsGroup, false);
      rankItem->setData(0, kRoleJobTag, it.key());
    }
    groupItem->setExpanded(true);
  }
  for (const ProcessEntry& e : standalone) {
    auto* item = new QTreeWidgetItem(m_processTree);
    item->setText(0, QString::number(e.pid));
    item->setText(1, QStringLiteral("-"));
    item->setText(2, QStringLiteral("%1 - %2").arg(e.name, e.cmdline));
    item->setText(3, e.executablePath);
    item->setData(0, kRolePid, static_cast<qlonglong>(e.pid));
    item->setData(0, kRoleIsGroup, false);
  }
  m_processTree->blockSignals(false);
  if (m_filterEdit && !m_filterEdit->text().isEmpty()) filterProcesses(m_filterEdit->text());
  if (m_processTree->topLevelItemCount() > 0 && !m_processTree->topLevelItem(0)->isHidden()) {
    m_processTree->setCurrentItem(m_processTree->topLevelItem(0));
    m_processTree->topLevelItem(0)->setSelected(true);
  }
  if (auto* et = dynamic_cast<EmptyStateItemView<QTreeWidget>*>(m_processTree)) et->syncEmptyStateProperty();
  if (m_processTree->viewport()) m_processTree->viewport()->update();
  updateRemoteEndpointValidation();
}

void AttachProcessDialog::filterProcesses(const QString& filterText) {
  const QString query = filterText.trimmed();
  if (m_processTable) {
    for (int r = 0; r < m_processTable->rowCount(); ++r) {
      bool match = query.isEmpty();
      for (int c = 0; c < m_processTable->columnCount() && !match; ++c)
        if (const QTableWidgetItem* it = m_processTable->item(r, c); it && it->text().contains(query, Qt::CaseInsensitive)) match = true;
      m_processTable->setRowHidden(r, !match);
    }
  }
  if (!m_processTree) { updateRemoteEndpointValidation(); return; }
  auto matchesItem = [&query](const QTreeWidgetItem* item) {
    if (query.isEmpty()) return true;
    for (int c = 0; c < 4; ++c) if (item->text(c).contains(query, Qt::CaseInsensitive)) return true;
    return false;
  };
  for (int i = 0; i < m_processTree->topLevelItemCount(); ++i) {
    QTreeWidgetItem* top = m_processTree->topLevelItem(i);
    bool anyChildMatch = false;
    for (int j = 0; j < top->childCount(); ++j) {
      QTreeWidgetItem* child = top->child(j);
      const bool cm = matchesItem(child) || matchesItem(top);
      child->setHidden(!cm);
      if (!cm && child->isSelected()) child->setSelected(false);
      if (cm) anyChildMatch = true;
    }
    const bool showTop = matchesItem(top) || anyChildMatch;
    top->setHidden(!showTop);
    if (!showTop && top->isSelected()) top->setSelected(false);
  }
  if (auto* et = dynamic_cast<EmptyStateItemView<QTreeWidget>*>(m_processTree)) et->syncEmptyStateProperty();
  if (m_processTree->viewport()) m_processTree->viewport()->update();
  updateRemoteEndpointValidation();
}

QList<ProcessEntry> AttachProcessDialog::selectedProcesses() const {
  QList<ProcessEntry> result;
  QSet<pid_t> seenPids;
  auto appendByPid = [&](qint64 pid) {
    for (const ProcessEntry& e : m_entries)
      if (static_cast<qint64>(e.pid) == pid && !seenPids.contains(e.pid)) { seenPids.insert(e.pid); result.append(e); }
  };
  if (m_tableExplicitlySelected && m_processTable && m_processTable->selectionModel()) {
    const QModelIndexList selRows = m_processTable->selectionModel()->selectedRows();
    if (!selRows.isEmpty()) {
      const int row = selRows.first().row();
      if (!m_processTable->isRowHidden(row)) {
        if (const QTableWidgetItem* it = m_processTable->item(row, 0)) appendByPid(it->text().toLongLong());
      }
    }
    return result;
  }

  if (m_processTree) {
    const QList<QTreeWidgetItem*> items = m_processTree->selectedItems();
    for (const QTreeWidgetItem* item : items) {
      if (!item || item->isHidden() || (item->parent() && item->parent()->isHidden())) continue;
      if (item->data(0, kRoleIsGroup).toBool()) {
        for (int i = 0; i < item->childCount(); ++i) {
          if (!item->child(i)->isHidden()) appendByPid(item->child(i)->data(0, kRolePid).toLongLong());
        }
      } else {
        appendByPid(item->data(0, kRolePid).toLongLong());
      }
    }
  }
  std::sort(result.begin(), result.end(), [](const ProcessEntry& a, const ProcessEntry& b) {
    if (a.mpiRank >= 0 && b.mpiRank >= 0 && a.mpiRank != b.mpiRank) return a.mpiRank < b.mpiRank;
    return a.pid < b.pid;
  });
  return result;
}

QList<qint64> AttachProcessDialog::selectedPids() const {
  QList<qint64> pids;
  for (const ProcessEntry& e : selectedProcesses()) {
    if (pids.size() >= gridlock::core::mpi::kMaxMpiRanks) break;
    pids.append(static_cast<qint64>(e.pid));
  }
  return pids;
}

qint64 AttachProcessDialog::selectedPid() const {
  const QList<qint64> pids = selectedPids();
  return pids.isEmpty() ? -1 : pids.first();
}

}  // namespace gridlock::ui
