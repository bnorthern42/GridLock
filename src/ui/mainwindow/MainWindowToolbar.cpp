/**
 * @file MainWindowToolbar.cpp
 * @brief Primary debugger toolbar, Launch Options popover, execution controls, and View menu registration.
 *
 * Implements MainWindow::setupUi, applyCutterWorkspaceLayout, setupToolbar,
 * updateDebugToolbarState, isRunButtonLatched, and View menu toolbar/dock wiring.
 */

#include "MainWindow.hpp"

#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/mpi/ServerRackView.hpp"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QEvent>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>

namespace gridlock::ui {
QSpinBox* createCompactToolbarSpinBox(QWidget* parent, int width);
namespace {

QIcon makeSearchMagnifierIcon() {
  QPixmap pm(32, 32);
  pm.setDevicePixelRatio(2.0);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  const auto pal = gridlock::core::ThemeManager::paletteForTheme(
      gridlock::core::ThemeManager::instance().activeThemeId());
  QPen pen(QColor(pal.textHex), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(QRectF(2.5, 2.5, 8.2, 8.2));
  p.drawLine(QPointF(9.6, 9.6), QPointF(13.6, 13.6));
  p.end();
  return QIcon(pm);
}

}  // namespace

/** @brief Initializes main window geometry, Cutter-style dock layout, and toolbars. */
void MainWindow::setupUi() {
  setWindowTitle("GridLock - MPI Graphical Debugger");
  setWindowIcon(QIcon());
  resize(1440, 900);
  applyCutterWorkspaceLayout();
  setupToolbar();
}

/** @brief Configures nested/tabbed reverse-engineering workstation docking rules. */
void MainWindow::applyCutterWorkspaceLayout() {
  setDockOptions(QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks);
  setDockNestingEnabled(true);
  setDocumentMode(true);
  setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
  setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea);
  setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
  setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea);
  setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
}

