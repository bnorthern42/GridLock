/**
 * @file MainWindowToolbar.cpp
 * @brief Primary debugger toolbar construction, HiDPI vector toolbar icons, Launch Options popover,
 *        and execution control state synchronization.
 *
 * Implements `makeToolbarVectorIcon`, `MainWindow::setupUi`, `applyCutterWorkspaceLayout`,
 * `setupToolbar`, `refreshToolbarIcons`, `updateDebugToolbarState`, and `isRunButtonLatched`.
 * Dynamic layout rebuilding, button metric sizing, and View-menu registration live in
 * `MainWindowToolbarLayout.cpp`.
 */

#include "../../core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../core/mpi/MpiLimits.hpp"
#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"
#include "../EditorTabManager.hpp"
#include "../views/editor/SourceCodeView.hpp"

#include <algorithm>

#include <QActionGroup>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>

#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../style/WorkstationProxyStyle.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/mpi/ServerRackView.hpp"

namespace gridlock::ui {

QComboBox* createCompactToolbarComboBox(QWidget* parent, int width);
QSpinBox* createCompactToolbarSpinBox(QWidget* parent, int width);

/**
 * @brief Renders a crisp HiDPI (`@2x` DPR) anti-aliased `QPainter` vector icon for `#MainToolbar`.
 * @param kind Logical icon identifier (`"run"`, `"running"`, `"continue"`, `"pause"`, `"pause_all"`,
 *             `"stop"`, `"record"`, `"step_back"`, `"reverse_continue"`, `"search"`).
 * @param color Foreground stroke/fill color routed from `ThemeManager::activePalette()`.
 */
QIcon makeToolbarVectorIcon(QStringView kind, const QColor& color, int logicalPx) {
  const int resolvedPx = (logicalPx > 0) ? logicalPx : ((kind == u"search") ? 16 : 12);
  const int basePx = (kind == u"search" && logicalPx == 12) ? 16 : resolvedPx;
  QPixmap pm(basePx * 2, basePx * 2);
  pm.setDevicePixelRatio(2.0);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);

  if (kind == u"search") {
    p.scale(basePx / 16.0, basePx / 16.0);
    p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
    p.drawEllipse(QRectF(2.5, 2.5, 8.2, 8.2)); p.drawLine(QPointF(9.6, 9.6), QPointF(13.6, 13.6));
  } else {
    p.scale(basePx / 12.0, basePx / 12.0);
    if (kind == u"run") {
      p.setPen(Qt::NoPen); p.setBrush(color); p.drawPolygon(QPolygonF({QPointF(2.5, 1.6), QPointF(10.3, 6.0), QPointF(2.5, 10.4)}));
    } else if (kind == u"running") {
      p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(QRectF(2.4, 2.4, 7.2, 7.2));
    } else if (kind == u"continue") {
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawRoundedRect(QRectF(1.5, 1.9, 1.9, 8.2), 0.5, 0.5); p.drawPolygon(QPolygonF({QPointF(4.6, 1.9), QPointF(10.6, 6.0), QPointF(4.6, 10.1)}));
    } else if (kind == u"pause") {
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawRoundedRect(QRectF(2.2, 1.9, 2.6, 8.2), 0.6, 0.6); p.drawRoundedRect(QRectF(7.2, 1.9, 2.6, 8.2), 0.6, 0.6);
    } else if (kind == u"pause_all") {
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawRoundedRect(QRectF(1.3, 1.9, 2.1, 8.2), 0.5, 0.5); p.drawRoundedRect(QRectF(4.7, 1.9, 2.1, 8.2), 0.5, 0.5);
      p.drawRoundedRect(QRectF(8.6, 2.3, 2.1, 2.1), 0.4, 0.4); p.drawRoundedRect(QRectF(8.6, 5.1, 2.1, 2.1), 0.4, 0.4); p.drawRoundedRect(QRectF(8.6, 7.9, 2.1, 2.1), 0.4, 0.4);
    } else if (kind == u"stop") {
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawRoundedRect(QRectF(2.2, 2.2, 7.6, 7.6), 1.0, 1.0);
    } else if (kind == u"step_over") {
      p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      QPainterPath arc; arc.moveTo(1.9, 7.5); arc.cubicTo(2.3, 2.3, 9.2, 2.3, 9.9, 7.1); p.drawPath(arc);
      p.drawLine(QPointF(9.9, 7.1), QPointF(7.6, 5.3)); p.drawLine(QPointF(9.9, 7.1), QPointF(10.7, 4.7));
      p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(QRectF(4.6, 8.2, 2.8, 2.8));
    } else if (kind == u"step_into") {
      p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(6.0, 1.7), QPointF(6.0, 7.5));
      p.drawLine(QPointF(6.0, 7.5), QPointF(3.5, 5.1)); p.drawLine(QPointF(6.0, 7.5), QPointF(8.5, 5.1));
      p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(QRectF(4.6, 8.6, 2.8, 2.8));
    } else if (kind == u"step_out") {
      p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(6.0, 8.1), QPointF(6.0, 2.1));
      p.drawLine(QPointF(6.0, 2.1), QPointF(3.5, 4.5)); p.drawLine(QPointF(6.0, 2.1), QPointF(8.5, 4.5));
      p.drawLine(QPointF(2.2, 10.1), QPointF(9.8, 10.1));
    } else if (kind == u"run_to_cursor") {
      p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(1.7, 6.0), QPointF(7.2, 6.0));
      p.drawLine(QPointF(7.2, 6.0), QPointF(4.8, 3.6)); p.drawLine(QPointF(7.2, 6.0), QPointF(4.8, 8.4));
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawRoundedRect(QRectF(8.8, 1.9, 1.8, 8.2), 0.5, 0.5);
    } else if (kind == u"record") {
      p.setPen(QPen(color, 1.35)); p.setBrush(Qt::NoBrush);
      p.drawEllipse(QRectF(1.8, 1.8, 8.4, 8.4));
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawEllipse(QRectF(4.0, 4.0, 4.0, 4.0));
    } else if (kind == u"step_back") {
      p.setPen(QPen(color, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      QPainterPath arc; arc.moveTo(9.8, 9.2); arc.cubicTo(9.8, 5.2, 7.6, 3.2, 3.2, 3.6); p.drawPath(arc);
      p.drawLine(QPointF(3.0, 3.6), QPointF(5.5, 1.6)); p.drawLine(QPointF(3.0, 3.6), QPointF(5.4, 6.0));
    } else if (kind == u"reverse_continue") {
      p.setPen(Qt::NoPen); p.setBrush(color);
      p.drawPolygon(QPolygonF({QPointF(6.2, 2.2), QPointF(1.4, 6.0), QPointF(6.2, 9.8)}));
      p.drawPolygon(QPolygonF({QPointF(10.8, 2.2), QPointF(6.0, 6.0), QPointF(10.8, 9.8)}));
    } else if (kind == u"win_minimize") {
      p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap)); p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(2.2, 6.5), QPointF(9.8, 6.5));
    } else if (kind == u"win_maximize") {
      p.setPen(QPen(color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(QRectF(2.2, 2.2, 7.6, 7.6), 1.0, 1.0);
    } else if (kind == u"win_restore") {
      p.setPen(QPen(color, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(QRectF(2.0, 3.6, 6.2, 6.2), 0.8, 0.8);
      p.drawLine(QPointF(3.8, 2.2), QPointF(9.8, 2.2));
      p.drawLine(QPointF(9.8, 2.2), QPointF(9.8, 8.2));
    } else if (kind == u"win_close") {
      p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap)); p.setBrush(Qt::NoBrush);
      p.drawLine(QPointF(2.4, 2.4), QPointF(9.6, 9.6));
      p.drawLine(QPointF(9.6, 2.4), QPointF(2.4, 9.6));
    }
  }
  p.end();
  return QIcon(pm);
}