/** @brief Constructs primary debugger control toolbar and secondary address space ribbon. */
void MainWindow::setupToolbar() {
  QToolBar* toolbar = addToolBar("Main Toolbar");
  toolbar->setObjectName("MainToolbar");
  toolbar->setMovable(true);
  toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
  toolbar->setMinimumHeight(28);
  toolbar->setMaximumHeight(32);
  connect(toolbar, &QToolBar::orientationChanged, this, [toolbar](Qt::Orientation orient) {
    toolbar->setMinimumHeight(orient == Qt::Horizontal ? 28 : 0);
    toolbar->setMaximumHeight(orient == Qt::Horizontal ? 32 : QWIDGETSIZE_MAX);
  });
  toolbar->setIconSize(QSize(10, 10));
  toolbar->setContentsMargins(0, 0, 0, 0);
  toolbar->setStyleSheet(QStringLiteral(
      "#MainToolbar QToolButton, #MainToolbar QPushButton { padding: 1px 1px; margin: 0px; min-width: 0px; }"
      " #MainToolbar QToolButton[popupMode=\"1\"] { padding-right: 13px; }"));
  if (QLayout* tbLayout = toolbar->layout()) tbLayout->setSpacing(0);

  // Target selector + inline ⚙ Launch Options popover (--args, Working Directory, Stop at main()).
  m_targetSelector = new QComboBox(toolbar);
  m_targetSelector->setObjectName(QStringLiteral("toolbarTargetSelector"));
  m_targetSelector->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_targetSelector->setMinimumContentsLength(12);
  m_targetSelector->setMinimumWidth(165);
  m_targetSelector->setMaximumWidth(165);
  m_targetSelector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  m_targetSelector->setFixedHeight(26);
  if (m_targetSelector->view()) { m_targetSelector->view()->setTextElideMode(Qt::ElideMiddle); m_targetSelector->view()->setMinimumWidth(260); }
  QFont selectorFont = m_targetSelector->font();
  selectorFont.setItalic(false);
  selectorFont.setWeight(QFont::Medium);
  m_targetSelector->setFont(selectorFont);
  m_targetSelector->addItem(QStringLiteral("inspection_demo (MPI)"), QStringLiteral("tutorial/inspection_demo.cpp"));
  m_targetSelector->addItem(QStringLiteral("deadlock_ring (MPI)"), QStringLiteral("tutorial/deadlock_ring.cpp"));
  m_targetSelector->addItem(QStringLiteral("Open ELF / Binary..."), QStringLiteral("__open_binary__"));
  auto syncTargetTooltip = [this]() {
    if (!m_targetSelector || m_targetSelector->currentIndex() < 0) return;
    const int idx = m_targetSelector->currentIndex();
    const QString raw = m_targetSelector->itemData(idx).toString();
    const QString full = (raw.isEmpty() || raw == QStringLiteral("__open_binary__")) ? m_targetSelector->itemText(idx) : resolveWorkspacePath(raw);
    m_targetSelector->setToolTip(tr("Active Target: %1\nPath: %2").arg(m_targetSelector->itemText(idx), full.isEmpty() ? raw : full));
  };
  syncTargetTooltip();
  m_targetSelector->setProperty("gl_confirmed_idx", 0);
  connect(m_targetSelector, &QComboBox::currentIndexChanged, this, [this, syncTargetTooltip](int index) {
    if (!m_targetSelector || index < 0) return;
    const int prevIdx = m_targetSelector->property("gl_confirmed_idx").toInt();
    const QString data = m_targetSelector->itemData(index).toString();
    if (data == QStringLiteral("__open_binary__")) {
      m_targetSelector->blockSignals(true);
      m_targetSelector->setCurrentIndex(prevIdx >= 0 && prevIdx < m_targetSelector->count() ? prevIdx : 0);
      m_targetSelector->blockSignals(false);
      syncTargetTooltip();
      openFile();
    } else if (!data.isEmpty()) {
      if (m_debugSessionActive && !m_switchingWorkspace && index != prevIdx && !property("gl_bypass_confirm").toBool()) {
        if (QMessageBox::warning(this, tr("Switch Active Target"),
                tr("A debug session is active on Rank %1.\n\nTerminate the active session and switch target to '%2'?")
                    .arg(activeSteppingRank()).arg(m_targetSelector->itemText(index)),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
          m_targetSelector->blockSignals(true);
          m_targetSelector->setCurrentIndex(prevIdx >= 0 && prevIdx < m_targetSelector->count() ? prevIdx : 0);
          m_targetSelector->blockSignals(false);
          syncTargetTooltip();
          return;
        }
      }
      m_targetSelector->setProperty("gl_confirmed_idx", index);
      selectTargetByName(data);
      syncTargetTooltip();
    }
  });
  auto wrapToolbarWidget = [this, toolbar](QWidget* w, const QString& actObj = QString()) -> QAction* {
    auto* wa = new QWidgetAction(this);
    if (!actObj.isEmpty()) wa->setObjectName(actObj);
    wa->setDefaultWidget(w); wa->setToolTip(w->toolTip()); toolbar->addAction(wa);
    return wa;
  };
  m_targetSelectorAct = wrapToolbarWidget(m_targetSelector); m_launchConfigSelectorAct = wrapToolbarWidget(createLaunchConfigSelector(toolbar));

  // Inline ⚙ Launch Options popover bound directly to ProjectSettings (--args, Working Directory, Stop at main()).
  m_launchOptionsBtn = new QToolButton(toolbar);
  m_launchOptionsBtn->setObjectName(QStringLiteral("toolbarLaunchOptionsBtn"));
  m_launchOptionsBtn->setText(QStringLiteral("Config"));
  m_launchOptionsBtn->setPopupMode(QToolButton::InstantPopup);
  m_launchOptionsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_launchOptionsBtn->setFixedHeight(26);
  m_launchOptionsBtn->setToolTip(
      tr("Launch Options: Program Arguments (--args), Working Directory, and Entry Breakpoint"));
  auto* launchOptMenu = new QMenu(m_launchOptionsBtn);
  launchOptMenu->setObjectName(QStringLiteral("toolbarLaunchOptionsMenu"));
  const auto lpPal = core::ThemeManager::activePalette();
  auto* launchPanel = new QWidget(launchOptMenu);
  launchPanel->setMinimumWidth(320);
  launchPanel->setStyleSheet(QStringLiteral(
      "QWidget { background: %1; color: %2; } QLineEdit { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 6px; min-height: 22px; }"
      "QPushButton { background: %5; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 8px; min-height: 22px; } QCheckBox { spacing: 6px; }")
                                 .arg(lpPal.headerHex, lpPal.textHex, lpPal.inputHex, lpPal.borderHex, lpPal.surfaceHex));
  auto* lpForm = new QFormLayout(launchPanel);
  lpForm->setContentsMargins(10, 8, 10, 8);
  lpForm->setSpacing(6);
  m_launchOptionsArgsEdit = new QLineEdit(launchPanel);
  m_launchOptionsArgsEdit->setObjectName(QStringLiteral("launchOptionsArgsEdit"));
  m_launchOptionsArgsEdit->setPlaceholderText(tr("--nx 64 --tol 1e-6"));
  lpForm->addRow(tr("Program Arguments (--args):"), m_launchOptionsArgsEdit);
  auto* wdRow = new QWidget(launchPanel);
  auto* wdHb = new QHBoxLayout(wdRow);
  wdHb->setContentsMargins(0, 0, 0, 0);
  wdHb->setSpacing(4);
  m_launchOptionsWorkDirEdit = new QLineEdit(wdRow);
  m_launchOptionsWorkDirEdit->setObjectName(QStringLiteral("launchOptionsWorkDirEdit"));
  m_launchOptionsWorkDirEdit->setPlaceholderText(tr("Workspace root (default)"));
  auto* wdBrowseBtn = new QPushButton(tr("..."), wdRow);
  wdBrowseBtn->setObjectName(QStringLiteral("launchOptionsWorkDirBrowseBtn"));
  wdBrowseBtn->setMinimumWidth(std::max(28, wdBrowseBtn->sizeHint().width() + 8));
  wdHb->addWidget(m_launchOptionsWorkDirEdit, 1);
  wdHb->addWidget(wdBrowseBtn);
  lpForm->addRow(tr("Working Directory:"), wdRow);
  m_launchOptionsStopAtMainCheck = new QCheckBox(tr("Stop at main()"), launchPanel);
  m_launchOptionsStopAtMainCheck->setObjectName(QStringLiteral("launchOptionsStopAtMainCheck"));
  m_launchOptionsStopAtMainCheck->setChecked(m_stopAtMainOnLaunch);
  m_launchOptionsStopAtMainCheck->setToolTip(
      tr("Automatically insert a temporary breakpoint at main() when no user breakpoints are set"));
  lpForm->addRow(QString(), m_launchOptionsStopAtMainCheck);
  auto* launchWidgetAct = new QWidgetAction(launchOptMenu);
  launchWidgetAct->setDefaultWidget(launchPanel);
  launchOptMenu->addAction(launchWidgetAct);
  m_launchOptionsBtn->setMenu(launchOptMenu);

  auto persistLaunchOpts = [this]() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    auto ps = cfg.loadProjectSettings();
    const QString prevWd = QString::fromStdString(ps.workingDirectory).trimmed();
    ps.targetArguments = m_launchOptionsArgsEdit ? m_launchOptionsArgsEdit->text().trimmed() : QString();
    ps.programArguments = ps.targetArguments.toStdString();
    const QString effWd = m_launchOptionsWorkDirEdit ? m_launchOptionsWorkDirEdit->text().trimmed() : QString();
    ps.workingDirectory = effWd.toStdString();
    cfg.saveProjectSettings(ps);
    if (!effWd.isEmpty() && effWd != prevWd && m_terminalDock && QDir(effWd).exists()) {
      m_terminalDock->setWorkingDirectory(effWd);
    }
    syncCoordinatorWithConfig();
  };
  connect(launchOptMenu, &QMenu::aboutToShow, this, [this]() {
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const QString args = !ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments);
    const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
    if (m_launchOptionsArgsEdit) { QSignalBlocker b(m_launchOptionsArgsEdit); m_launchOptionsArgsEdit->setText(args); }
    if (m_launchOptionsWorkDirEdit) {
      QSignalBlocker b(m_launchOptionsWorkDirEdit);
      m_launchOptionsWorkDirEdit->setText(wd);
      m_launchOptionsWorkDirEdit->setPlaceholderText(m_activeWorkspaceDir);
    }
    if (m_launchOptionsStopAtMainCheck) { QSignalBlocker b(m_launchOptionsStopAtMainCheck); m_launchOptionsStopAtMainCheck->setChecked(m_stopAtMainOnLaunch); }
  });
  for (QLineEdit* edit : {m_launchOptionsArgsEdit, m_launchOptionsWorkDirEdit}) {
    connect(edit, &QLineEdit::editingFinished, this, persistLaunchOpts);
  }
  connect(launchOptMenu, &QMenu::aboutToHide, this, persistLaunchOpts);
  connect(wdBrowseBtn, &QPushButton::clicked, this, [this, persistLaunchOpts]() {
    const QString cur = (m_launchOptionsWorkDirEdit && !m_launchOptionsWorkDirEdit->text().trimmed().isEmpty())
                            ? m_launchOptionsWorkDirEdit->text().trimmed() : m_activeWorkspaceDir;
    const QString picked = FileDialogHelper::getExistingDirectory(this, QStringLiteral("Select Working Directory"), cur);
    if (!picked.isEmpty() && m_launchOptionsWorkDirEdit) { m_launchOptionsWorkDirEdit->setText(picked); persistLaunchOpts(); }
  });
  connect(m_launchOptionsStopAtMainCheck, &QCheckBox::toggled, this, &MainWindow::setStopAtMainOnLaunch);
  m_launchOptionsAct = wrapToolbarWidget(m_launchOptionsBtn);

  // Compact self-labeled MPI rank count spin box ("np: 8").
  m_rankCountSpin = createCompactToolbarSpinBox(toolbar, 80);
  m_rankCountSpin->setObjectName(QStringLiteral("toolbarRankSpin"));
  m_rankCountSpin->setPrefix(QStringLiteral("np: "));
  m_rankCountSpin->setRange(1, 1024);
  m_rankCountSpin->setValue(8);
  m_rankCountSpin->setFont(selectorFont);
  m_rankCountSpin->setToolTip(tr("MPI Rank Count (-np): number of parallel processes spawned when launching the target"));
  connect(m_rankCountSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
    if (!m_debugSessionActive && !m_previewFixtureOnly && m_serverRackView) m_serverRackView->setSessionIdle(val);
    syncRankCountChrome(val);
    syncExecutionScopeUi();
  });
  m_rankCountAct = wrapToolbarWidget(m_rankCountSpin);

  auto makeDbgAct = [&](const QString& text, const QString& obj, const QString& iconText,
                        const QKeySequence& ks, auto slot, bool addToBar = true) {
    auto* a = new QAction(text, this);
    a->setObjectName(obj);
    if (!iconText.isEmpty()) a->setIconText(iconText);
    if (!ks.isEmpty()) a->setShortcut(ks);
    connect(a, &QAction::triggered, this, slot);
    if (addToBar) toolbar->addAction(a);
    return a;
  };

  // Compact Build / Clean / Rebuild split button (#toolbarBuildSplitBtn).
  auto* toolbarBuildAct = makeDbgAct(QStringLiteral("Build Target"), QString(), QStringLiteral("Build"),
                                     QKeySequence(), &MainWindow::buildTargetWorkflow, false);
  toolbarBuildAct->setToolTip(tr("Build Active Target (Ctrl+B) - click arrow for Clean / Rebuild"));
  auto* buildSplitBtn = new QToolButton(toolbar);
  buildSplitBtn->setObjectName(QStringLiteral("toolbarBuildSplitBtn"));
  buildSplitBtn->setPopupMode(QToolButton::MenuButtonPopup);
  buildSplitBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  buildSplitBtn->setDefaultAction(toolbarBuildAct);
  auto* buildMenu = new QMenu(buildSplitBtn);
  buildMenu->addAction(tr("Build Target (Ctrl+B)"), this, &MainWindow::buildTargetWorkflow);
  buildMenu->addAction(tr("Clean Target"), this, &MainWindow::cleanTargetWorkflow);
  buildMenu->addAction(tr("Rebuild Target"), this, &MainWindow::rebuildTargetWorkflow);
  buildMenu->addAction(tr("Reconfigure Build Directory"), this, &MainWindow::reconfigureBuildWorkflow);
  buildSplitBtn->setMenu(buildMenu);
  m_buildSplitAct = wrapToolbarWidget(buildSplitBtn);

  // Run Action: Compiles active target on-demand, latches Running state only on valid launch, and pauses at main() or first BP.
  m_runAction = makeDbgAct(QStringLiteral("▶ Run Target"), QStringLiteral("actionRunTarget"), QStringLiteral("Run"), QKeySequence(), [this]() {
    m_sessionRestoredEmptyBps = false;
    if (!m_previewFixtureOnly && !ensureTargetBinaryCompiled()) { updateDebugToolbarState(); return; }
    startTargetWorkflow();
    updateDebugToolbarState();
  });

  // Multi-rank execution scope pill: All Ranks vs. Focused Rank k (shown automatically when ranks > 1).
  m_executionScopeCombo = new QComboBox(toolbar);
  m_executionScopeCombo->setObjectName(QStringLiteral("toolbarExecutionScopeCombo"));
  m_executionScopeCombo->setFont(selectorFont);
  m_executionScopeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_executionScopeCombo->setMinimumContentsLength(4);
  m_executionScopeCombo->setMinimumWidth(115); m_executionScopeCombo->setMaximumWidth(120); m_executionScopeCombo->setFixedHeight(26);
  using SubGrp = gridlock::core::hpc::RankSubGroupKind;
  m_executionScopeCombo->addItem(QStringLiteral("All Ranks"), static_cast<int>(SubGrp::AllRanks));
  m_executionScopeCombo->addItem(QStringLiteral("Rank 0"), static_cast<int>(SubGrp::FocusedRank));
  m_executionScopeCombo->addItem(QStringLiteral("Root (Rank 0)"), static_cast<int>(SubGrp::Root));
  m_executionScopeCombo->addItem(QStringLiteral("Workers (1..N-1)"), static_cast<int>(SubGrp::Workers));
  m_executionScopeCombo->addItem(QStringLiteral("Stopped"), static_cast<int>(SubGrp::Stopped));
  m_executionScopeCombo->addItem(QStringLiteral("Diverged"), static_cast<int>(SubGrp::Diverged));
  m_executionScopeCombo->addItem(QStringLiteral("Custom Subset..."), static_cast<int>(SubGrp::Custom));
  m_executionScopeCombo->setCurrentIndex(0);
  connect(m_executionScopeCombo, &QComboBox::currentIndexChanged, this, &MainWindow::handleExecutionScopeComboChanged);
  m_executionScopeAction = wrapToolbarWidget(m_executionScopeCombo);
  m_executionScopeAction->setVisible(false);

  // Continue (F5), Step Over (F10), Step Into (F11 + stepi/nexti menu), Step Out (Shift+F11), Pause, Pause All (F6), Stop (Shift+F5).
  m_continueAction = makeDbgAct(QStringLiteral("Continue"), QStringLiteral("debug.continue"), QStringLiteral("Cont"),
                                QKeySequence(Qt::Key_F5), &MainWindow::continueExecutionWorkflow);
  if (style()) m_continueAction->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
  connect(m_continueAction, &QAction::changed, this, &MainWindow::syncExecutionScopeUi);
  m_stepOverAction = makeDbgAct(QStringLiteral("Step Over"), QStringLiteral("debug.step_over"), QStringLiteral("Over"),
                                QKeySequence(Qt::Key_F10), &MainWindow::stepOverWorkflow);
  m_stepIntoAction = makeDbgAct(QStringLiteral("Step Into"), QStringLiteral("debug.step_into"), QStringLiteral("Into"),
                                QKeySequence(Qt::Key_F11), &MainWindow::stepIntoWorkflow);
  m_stepAction = makeDbgAct(QStringLiteral("Step Instruction (stepi)"), QStringLiteral("actionStepInstruction"),
                            QString(), QKeySequence(), &MainWindow::stepInstructionWorkflow, false);
  m_stepIntoMenu = new QMenu(this);
  m_stepIntoMenu->addAction(m_stepAction);
  QAction* nextiAct = m_stepIntoMenu->addAction(tr("Step Over Instruction (nexti) (Ctrl+Shift+F10)"), this,
                                                &MainWindow::nextInstructionWorkflow);
  nextiAct->setObjectName(QStringLiteral("actionToolbarNexti"));
  m_stepOutAction = makeDbgAct(QStringLiteral("Step Out"), QStringLiteral("debug.step_out"), QStringLiteral("Out"),
                               QKeySequence(Qt::SHIFT | Qt::Key_F11), &MainWindow::stepOutWorkflow);
  m_pauseAction = makeDbgAct(QStringLiteral("Pause"), QStringLiteral("actionPauseRank"), QStringLiteral("⏸"),
                             QKeySequence(), &MainWindow::pauseRankWorkflow);
  m_pauseAllAction = makeDbgAct(QStringLiteral("Pause All Ranks"), QStringLiteral("actionPauseAllRanks"),
                                QStringLiteral("⏸All"), QKeySequence(Qt::Key_F6), &MainWindow::pauseAllRanksWorkflow, false);
  auto* pauseAllBtn = new QToolButton(toolbar);
  pauseAllBtn->setObjectName(QStringLiteral("toolbarPauseAllRanksBtn"));
  pauseAllBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  pauseAllBtn->setDefaultAction(m_pauseAllAction);
  m_pauseAllTbAct = wrapToolbarWidget(pauseAllBtn, QStringLiteral("actionToolbarPauseAllRanks"));
  m_pauseAllTbAct->setVisible(false);
  m_stopAction = makeDbgAct(QStringLiteral("Stop Session"), QStringLiteral("debug.stop"), QStringLiteral("Stop"),
                            QKeySequence(Qt::SHIFT | Qt::Key_F5), &MainWindow::stopTargetWorkflow);

  // Time-travel Record button next to stepping group (Step Back & Rev Continue stay hidden until recording is active).
  auto* recBtn = new QPushButton(tr("Rec"), toolbar);
  recBtn->setObjectName(QStringLiteral("toolbarRecordHistoryBtn"));
  recBtn->setCheckable(true);
  auto* sbBtn = new QPushButton(tr("↶ Back"), toolbar);
  sbBtn->setObjectName(QStringLiteral("toolbarStepBackBtn"));
  auto* rcBtn = new QPushButton(tr("⏮ Rev"), toolbar);
  rcBtn->setObjectName(QStringLiteral("toolbarReverseContinueBtn"));
  m_recordHistoryAct = wrapToolbarWidget(recBtn);
  m_stepBackTbAct = wrapToolbarWidget(sbBtn, QStringLiteral("actionToolbarStepBack"));
  m_stepBackTbAct->setVisible(false);
  m_revContinueTbAct = wrapToolbarWidget(rcBtn, QStringLiteral("actionToolbarReverseContinue"));
  m_revContinueTbAct->setVisible(false);
  connect(recBtn, &QPushButton::toggled, this, [this](bool on) { if (m_coordinator) m_coordinator->setReverseRecordingEnabled(activeSteppingRank(), on); updateDebugToolbarState(); });
  connect(sbBtn, &QPushButton::clicked, this, [this]() { reverseStepOverWorkflow(); });
  connect(rcBtn, &QPushButton::clicked, this, [this]() { reverseContinueWorkflow(); });

  // History back/forward navigation buttons (< / >) and Alt+Left/Right shortcuts.
  auto makeNavBtn = [&](const QString& label, const QString& obj, const QString& actObj, const QString& tip, auto slot, QAction** outAct) {
    auto* btn = new QPushButton(label, toolbar);
    btn->setObjectName(obj); btn->setFixedSize(20, 26); btn->setEnabled(false);
    btn->setAttribute(Qt::WA_AlwaysShowToolTips, true); btn->setToolTip(tip);
    connect(btn, &QPushButton::clicked, this, slot);
    *outAct = wrapToolbarWidget(btn, actObj);
    (*outAct)->setVisible(false);
    return btn;
  };
  m_navBackBtn = makeNavBtn(QStringLiteral("<"), QStringLiteral("navBackButton"), QStringLiteral("actionToolbarNavBack"), QStringLiteral("Navigate Back in Address History (Alt+Left)"), &MainWindow::navigateBack, &m_navBackTbAct);
  m_navForwardBtn = makeNavBtn(QStringLiteral(">"), QStringLiteral("navForwardButton"), QStringLiteral("actionToolbarNavForward"), QStringLiteral("Navigate Forward in Address History (Alt+Right)"), &MainWindow::navigateForward, &m_navForwardTbAct);
  connect(new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Left), this), &QShortcut::activated, this, &MainWindow::navigateBack);
  connect(new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Right), this), &QShortcut::activated, this, &MainWindow::navigateForward);

  // Global Search Everywhere pill button (#toolbarSearchEverywhereBtn) advertising Double Shift / Ctrl+P.
  auto* searchEverywhereBtn = new QPushButton(QString(), toolbar);
  searchEverywhereBtn->setObjectName(QStringLiteral("toolbarSearchEverywhereBtn"));
  searchEverywhereBtn->setIcon(makeSearchMagnifierIcon());
  searchEverywhereBtn->setIconSize(QSize(16, 16));
  searchEverywhereBtn->setMinimumSize(26, 24);
  searchEverywhereBtn->setFixedSize(26, 26);
  searchEverywhereBtn->setStyleSheet(QStringLiteral("QPushButton#toolbarSearchEverywhereBtn { min-width: 24px; min-height: 24px; padding: 1px 2px; }"));
  searchEverywhereBtn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  searchEverywhereBtn->setToolTip(tr("Search Everywhere (Double Shift / Ctrl+P)"));
  connect(searchEverywhereBtn, &QPushButton::clicked, this, [this]() { openSearchEverywhere(0); });
  m_searchEverywhereAct = wrapToolbarWidget(searchEverywhereBtn);

  m_seekBar = new QLineEdit(toolbar);
  m_seekBar->setObjectName("cutterSeekBar");
  m_seekBar->setPlaceholderText(tr("Search Everywhere (Double Shift / Ctrl+P)"));
  m_seekBar->setToolTip(tr("Search Everywhere (Double Shift / Ctrl+P) - or Go to Address / Symbol (Ctrl+G)"));
  m_seekBar->setFixedHeight(26); m_seekBar->setFixedWidth(40);
  m_seekBarTbAct = wrapToolbarWidget(m_seekBar, QStringLiteral("actionToolbarSeekBar"));
  m_seekBarTbAct->setVisible(false);
  connect(m_seekBar, &QLineEdit::returnPressed, this, [this]() { seekToAddressOrExpression(m_seekBar->text()); });

  // Mount one-click Workspace Perspective Switcher (SOURCE | DEBUG | BINARY | MPI) before initial toolbar build.
  const QString pStyle = QStringLiteral(
      "QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 2px; padding: 0px 2px; margin: 0px; min-width: 0px; font-size: 7.5pt; font-weight: 700; min-height: 20px; max-height: 20px; }"
      " QPushButton:hover { background: %4; color: %5; border-color: %6; }"
      " QPushButton:checked { background: %6; color: %7; border: 1px solid %6; }")
                             .arg(lpPal.headerHex, lpPal.mutedTextHex, lpPal.borderHex, lpPal.hoverHex,
                                  lpPal.textHex, lpPal.accentHex, lpPal.accentTextHex);
  auto makePerspBtn = [&](const QString& label, const QString& obj, const QString& persp, const QString& tip, bool chk) {
    auto* b = new QPushButton(label, toolbar);
    b->setObjectName(obj); b->setCheckable(true); b->setChecked(chk); b->setToolTip(tip); b->setStyleSheet(pStyle);
    connect(b, &QPushButton::clicked, this, [this, persp]() { setWorkspacePerspective(persp); });
    auto* wa = new QWidgetAction(this);
    wa->setDefaultWidget(b);
    m_perspActs.append(wa);
    return b;
  };
  m_perspSourceBtn = makePerspBtn(QStringLiteral("SOURCE"), QStringLiteral("perspectiveSourceBtn"), QStringLiteral("Source"), QStringLiteral("Source Perspective (Alt+1) - full-width editor without debug clutter"), true);
  m_perspDebugBtn = makePerspBtn(QStringLiteral("DEBUG"), QStringLiteral("perspectiveDebugBtn"), QStringLiteral("Debug"), QStringLiteral("Debug Perspective (Alt+2) - source editor + Variables & Call Stack"), false);
  m_perspBinaryBtn = makePerspBtn(QStringLiteral("BINARY"), QStringLiteral("perspectiveBinaryBtn"), QStringLiteral("Binary"), QStringLiteral("Binary Perspective (Alt+3) - CFG disassembly & Decompiler"), false);
  m_perspMpiBtn = makePerspBtn(QStringLiteral("MPI"), QStringLiteral("perspectiveMpiBtn"), QStringLiteral("MPI"), QStringLiteral("MPI Perspective (Alt+8) - topology & collective diagnostics"), false);

  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.registerToolbarLayoutListener(this, [this](const QStringList& layout) { rebuildToolbarFromLayout(layout); });
  rebuildToolbarFromLayout(cfg.toolbarLayout());

  // Secondary toolbar break for interactive address space navigation ribbon (hidden until Binary perspective / DisassemblyView).
  addToolBarBreak(Qt::TopToolBarArea);
  QToolBar* navToolbar = addToolBar("Address Space Navigation");
  navToolbar->setObjectName("AddressNavToolbar"); navToolbar->setMovable(true); navToolbar->setFloatable(false);
  navToolbar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
  navToolbar->setMinimumHeight(22); navToolbar->setMaximumHeight(22); navToolbar->setContentsMargins(0, 0, 0, 0);
  m_addressNavBar = createAddressSpaceNavBar(this, navToolbar);
  m_addressNavBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  new DynamicAddressRibbonFilter(m_addressNavBar, [this](uint64_t addr) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'))); });
  navToolbar->addWidget(m_addressNavBar);
  navToolbar->setVisible(false);
}

namespace {

struct ToolbarActionEntry {
  QString id;
  bool isSingleton = true;
  std::function<void(QToolBar*)> insert;
};

QString canonicalToolbarItemId(const QString& raw) {
  const QString t = raw.trimmed();
  const QString low = t.toLower();
  static const QHash<QString, QString> kAliases = {
      {QStringLiteral("build.target_selector"), QStringLiteral("target_selector")},
      {QStringLiteral("build.launch_options"), QStringLiteral("config_menu")},
      {QStringLiteral("mpi.rank_spin"), QStringLiteral("rank_spin")},
      {QStringLiteral("build.target"), QStringLiteral("build")},
      {QStringLiteral("debug.start"), QStringLiteral("run")},
      {QStringLiteral("debug.continue"), QStringLiteral("continue")},
      {QStringLiteral("debug.step_over"), QStringLiteral("step_over")},
      {QStringLiteral("debug.step_into"), QStringLiteral("step_into")},
      {QStringLiteral("debug.step_out"), QStringLiteral("step_out")},
      {QStringLiteral("debug.pause"), QStringLiteral("pause")},
      {QStringLiteral("debug.stop"), QStringLiteral("stop")},
      {QStringLiteral("debug.record"), QStringLiteral("record")},
      {QStringLiteral("nav.address_bar"), QStringLiteral("address_nav")},
      {QStringLiteral("nav.search_everywhere"), QStringLiteral("search_everywhere")},
      {QStringLiteral("view.perspectives"), QStringLiteral("perspectives")},
      {QStringLiteral("file.open_workspace"), QStringLiteral("open_workspace")},
  };
  if (kAliases.contains(low)) return kAliases.value(low);
  if (t.startsWith(QStringLiteral("pluginCmd_")) || t.startsWith(QStringLiteral("pluginMenuAct_")) ||
      t.startsWith(QStringLiteral("plugin:"))) {
    return t;
  }
  return low;
}

}  // namespace