/** @brief Initializes main window geometry, Cutter-style dock layout, and toolbars. */
void MainWindow::setupUi() {
  setWindowTitle(tr("GridLock - MPI Graphical Debugger"));
  setWindowIcon(QApplication::windowIcon());
  resize(1440, 900);
  applyCutterWorkspaceLayout();
  setupToolbar();
}

/** @brief Configures nested/tabbed reverse-engineering workstation docking rules. */
void MainWindow::applyCutterWorkspaceLayout() {
  setDockOptions(QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks);
  setDockNestingEnabled(true); setDocumentMode(true);
  setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
  setCorner(Qt::TopLeftCorner, Qt::LeftDockWidgetArea); setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
  setCorner(Qt::TopRightCorner, Qt::RightDockWidgetArea); setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
}

/** @brief Constructs primary debugger control toolbar and secondary address space ribbon. */
void MainWindow::setupToolbar() {
  WorkstationProxyStyle::ensureInstalled();
  QFont selectorFont = core::ThemeManager::uiFont();
  selectorFont.setItalic(false);
  selectorFont.setWeight(QFont::Medium);
  const QFontMetrics selFm(selectorFont);
  const int tbFixedH = (std::max)(26, selFm.height() + 10);
  const int tbMinH = (std::max)(28, tbFixedH + 2);

  QToolBar* toolbar = addToolBar(tr("Main Toolbar"));
  toolbar->setObjectName(QStringLiteral("MainToolbar"));
  if (auto* extBtn = toolbar->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"))) {
    extBtn->setAccessibleName(tr("More Toolbar Actions"));
  }
  toolbar->setMovable(true); toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
  toolbar->setMinimumHeight(tbMinH); toolbar->setMaximumHeight(QWIDGETSIZE_MAX);
  toolbar->setIconSize(QSize(12, 12)); toolbar->setContentsMargins(0, 0, 0, 0);
  if (QLayout* tbLayout = toolbar->layout()) tbLayout->setSpacing(1);
  connect(toolbar, &QToolBar::orientationChanged, this, [toolbar](Qt::Orientation orient) {
    const int curMinH = (std::max)(28, QFontMetrics(core::ThemeManager::uiFont()).height() + 12);
    toolbar->setMinimumHeight(orient == Qt::Horizontal ? curMinH : 0);
    toolbar->setMaximumHeight(QWIDGETSIZE_MAX);
  });

  // Target selector + Launch Options popover (--args, Working Directory, Stop at main(), Edit Configurations).
  const int targetSelW = (std::max)(165, selFm.horizontalAdvance(QStringLiteral("inspection_demo (MPI)")) + 23);
  m_state->chrome.targetSelector = createCompactToolbarComboBox(toolbar, targetSelW);
  m_state->chrome.targetSelector->setObjectName(QStringLiteral("toolbarTargetSelector"));
  m_state->chrome.targetSelector->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  m_state->chrome.targetSelector->setMinimumWidth((std::min)(targetSelW, 118));
  m_state->chrome.targetSelector->setMaximumWidth(targetSelW);
  m_state->chrome.targetSelector->setFixedHeight(tbFixedH);
  if (m_state->chrome.targetSelector->view()) { m_state->chrome.targetSelector->view()->setTextElideMode(Qt::ElideMiddle); m_state->chrome.targetSelector->view()->setMinimumWidth(260); }
  m_state->chrome.targetSelector->setFont(selectorFont);
  m_state->chrome.targetSelector->addItem(QStringLiteral("inspection_demo (MPI)"), QStringLiteral("tutorial/inspection_demo.cpp"));
  m_state->chrome.targetSelector->addItem(QStringLiteral("deadlock_ring (MPI)"), QStringLiteral("tutorial/deadlock_ring.cpp"));
  m_state->chrome.targetSelector->addItem(tr("Open ELF / Binary..."), QStringLiteral("__open_binary__"));
  auto syncTargetTooltip = [this]() {
    if (!m_state->chrome.targetSelector || m_state->chrome.targetSelector->currentIndex() < 0) return;
    const int idx = m_state->chrome.targetSelector->currentIndex();
    const QString raw = m_state->chrome.targetSelector->itemData(idx).toString();
    const QString full = (raw.isEmpty() || raw == QStringLiteral("__open_binary__")) ? m_state->chrome.targetSelector->itemText(idx) : resolveWorkspacePath(raw);
    m_state->chrome.targetSelector->setToolTip(tr("Active Target: %1\nPath: %2").arg(m_state->chrome.targetSelector->itemText(idx), full.isEmpty() ? raw : full));
  };
  syncTargetTooltip(); m_state->chrome.targetSelector->setProperty("gl_confirmed_idx", 0);
  connect(m_state->chrome.targetSelector, &QComboBox::currentIndexChanged, this, [this, syncTargetTooltip](int index) {
    if (!m_state->chrome.targetSelector || index < 0) return;
    const int prevIdx = m_state->chrome.targetSelector->property("gl_confirmed_idx").toInt();
    const QString data = m_state->chrome.targetSelector->itemData(index).toString();
    if (data == QStringLiteral("__open_binary__")) {
      QSignalBlocker sb(m_state->chrome.targetSelector);
      m_state->chrome.targetSelector->setCurrentIndex(prevIdx >= 0 && prevIdx < m_state->chrome.targetSelector->count() ? prevIdx : 0);
      syncTargetTooltip(); openFile();
    } else if (!data.isEmpty()) {
      if (m_state->debug.debugSessionActive && !m_state->debug.switchingWorkspace && index != prevIdx && !property("gl_bypass_confirm").toBool()) {
        if (QMessageBox::warning(this, tr("Switch Active Target"),
                tr("A debug session is active on Rank %1.\n\nTerminate the active session and switch target to '%2'?")
                    .arg(activeSteppingRank()).arg(m_state->chrome.targetSelector->itemText(index)),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
          QSignalBlocker sb(m_state->chrome.targetSelector);
          m_state->chrome.targetSelector->setCurrentIndex(prevIdx >= 0 && prevIdx < m_state->chrome.targetSelector->count() ? prevIdx : 0);
          syncTargetTooltip(); return;
        }
      }
      m_state->chrome.targetSelector->setProperty("gl_confirmed_idx", index); selectTargetByName(data); syncTargetTooltip();
    }
  });
  auto wrapToolbarWidget = [this, toolbar](QWidget* w, const QString& actObj = QString()) -> QAction* {
    auto* wa = new QWidgetAction(this);
    if (!actObj.isEmpty()) wa->setObjectName(actObj);
    wa->setDefaultWidget(w); wa->setToolTip(w->toolTip()); toolbar->addAction(wa);
    return wa;
  };
  m_state->chrome.targetSelectorAct = wrapToolbarWidget(m_state->chrome.targetSelector);
  m_state->chrome.launchConfigSelectorAct = wrapToolbarWidget(createLaunchConfigSelector(toolbar));

  // Inline Launch Options popover bound directly to ProjectSettings (--args, Working Directory, Stop at main()).
  m_state->chrome.launchOptionsBtn = new QToolButton(toolbar);
  m_state->chrome.launchOptionsBtn->setObjectName(QStringLiteral("toolbarLaunchOptionsBtn"));
  m_state->chrome.launchOptionsBtn->setText(tr("Config"));
  m_state->chrome.launchOptionsBtn->setPopupMode(QToolButton::InstantPopup);
  m_state->chrome.launchOptionsBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_state->chrome.launchOptionsBtn->setFixedHeight(tbFixedH);
  m_state->chrome.launchOptionsBtn->setToolTip(tr("Launch Options: Program Arguments (--args), Working Directory, Entry Breakpoint, and Named Configurations"));
  auto* launchOptMenu = new QMenu(m_state->chrome.launchOptionsBtn);
  launchOptMenu->setObjectName(QStringLiteral("toolbarLaunchOptionsMenu"));
  const auto lpPal = core::ThemeManager::activePalette();
  const QString lpPtStr = QString::number(core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  auto* launchPanel = new QWidget(launchOptMenu);
  launchPanel->setObjectName(QStringLiteral("toolbarLaunchOptionsPanel"));
  launchPanel->setMinimumWidth(320);
  launchPanel->setStyleSheet(chrome_styles::toolbarLaunchOptionsPanelStyle(
      lpPal, core::ThemeManager::uiFontCssStack(), lpPtStr));
  auto* lpForm = new QFormLayout(launchPanel);
  lpForm->setContentsMargins(10, 8, 10, 8); lpForm->setSpacing(6);
  m_state->chrome.launchOptionsArgsEdit = new QLineEdit(launchPanel);
  m_state->chrome.launchOptionsArgsEdit->setObjectName(QStringLiteral("launchOptionsArgsEdit"));
  m_state->chrome.launchOptionsArgsEdit->setPlaceholderText(tr("--nx 64 --tol 1e-6"));
  lpForm->addRow(tr("Program Arguments (--args):"), m_state->chrome.launchOptionsArgsEdit);
  auto* wdRow = new QWidget(launchPanel);
  auto* wdHb = new QHBoxLayout(wdRow);
  wdHb->setContentsMargins(0, 0, 0, 0); wdHb->setSpacing(4);
  m_state->chrome.launchOptionsWorkDirEdit = new QLineEdit(wdRow);
  m_state->chrome.launchOptionsWorkDirEdit->setObjectName(QStringLiteral("launchOptionsWorkDirEdit"));
  m_state->chrome.launchOptionsWorkDirEdit->setPlaceholderText(tr("Workspace root (default)"));
  auto* wdBrowseBtn = new QPushButton(tr("..."), wdRow);
  wdBrowseBtn->setObjectName(QStringLiteral("launchOptionsWorkDirBrowseBtn"));
  wdBrowseBtn->setToolTip(tr("Browse for working directory..."));
  wdBrowseBtn->setMinimumWidth((std::max)(28, wdBrowseBtn->sizeHint().width() + 8));
  wdHb->addWidget(m_state->chrome.launchOptionsWorkDirEdit, 1); wdHb->addWidget(wdBrowseBtn);
  lpForm->addRow(tr("Working Directory:"), wdRow);
  m_state->chrome.launchOptionsStopAtMainCheck = new QCheckBox(tr("Stop at main()"), launchPanel);
  m_state->chrome.launchOptionsStopAtMainCheck->setObjectName(QStringLiteral("launchOptionsStopAtMainCheck"));
  m_state->chrome.launchOptionsStopAtMainCheck->setChecked(m_state->debug.stopAtMainOnLaunch);
  m_state->chrome.launchOptionsStopAtMainCheck->setToolTip(tr("Automatically insert a temporary breakpoint at main() when no user breakpoints are set"));
  lpForm->addRow(QString(), m_state->chrome.launchOptionsStopAtMainCheck);
  auto* launchWidgetAct = new QWidgetAction(launchOptMenu);
  launchWidgetAct->setDefaultWidget(launchPanel);
  launchOptMenu->addAction(launchWidgetAct);
  launchOptMenu->addSeparator();
  QAction* editLaunchCfgsAct = launchOptMenu->addAction(tr("Edit Run / Debug Configurations..."), this, &MainWindow::openLaunchConfigurationsDialog);
  editLaunchCfgsAct->setObjectName(QStringLiteral("actionToolbarEditLaunchConfigs"));
  m_state->chrome.launchOptionsBtn->setMenu(launchOptMenu);

  auto persistLaunchOpts = [this]() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    auto ps = cfg.loadProjectSettings();
    const QString prevWd = QString::fromStdString(ps.workingDirectory).trimmed();
    ps.targetArguments = m_state->chrome.launchOptionsArgsEdit ? m_state->chrome.launchOptionsArgsEdit->text().trimmed() : QString();
    ps.programArguments = ps.targetArguments.toStdString();
    const QString effWd = m_state->chrome.launchOptionsWorkDirEdit ? m_state->chrome.launchOptionsWorkDirEdit->text().trimmed() : QString();
    ps.workingDirectory = effWd.toStdString();
    cfg.saveProjectSettings(ps);
    if (!effWd.isEmpty() && effWd != prevWd && m_state->chrome.terminalDock && QDir(effWd).exists()) m_state->chrome.terminalDock->setWorkingDirectory(effWd);
    syncCoordinatorWithConfig();
  };
  connect(launchOptMenu, &QMenu::aboutToShow, this, [this]() {
    const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    const QString args = !ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments);
    const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
    if (m_state->chrome.launchOptionsArgsEdit) { QSignalBlocker b(m_state->chrome.launchOptionsArgsEdit); m_state->chrome.launchOptionsArgsEdit->setText(args); }
    if (m_state->chrome.launchOptionsWorkDirEdit) { QSignalBlocker b(m_state->chrome.launchOptionsWorkDirEdit); m_state->chrome.launchOptionsWorkDirEdit->setText(wd); m_state->chrome.launchOptionsWorkDirEdit->setPlaceholderText(m_state->debug.activeWorkspaceDir); }
    if (m_state->chrome.launchOptionsStopAtMainCheck) { QSignalBlocker b(m_state->chrome.launchOptionsStopAtMainCheck); m_state->chrome.launchOptionsStopAtMainCheck->setChecked(m_state->debug.stopAtMainOnLaunch); }
  });
  for (QLineEdit* edit : {m_state->chrome.launchOptionsArgsEdit, m_state->chrome.launchOptionsWorkDirEdit}) connect(edit, &QLineEdit::editingFinished, this, persistLaunchOpts);
  connect(launchOptMenu, &QMenu::aboutToHide, this, persistLaunchOpts);
  connect(wdBrowseBtn, &QPushButton::clicked, this, [this, persistLaunchOpts]() {
    const QString cur = (m_state->chrome.launchOptionsWorkDirEdit && !m_state->chrome.launchOptionsWorkDirEdit->text().trimmed().isEmpty()) ? m_state->chrome.launchOptionsWorkDirEdit->text().trimmed() : m_state->debug.activeWorkspaceDir;
    const QString picked = FileDialogHelper::getExistingDirectory(this, tr("Select Working Directory"), cur);
    if (!picked.isEmpty() && m_state->chrome.launchOptionsWorkDirEdit) { m_state->chrome.launchOptionsWorkDirEdit->setText(picked); persistLaunchOpts(); }
  });
  connect(m_state->chrome.launchOptionsStopAtMainCheck, &QCheckBox::toggled, this, &MainWindow::setStopAtMainOnLaunch);
  m_state->chrome.launchOptionsAct = wrapToolbarWidget(m_state->chrome.launchOptionsBtn);

  // Compact self-labeled MPI rank count spin box ("np: 8").
  const int rankSpinW = (std::max)(80, selFm.horizontalAdvance(QStringLiteral("np: 256")) + 27);
  m_state->chrome.rankCountSpin = createCompactToolbarSpinBox(toolbar, rankSpinW);
  m_state->chrome.rankCountSpin->setObjectName(QStringLiteral("toolbarRankSpin"));
  m_state->chrome.rankCountSpin->setAccessibleName(tr("MPI Rank Count"));
  m_state->chrome.rankCountSpin->setPrefix(QStringLiteral("np: "));
  m_state->chrome.rankCountSpin->setRange(1, gridlock::core::mpi::kMaxMpiRanks); m_state->chrome.rankCountSpin->setValue(8); m_state->chrome.rankCountSpin->setFont(selectorFont);
  m_state->chrome.rankCountSpin->setFixedSize(rankSpinW, tbFixedH);
  m_state->chrome.rankCountSpin->setToolTip(tr("MPI Rank Count (-np): number of parallel processes spawned when launching the target"));
  connect(m_state->chrome.rankCountSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
    if (!m_state->debug.debugSessionActive && !m_state->debug.previewFixtureOnly && m_state->chrome.serverRackView) m_state->chrome.serverRackView->setSessionIdle(val);
    syncRankCountChrome(val); syncExecutionScopeUi();
  });
  m_state->chrome.rankCountAct = wrapToolbarWidget(m_state->chrome.rankCountSpin);

  auto makeDbgAct = [&](const QString& text, const QString& obj, const QString& iconText, const QKeySequence& ks, auto slot, bool addToBar = true) {
    auto* a = new QAction(text, this);
    a->setObjectName(obj);
    if (!iconText.isEmpty()) a->setIconText(iconText);
    if (!ks.isEmpty()) a->setShortcut(ks);
    connect(a, &QAction::triggered, this, slot);
    if (addToBar) toolbar->addAction(a);
    return a;
  };

  // Compact Build / Clean / Rebuild split button (#toolbarBuildSplitBtn).
  auto* toolbarBuildAct = makeDbgAct(tr("Build Target"), QString(), tr("Build"), QKeySequence(), &MainWindow::buildTargetWorkflow, false);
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
  buildMenu->addAction(tr("Reconfigure Build Directory"), this, &MainWindow::reconfigureTargetWorkflow);
  buildSplitBtn->setMenu(buildMenu);
  m_state->chrome.buildSplitAct = wrapToolbarWidget(buildSplitBtn);

  m_state->chrome.runAction = makeDbgAct(tr("&Run Target"), QStringLiteral("actionRunTarget"), tr("Run"), QKeySequence(Qt::ALT | Qt::Key_R), [this]() {
    const QPointer<MainWindow> self(this);
    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
    if (self->m_state->debug.debugSessionActive || (self->m_state->chrome.buildDiagnosticsDock && self->m_state->chrome.buildDiagnosticsDock->isBuildRunning())) {
      return;
    }
    self->m_state->debug.sessionRestoredEmptyBps = false;
    self->startTargetWorkflow();
    if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing) self->updateDebugToolbarState();
  });

  // Multi-rank execution scope pill: All Ranks vs. Focused Rank k (shown automatically when ranks > 1).
  const int execScopeW = (std::max)(115, selFm.horizontalAdvance(QStringLiteral("Workers (1..N-1)")) + 15);
  m_state->chrome.executionScopeCombo = createCompactToolbarComboBox(toolbar, execScopeW);
  m_state->chrome.executionScopeCombo->setObjectName(QStringLiteral("toolbarExecutionScopeCombo"));
  m_state->chrome.executionScopeCombo->setFont(selectorFont);
  m_state->chrome.executionScopeCombo->setMinimumWidth(115);
  m_state->chrome.executionScopeCombo->setMaximumWidth(execScopeW);
  m_state->chrome.executionScopeCombo->setFixedHeight(tbFixedH);
  if (m_state->chrome.executionScopeCombo->view()) m_state->chrome.executionScopeCombo->view()->setMinimumWidth(168);
  using SubGrp = gridlock::core::hpc::RankSubGroupKind;
  m_state->chrome.executionScopeCombo->addItem(tr("All Ranks"), static_cast<int>(SubGrp::AllRanks));
  m_state->chrome.executionScopeCombo->addItem(tr("Rank 0"), static_cast<int>(SubGrp::FocusedRank));
  m_state->chrome.executionScopeCombo->addItem(tr("Root (Rank 0)"), static_cast<int>(SubGrp::Root));
  m_state->chrome.executionScopeCombo->addItem(tr("Workers (1..N-1)"), static_cast<int>(SubGrp::Workers));
  m_state->chrome.executionScopeCombo->addItem(tr("Stopped"), static_cast<int>(SubGrp::Stopped));
  m_state->chrome.executionScopeCombo->addItem(tr("Diverged"), static_cast<int>(SubGrp::Diverged));
  m_state->chrome.executionScopeCombo->addItem(tr("Custom Subset..."), static_cast<int>(SubGrp::Custom));
  m_state->chrome.executionScopeCombo->setCurrentIndex(0);
  connect(m_state->chrome.executionScopeCombo, &QComboBox::currentIndexChanged, this, &MainWindow::handleExecutionScopeComboChanged);
  m_state->chrome.executionScopeAction = wrapToolbarWidget(m_state->chrome.executionScopeCombo);
  m_state->chrome.executionScopeAction->setVisible(false);

  auto wrapIconToolBtn = [this, toolbar, &wrapToolbarWidget](QAction* srcAct, const QString& btnObj, const QString& actObj = QString()) -> QAction* {
    auto* btn = new QToolButton(toolbar);
    btn->setObjectName(btnObj);
    btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    btn->setIconSize(QSize(12, 12));
    QAction* wa = wrapToolbarWidget(btn, actObj);
    if (srcAct) {
      wa->setText(srcAct->text());
      auto syncFromAct = [srcAct, btn, wa]() {
        btn->setEnabled(srcAct->isEnabled());
        btn->setToolTip(srcAct->toolTip());
        const QString cleanText = srcAct->text().remove(QLatin1Char('&'));
        btn->setAccessibleName(!cleanText.isEmpty() ? cleanText : srcAct->toolTip());
        wa->setEnabled(srcAct->isEnabled());
        wa->setToolTip(srcAct->toolTip());
      };
      syncFromAct();
      connect(btn, &QToolButton::clicked, srcAct, &QAction::trigger);
      connect(srcAct, &QAction::changed, btn, syncFromAct);
    }
    return wa;
  };

  // Continue (F5), Step Over (F10), Step Into (F11 + stepi/nexti menu), Step Out (Shift+F11), Pause, Pause All (F6), Stop (Shift+F5).
  m_state->chrome.continueAction = makeDbgAct(tr("&Continue"), QStringLiteral("debug.continue"), tr("Continue"), QKeySequence(Qt::Key_F5), &MainWindow::continueExecutionWorkflow);
  connect(m_state->chrome.continueAction, &QAction::changed, this, &MainWindow::syncExecutionScopeUi);
  m_state->chrome.stepOverAction = makeDbgAct(tr("Step &Over"), QStringLiteral("debug.step_over"), tr("Over"), QKeySequence(Qt::Key_F10), &MainWindow::stepOverWorkflow, false);
  m_state->chrome.stepOverTbAct = wrapIconToolBtn(m_state->chrome.stepOverAction, QStringLiteral("toolbarStepOverBtn"), QStringLiteral("actionToolbarStepOver"));
  m_state->chrome.stepIntoAction = makeDbgAct(tr("Step &Into"), QStringLiteral("debug.step_into"), tr("Into"), QKeySequence(Qt::Key_F11), &MainWindow::stepIntoWorkflow, false);
  m_state->chrome.stepAction = makeDbgAct(tr("Step Instruction (step&i)"), QStringLiteral("actionStepInstruction"), QString(), QKeySequence(), &MainWindow::stepInstructionWorkflow, false);
  m_state->chrome.stepIntoMenu = new QMenu(this);
  m_state->chrome.stepIntoMenu->addAction(m_state->chrome.stepAction);
  QAction* nextiAct = m_state->chrome.stepIntoMenu->addAction(tr("Step Over Instruction (nexti) (Ctrl+Shift+F10)"), this, &MainWindow::nextInstructionWorkflow);
  nextiAct->setObjectName(QStringLiteral("actionToolbarNexti"));
  // Pre-wrap #toolbarStepIntoBtn with MenuButtonPopup before initial QStyle polish so [popupMode="1"] applies immediately.
  auto* stepIntoBtn = new QToolButton(toolbar);
  stepIntoBtn->setObjectName(QStringLiteral("toolbarStepIntoBtn"));
  stepIntoBtn->setPopupMode(QToolButton::MenuButtonPopup);
  stepIntoBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
  stepIntoBtn->setIconSize(QSize(12, 12));
  stepIntoBtn->setMenu(m_state->chrome.stepIntoMenu);
  m_state->chrome.stepIntoTbAct = wrapToolbarWidget(stepIntoBtn, QStringLiteral("actionToolbarStepInto"));
  m_state->chrome.stepIntoTbAct->setText(m_state->chrome.stepIntoAction->text());
  auto syncStepIntoBtn = [this, stepIntoBtn]() {
    if (!m_state->chrome.stepIntoAction) return;
    stepIntoBtn->setEnabled(m_state->chrome.stepIntoAction->isEnabled());
    stepIntoBtn->setToolTip(m_state->chrome.stepIntoAction->toolTip());
    const QString cleanText = m_state->chrome.stepIntoAction->text().remove(QLatin1Char('&'));
    stepIntoBtn->setAccessibleName(!cleanText.isEmpty() ? cleanText : m_state->chrome.stepIntoAction->toolTip());
    if (m_state->chrome.stepIntoTbAct) {
      m_state->chrome.stepIntoTbAct->setEnabled(m_state->chrome.stepIntoAction->isEnabled());
      m_state->chrome.stepIntoTbAct->setToolTip(m_state->chrome.stepIntoAction->toolTip());
    }
  };
  syncStepIntoBtn();
  connect(stepIntoBtn, &QToolButton::clicked, m_state->chrome.stepIntoAction, &QAction::trigger);
  connect(m_state->chrome.stepIntoAction, &QAction::changed, stepIntoBtn, syncStepIntoBtn);

  m_state->chrome.stepOutAction = makeDbgAct(tr("Step O&ut"), QStringLiteral("debug.step_out"), tr("Out"), QKeySequence(Qt::SHIFT | Qt::Key_F11), &MainWindow::stepOutWorkflow, false);
  m_state->chrome.stepOutTbAct = wrapIconToolBtn(m_state->chrome.stepOutAction, QStringLiteral("toolbarStepOutBtn"), QStringLiteral("actionToolbarStepOut"));
  m_state->chrome.runToCursorAction = makeDbgAct(tr("Run to C&ursor"), QStringLiteral("actionRunToCursor"), tr("Cursor"), QKeySequence(Qt::CTRL | Qt::Key_F10), [this]() { runToCursorWorkflow(); }, false);
  m_state->chrome.runToCursorTbAct = wrapIconToolBtn(m_state->chrome.runToCursorAction, QStringLiteral("toolbarRunToCursorBtn"), QStringLiteral("actionToolbarRunToCursor"));
  m_state->chrome.asmStepBadge = new QLabel(tr("[ASM STEP]"), toolbar);
  m_state->chrome.asmStepBadge->setObjectName(QStringLiteral("toolbarAsmStepBadge"));
  const qreal asmBadgePt = (std::max)(8.5, core::ThemeManager::uiFont().pointSizeF() - 1.0);
  m_state->chrome.asmStepBadge->setStyleSheet(chrome_styles::toolbarAsmStepBadgeStyle(
      lpPal, core::ThemeManager::codeFontCssStack(), QString::number(asmBadgePt, 'g', 4)));
  m_state->chrome.asmStepBadge->setToolTip(tr("Auto-Assembly Step Mode: sourceless frame detected. F11 routes to stepi (-exec-step-instruction) and F10 routes to nexti (-exec-next-instruction)."));
  m_state->chrome.asmStepBadgeAct = wrapToolbarWidget(m_state->chrome.asmStepBadge, QStringLiteral("actionToolbarAsmStepBadge"));
  m_state->chrome.asmStepBadgeAct->setVisible(false);
  m_state->chrome.pauseAction = makeDbgAct(tr("&Pause"), QStringLiteral("actionPauseRank"), tr("Pause"), QKeySequence(), &MainWindow::pauseRankWorkflow, false);
  m_state->chrome.pauseTbAct = wrapIconToolBtn(m_state->chrome.pauseAction, QStringLiteral("toolbarPauseBtn"), QStringLiteral("actionToolbarPauseRank"));

  m_state->chrome.pauseAllAction = makeDbgAct(tr("Pause &All Ranks"), QStringLiteral("actionPauseAllRanks"), tr("Pause All"), QKeySequence(Qt::Key_F6), &MainWindow::pauseAllRanksWorkflow, false);
  m_state->chrome.pauseAllTbAct = wrapIconToolBtn(m_state->chrome.pauseAllAction, QStringLiteral("toolbarPauseAllRanksBtn"), QStringLiteral("actionToolbarPauseAllRanks"));
  m_state->chrome.pauseAllTbAct->setVisible(false);
  m_state->chrome.stopAction = makeDbgAct(tr("&Stop Session"), QStringLiteral("debug.stop"), tr("Stop"), QKeySequence(Qt::SHIFT | Qt::Key_F5), &MainWindow::stopTargetWorkflow, false);
  m_state->chrome.stopTbAct = wrapIconToolBtn(m_state->chrome.stopAction, QStringLiteral("toolbarStopBtn"), QStringLiteral("actionToolbarStop"));

  // Time-travel Record button next to stepping group (Step Back & Rev Continue stay hidden until recording is active).
  auto* recBtn = new QPushButton(QString(), toolbar);
  recBtn->setObjectName(QStringLiteral("toolbarRecordHistoryBtn")); recBtn->setCheckable(true);
  recBtn->setAccessibleName(tr("Record Execution History"));
  auto* sbBtn = new QPushButton(tr("Back"), toolbar); sbBtn->setObjectName(QStringLiteral("toolbarStepBackBtn"));
  auto* rcBtn = new QPushButton(tr("Rev"), toolbar); rcBtn->setObjectName(QStringLiteral("toolbarReverseContinueBtn"));
  m_state->chrome.recordHistoryAct = wrapToolbarWidget(recBtn);
  m_state->chrome.stepBackTbAct = wrapToolbarWidget(sbBtn, QStringLiteral("actionToolbarStepBack")); m_state->chrome.stepBackTbAct->setVisible(false);
  m_state->chrome.revContinueTbAct = wrapToolbarWidget(rcBtn, QStringLiteral("actionToolbarReverseContinue")); m_state->chrome.revContinueTbAct->setVisible(false);
  connect(recBtn, &QPushButton::toggled, this, [this](bool on) { if (m_state->debug.coordinator) m_state->debug.coordinator->setReverseRecordingEnabled(activeSteppingRank(), on); updateDebugToolbarState(); });
  connect(sbBtn, &QPushButton::clicked, this, [this]() { reverseStepOverWorkflow(); });
  connect(rcBtn, &QPushButton::clicked, this, [this]() { reverseContinueWorkflow(); });

  // History back/forward navigation buttons (< / >) and Alt+Left/Right shortcuts.
  auto makeNavBtn = [&](const QString& label, const QString& obj, const QString& actObj, const QString& tip, auto slot, QAction** outAct) {
    auto* btn = new QPushButton(label, toolbar);
    btn->setObjectName(obj); btn->setFixedHeight(26); btn->setEnabled(false);
    btn->setAttribute(Qt::WA_AlwaysShowToolTips, true); btn->setToolTip(tip);
    connect(btn, &QPushButton::clicked, this, slot);
    *outAct = wrapToolbarWidget(btn, actObj); (*outAct)->setVisible(false);
    return btn;
  };
  m_state->chrome.navBackBtn = makeNavBtn(QStringLiteral("<"), QStringLiteral("navBackButton"), QStringLiteral("actionToolbarNavBack"), tr("Navigate Back in Address History (Alt+Left)"), &MainWindow::navigateBack, &m_state->chrome.navBackTbAct);
  m_state->chrome.navBackBtn->setAccessibleName(tr("Navigate Back"));
  m_state->chrome.navForwardBtn = makeNavBtn(QStringLiteral(">"), QStringLiteral("navForwardButton"), QStringLiteral("actionToolbarNavForward"), tr("Navigate Forward in Address History (Alt+Right)"), &MainWindow::navigateForward, &m_state->chrome.navForwardTbAct);
  m_state->chrome.navForwardBtn->setAccessibleName(tr("Navigate Forward"));

  // Global Search Everywhere icon button (#toolbarSearchEverywhereBtn) advertising Double Shift / Ctrl+P.
  auto* searchEverywhereBtn = new QPushButton(QString(), toolbar);
  searchEverywhereBtn->setObjectName(QStringLiteral("toolbarSearchEverywhereBtn"));
  searchEverywhereBtn->setAccessibleName(tr("Search Everywhere"));
  searchEverywhereBtn->setFixedHeight(tbFixedH);
  searchEverywhereBtn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
  searchEverywhereBtn->setToolTip(tr("Search Everywhere (Double Shift / Ctrl+P)"));
  connect(searchEverywhereBtn, &QPushButton::clicked, this, [this]() { openSearchEverywhere(0); });
  m_state->chrome.searchEverywhereAct = wrapToolbarWidget(searchEverywhereBtn);

  class CompactSeekLineEdit final : public QLineEdit {
   public:
    using QLineEdit::QLineEdit;
    QSize sizeHint() const override { return QSize(minimumWidth(), minimumHeight()); }
    QSize minimumSizeHint() const override { return QSize(minimumWidth(), minimumHeight()); }
  };
  const int seekMinW = (std::max)(60, selFm.horizontalAdvance(QStringLiteral("0x401120")) + 8);
  const int seekMaxW = (std::max)(150, selFm.horizontalAdvance(QStringLiteral("0x00007fff80401120")) + 24);
  m_state->chrome.seekBar = new CompactSeekLineEdit(toolbar);
  m_state->chrome.seekBar->setObjectName(QStringLiteral("cutterSeekBar"));
  m_state->chrome.seekBar->setAccessibleName(tr("Go to Address or Symbol"));
  m_state->chrome.seekBar->setPlaceholderText(tr("Go to Address / Symbol (Ctrl+G)"));
  m_state->chrome.seekBar->setToolTip(tr("Go to Address / Symbol (Ctrl+G) - press Enter to seek disassembly and memory"));
  m_state->chrome.seekBar->setFont(selectorFont);
  m_state->chrome.seekBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_state->chrome.seekBar->setMinimumWidth(seekMinW);
  m_state->chrome.seekBar->setMaximumWidth(seekMaxW);
  m_state->chrome.seekBar->setFixedHeight(tbFixedH);
  m_state->chrome.seekBarTbAct = wrapToolbarWidget(m_state->chrome.seekBar, QStringLiteral("actionToolbarSeekBar")); m_state->chrome.seekBarTbAct->setVisible(false);
  connect(m_state->chrome.seekBar, &QLineEdit::returnPressed, this, [this]() { seekToAddressOrExpression(m_state->chrome.seekBar->text()); });

  // Mount one-click Workspace Perspective Switcher (SOURCE | DEBUG | BINARY | MPI) before initial toolbar build.
  auto makePerspBtn = [&](const QString& label, const QString& obj, const QString& persp, const QString& tip, bool chk) {
    auto* b = new QPushButton(label, toolbar);
    b->setObjectName(obj); b->setCheckable(true); b->setChecked(chk); b->setToolTip(tip);
    connect(b, &QPushButton::clicked, this, [this, persp]() {
      if (persp == QLatin1String("Source")) setEditorViewMode(EditorViewMode::SourceOnly);
      else setWorkspacePerspective(persp);
    });
    auto* wa = new QWidgetAction(this); wa->setDefaultWidget(b); m_state->chrome.perspActs.append(wa);
    return b;
  };
  m_state->chrome.perspSourceBtn = makePerspBtn(QStringLiteral("SOURCE"), QStringLiteral("perspectiveSourceBtn"), QStringLiteral("Source"), tr("Source Perspective (Alt+1) - full-width editor without debug clutter"), true);
  m_state->chrome.perspDebugBtn = makePerspBtn(QStringLiteral("DEBUG"), QStringLiteral("perspectiveDebugBtn"), QStringLiteral("Debug"), tr("Debug Perspective (Alt+2) - source + assembly split, Variables & Call Stack"), false);
  m_state->chrome.perspBinaryBtn = makePerspBtn(QStringLiteral("BINARY"), QStringLiteral("perspectiveBinaryBtn"), QStringLiteral("Binary"), tr("Binary Perspective (Alt+3) - CFG disassembly & Decompiler"), false);

  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.registerToolbarLayoutListener(this, [this](const QStringList& layout) { rebuildToolbarFromLayout(layout); });
  cfg.registerExecutionToolbarStyleListener(this, [this]() { applyExecutionToolbarStyle(); });
  rebuildToolbarFromLayout(cfg.toolbarLayout());

  // Secondary toolbar break for interactive address space navigation ribbon (hidden until Binary perspective / DisassemblyView).
  addToolBarBreak(Qt::TopToolBarArea);
  QToolBar* navToolbar = addToolBar(tr("Address Space Navigation"));
  navToolbar->setObjectName(QStringLiteral("AddressNavToolbar"));
  if (auto* extBtn = navToolbar->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button"))) {
    extBtn->setAccessibleName(tr("More Address Space Navigation Actions"));
  }
  navToolbar->setMovable(true); navToolbar->setFloatable(false);
  navToolbar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
  const int navBarH = DynamicAddressRibbonFilter::ribbonBarHeight();
  navToolbar->setMinimumHeight(navBarH + 2); navToolbar->setMaximumHeight(QWIDGETSIZE_MAX); navToolbar->setContentsMargins(0, 0, 0, 0);
  m_state->chrome.addressNavBar = createAddressSpaceNavBar(this, navToolbar);
  m_state->chrome.addressNavBar->setFixedHeight(navBarH);
  m_state->chrome.addressNavBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  new DynamicAddressRibbonFilter(m_state->chrome.addressNavBar, [this](uint64_t addr) { seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'))); });
  navToolbar->addWidget(m_state->chrome.addressNavBar);
  navToolbar->setVisible(false);
}

/** @brief Synchronizes #MainToolbar action enablement, state-aware tooltips, and reverse-debug controls. */
void MainWindow::updateDebugToolbarState() {
  const bool active = m_state->debug.debugSessionActive;
  const bool compiling = !active && m_state->chrome.buildDiagnosticsDock && m_state->chrome.buildDiagnosticsDock->isBuildRunning();
  const QString idleWhy = tr(" - unavailable while idle (click Run first)");
  if (m_state->chrome.runAction) {
    m_state->chrome.runAction->setEnabled(!active && !compiling);
    m_state->chrome.runAction->setCheckable(false);
    m_state->chrome.runAction->setProperty("gl_latched", active);
    m_state->chrome.runAction->setText(active ? tr("Running") : (compiling ? tr("Compiling...") : tr("Run Target")));
    m_state->chrome.runAction->setIconText(active ? tr("Running") : (compiling ? tr("Compiling...") : tr("Run")));
    m_state->chrome.runAction->setToolTip(active ? tr("Target Session Active - click Stop (Shift+F5) to end session")
                                   : (compiling ? tr("Compilation in progress - please wait for build to finish")
                                                : tr("Run Target (Alt+R) - compile if needed and launch MPI debug session")));
  }
  auto syncAct = [&](QAction* a) { if (a) a->setEnabled(active); };
  syncAct(m_state->chrome.continueAction);
  syncAct(m_state->chrome.stepOverAction);
  syncAct(m_state->chrome.stepIntoAction);
  syncAct(m_state->chrome.stepOutAction);
  syncAct(m_state->chrome.runToCursorAction);
  syncAct(m_state->chrome.stepAction);
  syncAct(findChild<QAction*>(QStringLiteral("actionNextInstruction")));
  syncAct(findChild<QAction*>(QStringLiteral("actionToolbarNexti")));
  syncAct(m_state->chrome.pauseAction);
  syncAct(m_state->chrome.stopAction);
  if (m_state->chrome.stopAction && m_state->debug.remoteAttachSession) m_state->chrome.stopAction->setEnabled(true);
  if (m_state->chrome.stopAction && m_state->debug.hpcBackend) {
    if (auto* slurm = dynamic_cast<gridlock::core::LocalSlurmBackend*>(m_state->debug.hpcBackend); slurm && slurm->isJobActive()) m_state->chrome.stopAction->setEnabled(true);
  }
  auto syncBtn = [&](QWidget* w, const QString& onTip, const QString& name) { if (w) { w->setEnabled(active); w->setToolTip(active ? onTip : (name + idleWhy)); } };
  syncBtn(findChild<QPushButton*>(QStringLiteral("disasmStepiBtn")), tr("Step Instruction (stepi) - execute one machine instruction"), tr("Step Instruction (stepi)"));
  syncBtn(findChild<QPushButton*>(QStringLiteral("disasmNextiBtn")), tr("Next Instruction (nexti) (Ctrl+Shift+F10)"), tr("Next Instruction (nexti) (Ctrl+Shift+F10)"));
  syncBtn(findChild<QPushButton*>(QStringLiteral("addHardwareWatchpointBtn")), tr("Arm CPU Hardware Data Watchpoint (Write / Read / R/W)"), tr("Add Hardware Watchpoint"));
  if (auto* wpCombo = findChild<QComboBox*>(QStringLiteral("watchpointAccessCombo"))) wpCombo->setEnabled(active);
  if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) {
    const bool recOn = active && (m_state->debug.coordinator ? m_state->debug.coordinator->isReverseRecordingEnabled(activeSteppingRank()) : recBtn->isChecked());
    if (recBtn->isChecked() != recOn) { recBtn->blockSignals(true); recBtn->setChecked(recOn); recBtn->blockSignals(false); }
    recBtn->setEnabled(active);
    recBtn->setToolTip(active ? (recOn ? tr("Time-Travel Recording Active - click to stop recording") : tr("Record Execution History - enable reverse stepping on focused rank")) : (tr("Record Execution History") + idleWhy));
    if (auto* sbAct = findChild<QAction*>(QStringLiteral("actionToolbarStepBack"))) sbAct->setVisible(recOn);
    if (auto* rcAct = findChild<QAction*>(QStringLiteral("actionToolbarReverseContinue"))) rcAct->setVisible(recOn);
    if (auto* sbBtn = findChild<QPushButton*>(QStringLiteral("toolbarStepBackBtn"))) { sbBtn->setVisible(recOn); sbBtn->setEnabled(recOn); sbBtn->setToolTip(tr("Step Back - reverse step over previous source line (-exec-next --reverse)")); }
    if (auto* rcBtn = findChild<QPushButton*>(QStringLiteral("toolbarReverseContinueBtn"))) { rcBtn->setVisible(recOn); rcBtn->setEnabled(recOn); rcBtn->setToolTip(tr("Reverse Continue - run backward to previous breakpoint (-exec-continue --reverse)")); }
  }
  applyExecutionToolbarStyle();
  if (!active) {
    m_state->debug.stepModeController.reset();
    m_state->zen.initialAsmMemSyncDone = false;
  }
  syncAssemblyStepModeBadge();
  syncExecutionToolbarTooltips();
  syncMainToolbarButtonMetrics(findChild<QToolBar*>(QStringLiteral("MainToolbar")));
  if (auto* rf = DynamicAddressRibbonFilter::fromNavBar(m_state->chrome.addressNavBar)) rf->updateFromBinaryAndSession(m_state->debug.elfInspector.get(), active);
}