/** @brief Rebuilds `#MainToolbar` item ordering, visibility, spacers, and separators from @p layout. */
void MainWindow::rebuildToolbarFromLayout(const QStringList& layout) {
  auto* toolbar = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  if (!toolbar) return;
  setProperty("gl_toolbar_rebuild_count", property("gl_toolbar_rebuild_count").toInt() + 1);

  for (QAction* da : m_dynamicToolbarActions) { toolbar->removeAction(da); delete da; }
  m_dynamicToolbarActions.clear();
  for (const QPointer<QWidget>& dw : m_dynamicToolbarWidgets) { if (dw) delete dw.data(); }
  m_dynamicToolbarWidgets.clear();

  for (QAction* act : toolbar->actions()) {
    toolbar->removeAction(act);
    if (act && act->isSeparator() && act->parent() == toolbar) delete act;
  }
  toolbar->clear();

  auto hideWa = [toolbar](QAction* a) {
    if (auto* wa = qobject_cast<QWidgetAction*>(a)) {
      wa->setVisible(false);
      if (QWidget* w = wa->defaultWidget()) {
        if (w->parentWidget() != toolbar) w->setParent(toolbar);
        w->hide();
      }
    }
  };
  for (QAction* a : {m_targetSelectorAct, m_launchConfigSelectorAct, m_launchOptionsAct, m_rankCountAct, m_buildSplitAct,
                     m_executionScopeAction, m_pauseAllTbAct, m_recordHistoryAct, m_stepBackTbAct,
                     m_revContinueTbAct, m_navBackTbAct, m_navForwardTbAct, m_searchEverywhereAct,
                     m_seekBarTbAct}) {
    hideWa(a);
  }
  for (QAction* pa : m_perspActs) hideWa(pa);

  auto showAndAddWa = [toolbar](QAction* a) {
    if (!a) return;
    toolbar->addAction(a);
    a->setVisible(true);
    if (auto* wa = qobject_cast<QWidgetAction*>(a); wa && wa->defaultWidget()) wa->defaultWidget()->show();
  };

  bool hasAddressNavInLayout = false;
  QHash<QString, ToolbarActionEntry> registry;
  auto regSingle = [&](const QString& id, std::function<void(QToolBar*)> fn) {
    registry.insert(id, ToolbarActionEntry{id, true, std::move(fn)});
  };

  regSingle(QStringLiteral("target_selector"), [&](QToolBar*) { showAndAddWa(m_targetSelectorAct); showAndAddWa(m_launchConfigSelectorAct); });
  regSingle(QStringLiteral("config_menu"), [&](QToolBar*) { showAndAddWa(m_launchOptionsAct); });
  regSingle(QStringLiteral("rank_spin"), [&](QToolBar*) { showAndAddWa(m_rankCountAct); });
  regSingle(QStringLiteral("build"), [&](QToolBar*) { showAndAddWa(m_buildSplitAct); });
  regSingle(QStringLiteral("run"), [&](QToolBar* tb) {
    if (m_runAction) tb->addAction(m_runAction);
    if (m_executionScopeAction) tb->addAction(m_executionScopeAction);
  });
  regSingle(QStringLiteral("continue"), [&](QToolBar* tb) { if (m_continueAction) tb->addAction(m_continueAction); });
  regSingle(QStringLiteral("step_over"), [&](QToolBar* tb) { if (m_stepOverAction) tb->addAction(m_stepOverAction); });
  regSingle(QStringLiteral("step_into"), [&](QToolBar* tb) { if (m_stepIntoAction) tb->addAction(m_stepIntoAction); });
  regSingle(QStringLiteral("step_out"), [&](QToolBar* tb) { if (m_stepOutAction) tb->addAction(m_stepOutAction); });
  regSingle(QStringLiteral("pause"), [&](QToolBar* tb) {
    if (m_pauseAction) tb->addAction(m_pauseAction);
    if (m_pauseAllTbAct) tb->addAction(m_pauseAllTbAct);
  });
  regSingle(QStringLiteral("stop"), [&](QToolBar* tb) { if (m_stopAction) tb->addAction(m_stopAction); });
  regSingle(QStringLiteral("record"), [&](QToolBar* tb) {
    showAndAddWa(m_recordHistoryAct);
    if (m_stepBackTbAct) tb->addAction(m_stepBackTbAct);
    if (m_revContinueTbAct) tb->addAction(m_revContinueTbAct);
  });
  regSingle(QStringLiteral("address_nav"), [&](QToolBar* tb) {
    if (m_navBackTbAct) tb->addAction(m_navBackTbAct);
    if (m_navForwardTbAct) tb->addAction(m_navForwardTbAct);
    if (m_seekBarTbAct) tb->addAction(m_seekBarTbAct);
    hasAddressNavInLayout = true;
  });
  regSingle(QStringLiteral("search_everywhere"), [&](QToolBar*) { showAndAddWa(m_searchEverywhereAct); });
  regSingle(QStringLiteral("perspectives"), [&](QToolBar*) { for (QAction* pa : m_perspActs) showAndAddWa(pa); });
  regSingle(QStringLiteral("open_workspace"), [&](QToolBar* tb) {
    if (auto* openWsAct = findChild<QAction*>(QStringLiteral("file.open_workspace"))) tb->addAction(openWsAct);
  });

  if (m_toolsPluginsMenu) {
    auto registerMenuPluginActions = [&](const auto& self, QMenu* menu) -> void {
      if (!menu) return;
      for (QAction* act : menu->actions()) {
        if (!act) continue;
        if (QMenu* sub = act->menu()) { self(self, sub); continue; }
        const QString obj = act->objectName();
        if (obj.startsWith(QStringLiteral("pluginCmd_")) || obj.startsWith(QStringLiteral("pluginMenuAct_"))) {
          auto fn = [act](QToolBar* tb) { tb->addAction(act); };
          registry.insert(obj, ToolbarActionEntry{obj, true, fn});
          registry.insert(obj.toLower(), ToolbarActionEntry{obj, true, fn});
          if (const int us = obj.indexOf(QLatin1Char('_')); us > 0) {
            const QString bare = obj.mid(us + 1);
            registry.insert(QStringLiteral("plugin:") + bare, ToolbarActionEntry{obj, true, fn});
            registry.insert(QStringLiteral("plugin:") + bare.toLower(), ToolbarActionEntry{obj, true, fn});
          }
        }
      }
    };
    registerMenuPluginActions(registerMenuPluginActions, m_toolsPluginsMenu);
  }

  const QStringList effective =
      layout.isEmpty() ? gridlock::core::ConfigManager::defaultToolbarLayout() : layout;
  QSet<QString> insertedSingletons;
  for (int i = 0; i < effective.size(); ++i) {
    const QString tok = canonicalToolbarItemId(effective.at(i));
    if (tok == QStringLiteral("separator")) {
      m_dynamicToolbarActions.append(toolbar->addSeparator());
    } else if (tok == QStringLiteral("spacer")) {
      auto* sp = new QWidget(toolbar);
      sp->setObjectName(QStringLiteral("toolbarFixedSpacer"));
      sp->setFixedSize(24, 26);
      sp->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
      sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
      m_dynamicToolbarActions.append(toolbar->addWidget(sp));
      sp->show();
      m_dynamicToolbarWidgets.append(sp);
    } else if (tok == QStringLiteral("flex_spacer")) {
      bool hasVisibleControlAfter = false;
      for (int j = i + 1; j < effective.size(); ++j) {
        const QString nxt = canonicalToolbarItemId(effective.at(j));
        if (registry.contains(nxt) && (nxt != QStringLiteral("perspectives") || !m_perspActs.isEmpty())) {
          hasVisibleControlAfter = true;
          break;
        }
      }
      if (hasVisibleControlAfter) {
        auto* sp = new QWidget(toolbar);
        sp->setObjectName(QStringLiteral("toolbarFlexSpacer"));
        sp->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        sp->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
        m_dynamicToolbarActions.append(toolbar->addWidget(sp));
        sp->show();
        m_dynamicToolbarWidgets.append(sp);
      }
    } else if (registry.contains(tok)) {
      const auto& entry = registry[tok];
      if (entry.isSingleton && insertedSingletons.contains(entry.id)) continue;
      if (entry.isSingleton) insertedSingletons.insert(entry.id);
      if (entry.insert) entry.insert(toolbar);
    }
  }

  QApplication::sendPostedEvents(toolbar, QEvent::LayoutRequest);
  if (QLayout* tbLay = toolbar->layout()) { tbLay->invalidate(); tbLay->activate(); }

  if (QWidget* runBtn = toolbar->widgetForAction(m_runAction)) runBtn->setObjectName(QStringLiteral("toolbarRunTargetBtn"));
  if (auto* contBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_continueAction))) {
    contBtn->setObjectName(QStringLiteral("toolbarContinueBtn"));
    contBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    contBtn->setStyleSheet(QStringLiteral("QToolButton { padding: 1px 2px; }"));
  }
  if (auto* intoBtn = qobject_cast<QToolButton*>(toolbar->widgetForAction(m_stepIntoAction))) {
    intoBtn->setObjectName(QStringLiteral("toolbarStepIntoBtn"));
    intoBtn->setPopupMode(QToolButton::MenuButtonPopup);
    intoBtn->setMenu(m_stepIntoMenu);
  }
  for (QToolButton* btn : toolbar->findChildren<QToolButton*>()) {
    btn->setFixedHeight(26); btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  }
  for (QPushButton* btn : toolbar->findChildren<QPushButton*>()) {
    if (!btn->objectName().startsWith(QStringLiteral("perspective"))) btn->setFixedHeight(26);
    btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  }

  updateDebugToolbarState();
  syncExecutionScopeUi();
  const bool isBin = hasAddressNavInLayout &&
                     (m_workspacePerspective == WorkspacePerspective::Binary);
  for (QAction* binAct : {m_navBackTbAct, m_navForwardTbAct, m_seekBarTbAct}) {
    if (!binAct) continue;
    binAct->setVisible(isBin);
    if (auto* wa = qobject_cast<QWidgetAction*>(binAct); wa && wa->defaultWidget()) wa->defaultWidget()->setVisible(isBin);
  }
  if (QLayout* tbLay = toolbar->layout()) { tbLay->invalidate(); tbLay->activate(); }
  QApplication::sendPostedEvents(toolbar, QEvent::LayoutRequest);
}

/** @brief Synchronizes #MainToolbar action enablement, state-aware tooltips, and reverse-debug controls. */
void MainWindow::updateDebugToolbarState() {
  const bool active = m_debugSessionActive;
  const QString idleWhy = QStringLiteral(" - unavailable while idle (click ▶ Run first)");
  if (m_runAction) {
    m_runAction->setEnabled(true);
    m_runAction->setCheckable(false);
    m_runAction->setProperty("gl_latched", active);
    m_runAction->setText(active ? QStringLiteral("● Running") : QStringLiteral("▶ Run Target"));
    m_runAction->setIconText(active ? QStringLiteral("● Running") : QStringLiteral("▶ Run"));
    m_runAction->setToolTip(active ? QStringLiteral("Target Session Active - click ■ Stop (Shift+F5) to end session")
                                   : QStringLiteral("Run Target (Alt+R) - compile if needed and launch MPI debug session"));
  }
  auto syncAct = [&](QAction* a, const QString& onTip, const QString& name) { if (a) { a->setEnabled(active); a->setToolTip(active ? onTip : (name + idleWhy)); } };
  syncAct(m_continueAction, QStringLiteral("Continue Execution (F5) - resume suspended ranks until the next breakpoint"), QStringLiteral("Continue Execution (F5)"));
  syncAct(m_stepOverAction, QStringLiteral("Step Over (F10) - execute current source line without entering callees"), QStringLiteral("Step Over (F10)"));
  syncAct(m_stepIntoAction, QStringLiteral("Step Into (F11) - step into called function (click arrow for stepi / nexti)"), QStringLiteral("Step Into (F11)"));
  syncAct(m_stepOutAction, QStringLiteral("Step Out (Shift+F11) - finish current stack frame and pause in caller"), QStringLiteral("Step Out (Shift+F11)"));
  syncAct(m_stepAction, QStringLiteral("Step Instruction (stepi) - execute one machine instruction"), QStringLiteral("Step Instruction (stepi)"));
  syncAct(findChild<QAction*>(QStringLiteral("actionNextInstruction")), QStringLiteral("Step Over Instruction (nexti) (Ctrl+Shift+F10) - step machine instruction over CALL"), QStringLiteral("Step Over Instruction (nexti) (Ctrl+Shift+F10)"));
  syncAct(findChild<QAction*>(QStringLiteral("actionToolbarNexti")), QStringLiteral("Step Over Instruction (nexti) (Ctrl+Shift+F10) - step machine instruction over CALL"), QStringLiteral("Step Over Instruction (nexti) (Ctrl+Shift+F10)"));
  syncAct(m_pauseAction, QStringLiteral("Pause Focused Rank - interrupt execution on the active MPI rank"), QStringLiteral("Pause Focused Rank"));
  syncAct(m_stopAction, QStringLiteral("Stop Session (Shift+F5) - terminate active debugging session"), QStringLiteral("Stop Session (Shift+F5)"));
  if (m_stopAction && m_remoteAttachSession) m_stopAction->setEnabled(true);
  if (m_stopAction && m_hpcBackend) {
    if (auto* slurm = dynamic_cast<gridlock::core::LocalSlurmBackend*>(m_hpcBackend); slurm && slurm->isJobActive()) {
      m_stopAction->setEnabled(true);
    }
  }
  auto syncBtn = [&](QWidget* w, const QString& onTip, const QString& name) { if (w) { w->setEnabled(active); w->setToolTip(active ? onTip : (name + idleWhy)); } };
  syncBtn(findChild<QPushButton*>(QStringLiteral("disasmStepiBtn")), QStringLiteral("Step Instruction (stepi) - execute one machine instruction"), QStringLiteral("Step Instruction (stepi)"));
  syncBtn(findChild<QPushButton*>(QStringLiteral("disasmNextiBtn")), QStringLiteral("Next Instruction (nexti) (Ctrl+Shift+F10)"), QStringLiteral("Next Instruction (nexti) (Ctrl+Shift+F10)"));
  syncBtn(findChild<QPushButton*>(QStringLiteral("addHardwareWatchpointBtn")), QStringLiteral("Arm CPU Hardware Data Watchpoint (Write / Read / R/W)"), QStringLiteral("Add Hardware Watchpoint"));
  if (auto* wpCombo = findChild<QComboBox*>(QStringLiteral("watchpointAccessCombo"))) wpCombo->setEnabled(active);
  if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) {
    const bool recOn = active && (m_coordinator ? m_coordinator->isReverseRecordingEnabled(activeSteppingRank()) : recBtn->isChecked());
    if (recBtn->isChecked() != recOn) { recBtn->blockSignals(true); recBtn->setChecked(recOn); recBtn->blockSignals(false); }
    recBtn->setEnabled(active);
    recBtn->setToolTip(active ? (recOn ? QStringLiteral("Time-Travel Recording Active - click to stop recording")
                                       : QStringLiteral("Record Execution History - enable reverse stepping on focused rank"))
                              : (QStringLiteral("Record Execution History") + idleWhy));
    if (auto* sbAct = findChild<QAction*>(QStringLiteral("actionToolbarStepBack"))) sbAct->setVisible(recOn);
    if (auto* rcAct = findChild<QAction*>(QStringLiteral("actionToolbarReverseContinue"))) rcAct->setVisible(recOn);
    if (auto* sbBtn = findChild<QPushButton*>(QStringLiteral("toolbarStepBackBtn"))) {
      sbBtn->setVisible(recOn); sbBtn->setEnabled(recOn);
      sbBtn->setToolTip(tr("Step Back - reverse step over previous source line (-exec-next --reverse)"));
    }
    if (auto* rcBtn = findChild<QPushButton*>(QStringLiteral("toolbarReverseContinueBtn"))) {
      rcBtn->setVisible(recOn); rcBtn->setEnabled(recOn);
      rcBtn->setToolTip(tr("Reverse Continue - run backward to previous breakpoint (-exec-continue --reverse)"));
    }
  }
  if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_addressNavBar)) rf->updateFromBinaryAndSession(m_elfInspector.get(), active);
}