void MainWindow::syncExecutionToolbarTooltips() {
  const bool active = m_state->debug.debugSessionActive || (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0);
  const bool asmOn = active && m_state->debug.stepModeController.isAssemblyStepMode();
  const int focused = activeSteppingRank();
  const auto subKind = activeExecutionSubGroupKind();
  const QString scope = gridlock::core::hpc::RankSubGroupResolver::displayLabel(
      subKind, focused, m_state->debug.customRankSubsetSpec);
  auto fmtTip = [&](const QString& actionName, const QString& shortcut, const QString& desc, bool includeScope) -> QString {
    QString head = includeScope ? tr("%1 on %2").arg(actionName, scope) : actionName;
    if (!shortcut.isEmpty()) head += QStringLiteral(" (%1)").arg(shortcut);
    if (!active) return head + tr(" - unavailable while idle (click Run Target first)");
    return desc.isEmpty() ? head : (head + QStringLiteral(" - ") + desc);
  };
  auto setTipIfChanged = [](QAction* a, const QString& tip) {
    if (a && a->toolTip() != tip) a->setToolTip(tip);
  };
  setTipIfChanged(m_state->chrome.continueAction, fmtTip(tr("Continue Execution"), QStringLiteral("F5"),
                                           tr("resume suspended ranks until the next breakpoint"), true));
  setTipIfChanged(m_state->chrome.stepOverAction,
                  asmOn ? fmtTip(tr("Next Instruction [ASM STEP]"), QStringLiteral("F10"),
                                 tr("sourceless frame (-exec-next-instruction)"), true)
                        : fmtTip(tr("Step Over"), QStringLiteral("F10"),
                                 tr("execute current source line without entering callees"), true));
  setTipIfChanged(m_state->chrome.stepIntoAction,
                  asmOn ? fmtTip(tr("Step Instruction [ASM STEP]"), QStringLiteral("F11"),
                                 tr("sourceless frame (-exec-step-instruction)"), true)
                        : fmtTip(tr("Step Into"), QStringLiteral("F11"),
                                 tr("step into called function (click arrow for stepi / nexti)"), true));
  setTipIfChanged(m_state->chrome.stepOutAction, fmtTip(tr("Step Out"), QStringLiteral("Shift+F11"),
                                          tr("finish current stack frame and pause in caller"), true));
  setTipIfChanged(m_state->chrome.runToCursorAction, fmtTip(tr("Run to Cursor"), QStringLiteral("Ctrl+F10"),
                                              tr("continue until the active editor or disassembly cursor line"), true));
  setTipIfChanged(m_state->chrome.stepAction, fmtTip(tr("Step Instruction (stepi)"), QString(),
                                       tr("execute one machine instruction"), false));
  const QString nextiTip = fmtTip(tr("Step Over Instruction (nexti)"), QStringLiteral("Ctrl+Shift+F10"),
                                  tr("step machine instruction over CALL"), false);
  setTipIfChanged(findChild<QAction*>(QStringLiteral("actionNextInstruction")), nextiTip);
  setTipIfChanged(findChild<QAction*>(QStringLiteral("actionToolbarNexti")), nextiTip);
  setTipIfChanged(m_state->chrome.pauseAction, fmtTip(tr("Pause"), QString(), tr("interrupt execution"), true));
  setTipIfChanged(m_state->chrome.pauseAllAction, fmtTip(tr("Pause All Ranks"), QStringLiteral("F6"),
                                           tr("interrupt all running MPI ranks"), false));
  setTipIfChanged(m_state->chrome.stopAction, fmtTip(tr("Stop Session"), QStringLiteral("Shift+F5"),
                                       tr("terminate active debugging session"), false));
}