/** @brief Checks whether the toolbar Run Target button is currently latched in Running state. */
bool MainWindow::isRunButtonLatched() const { return m_debugSessionActive && m_runAction && m_runAction->property("gl_latched").toBool(); }

/** @brief Populates View menu toolbar/split/dock toggle actions and clears legacy geometry keys. */
void MainWindow::registerViewMenuToolbarAndDockActions() {
  QMenu* viewMenu = m_viewMenu ? m_viewMenu : findChild<QMenu*>(QStringLiteral("menuView"));
  if (!viewMenu && menuBar()) {
    for (QAction* action : menuBar()->actions()) {
      if (action->menu() && (action->menu()->objectName() == QLatin1String("menuView") ||
                             action->text().remove(QLatin1Char('&')).compare(QStringLiteral("View"), Qt::CaseInsensitive) == 0)) {
        viewMenu = action->menu(); break;
      }
    }
  }
  if (viewMenu) {
    m_viewMenu = viewMenu;
    for (QAction* act : viewMenu->actions()) {
      if (act && act->objectName() != QLatin1String("actionCommandPalette")) {
        viewMenu->removeAction(act);
        if (act->parent() == viewMenu) delete act;
      }
    }
    if (auto* oldTbMenu = viewMenu->findChild<QMenu*>(QStringLiteral("menuViewToolbars"), Qt::FindDirectChildrenOnly)) delete oldTbMenu;
    QMenu* toolbarsMenu = viewMenu->addMenu(tr("Toolbars"));
    toolbarsMenu->setObjectName(QStringLiteral("menuViewToolbars"));
    for (auto* tb : findChildren<QToolBar*>()) { tb->setMovable(true); toolbarsMenu->addAction(tb->toggleViewAction()); }
    toolbarsMenu->addSeparator();
    toolbarsMenu->addAction(tr("Reset Toolbars"), this, [this]() {
      gridlock::core::ConfigManager::instance().setToolbarLayout(gridlock::core::ConfigManager::defaultToolbarLayout());
      auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
      auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
      const QList<QToolBar*> allTbs = findChildren<QToolBar*>();
      for (auto* tb : allTbs) removeToolBar(tb);
      if (mainTb) {
        mainTb->setOrientation(Qt::Horizontal); mainTb->setMinimumHeight(28); mainTb->setMaximumHeight(32);
        addToolBar(Qt::TopToolBarArea, mainTb); mainTb->setVisible(true);
      }
      if (navTb) {
        addToolBarBreak(Qt::TopToolBarArea); navTb->setOrientation(Qt::Horizontal);
        addToolBar(Qt::TopToolBarArea, navTb);
        navTb->setVisible(m_workspacePerspective == WorkspacePerspective::Binary ||
                          (m_disassemblyView && !static_cast<QWidget*>(m_disassemblyView)->isHidden()));
      }
      for (auto* tb : allTbs) if (tb != mainTb && tb != navTb) { addToolBar(Qt::TopToolBarArea, tb); tb->setVisible(true); }
    });
    viewMenu->addSeparator();
    viewMenu->addAction(tr("Split Editor Right"), this, [this]() { if (m_editorTabManager) m_editorTabManager->splitEditor(Qt::Horizontal); });
    viewMenu->addAction(tr("Split Editor Down"), this, [this]() { if (m_editorTabManager) m_editorTabManager->splitEditor(Qt::Vertical); });
    viewMenu->addAction(tr("Close Split"), this, [this]() { if (m_editorTabManager) m_editorTabManager->closeSplit(); });
    viewMenu->addSeparator();
    auto* redockAct = viewMenu->addAction(tr("Redock All Floating Panels"), this, &MainWindow::redockAllFloatingPanels);
    redockAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
  }
  for (auto* dock : findChildren<QDockWidget*>()) {
    if (viewMenu) viewMenu->addAction(dock->toggleViewAction());
    dock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    dock->setContentsMargins(0, 0, 0, 0);
    if (QWidget* inner = dock->widget()) {
      inner->setContentsMargins(0, 0, 0, 0);
      if (inner->layout()) { inner->layout()->setContentsMargins(0, 0, 0, 0); inner->layout()->setSpacing(0); }
    }
  }
  QSettings settings("gridlock", "debugger");
  settings.remove("MainWindow/Geometry_v8"); settings.remove("MainWindow/State_v8");
  settings.remove("MainWindow/Splitter_v8_MasterHorizontalSplitter"); settings.remove("MainWindow/Splitter_v8_MainVerticalSplitter");
}

}  // namespace gridlock::ui