void MainWindow::refreshInlineRankLenses() {
  SourceCodeView* sv = getSourceCodeView();
  if (!sv) return;
  if (!m_state->debug.debugSessionActive || !m_state->debug.inlineRankLensService.isEnabled()) {
    gridlock::services::editor::InlineRankLensService::clearLenses(sv->bufferEngine());
    if (sv->viewport()) sv->viewport()->update();
    return;
  }
  const auto it = m_state->debug.latestStates.find(m_state->debug.focusedRank);
  if (it == m_state->debug.latestStates.end() || it->second.currentLine <= 0) return;
  const size_t zeroLine = static_cast<size_t>(it->second.currentLine - 1);
  if (zeroLine >= sv->bufferEngine().line_count()) return;

  const auto vars = gridlock::services::editor::InlineRankLensService::extractLocalIdentifiers(
      sv->bufferEngine().line_text(zeroLine));
  std::vector<gridlock::services::editor::RankVarSample> samples;
  for (const auto& [rankId, st] : m_state->debug.latestStates) {
    for (const std::string& varName : vars) {
      const QString qName = QString::fromStdString(varName);
      if (st.variableWatches.contains(qName)) {
        samples.push_back({rankId, varName, st.variableWatches.value(qName).toStdString()});
      }
    }
  }
  m_state->debug.inlineRankLensService.applyLensesForStop(sv->bufferEngine(), zeroLine, samples);
  if (sv->viewport()) sv->viewport()->update();
}

/** @brief Checks whether the toolbar Run Target button is currently latched in Running state. */
bool MainWindow::isRunButtonLatched() const { return m_state->debug.debugSessionActive && m_state->chrome.runAction && m_state->chrome.runAction->property("gl_latched").toBool(); }

void MainWindow::syncAssemblyStepModeBadge() {
  const bool asmOn = m_state->debug.debugSessionActive && m_state->debug.stepModeController.isAssemblyStepMode();
  if (m_state->chrome.asmStepBadgeAct) m_state->chrome.asmStepBadgeAct->setVisible(asmOn);
  if (m_state->chrome.asmStepBadge) m_state->chrome.asmStepBadge->setVisible(asmOn);
  syncExecutionToolbarTooltips();
}

}  // namespace gridlock::ui
