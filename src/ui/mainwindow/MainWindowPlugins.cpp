/**
 * @file MainWindowPlugins.cpp
 * @brief Native plugin subsystem initialization and live UI bridge wiring: dialogs, toasts, status badges,
 *        editor/breakpoint context hooks, annotations, theme sync, and hot-reload.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "../input/KeyChordDispatcher.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>

#include <QAction>
#include <QByteArray>
#include <QColor>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QStatusBar>
#include <QStringList>
#include <QTimer>
#include <QToolButton>

#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/explorer/SpackManager.hpp"

namespace gridlock::ui {

namespace {

constexpr qsizetype kMaxPluginConsolePreviewChars = 1024;
constexpr int kPluginConsoleBatchFlushMs = 50;
constexpr int kMaxPluginLinesPerWindow = 64;

QString truncatePluginConsoleLine(QString line) {
  line.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
  if (line.size() > kMaxPluginConsolePreviewChars) line = line.left(kMaxPluginConsolePreviewChars - 3) + QStringLiteral("...");
  return line;
}

struct PendingPluginConsoleBatch {
  QStringList lines;
  bool hasError = false;
  int droppedCount = 0;
  void clear() { lines.clear(); hasError = false; droppedCount = 0; }
};

QString canonicalOrAbsolutePath(const QString& rawPath) {
  if (rawPath.isEmpty()) return {};
  const QFileInfo fi(rawPath);
  return (!fi.canonicalFilePath().isEmpty()) ? fi.canonicalFilePath() : fi.absoluteFilePath();
}

QString resolveModelVariableType(const gridlock::VariableTreeModel* model, const QString& rawSym) {
  const QString sym = rawSym.trimmed();
  if (!model || sym.isEmpty()) return {};
  auto walk = [&](const auto& self, const QModelIndex& parent) -> QString {
    for (int r = 0, rows = model->rowCount(parent); r < rows; ++r) {
      const QModelIndex nIdx = model->index(r, 0, parent);
      if (model->expressionPath(nIdx).trimmed() == sym ||
          (!parent.isValid() && model->data(nIdx, Qt::DisplayRole).toString().trimmed() == sym)) {
        return model->data(model->index(r, 2, parent), Qt::DisplayRole).toString().trimmed();
      }
      if (model->hasChildren(nIdx) && !model->canFetchMore(nIdx)) {
        if (const QString hit = self(self, nIdx); !hit.isEmpty()) return hit;
      }
    }
    return {};
  };
  return walk(walk, QModelIndex());
}

QColor resolvePluginColorToken(const QString& colorToken,
                               const gridlock::core::ThemeManager::ThemePalette& pal) {
  const QString tok = colorToken.trimmed().toLower();
  if (tok == QStringLiteral("error")) return QColor(pal.errorHex);
  if (tok == QStringLiteral("warning")) return QColor(pal.warningHex);
  if (tok == QStringLiteral("accent")) return QColor(pal.accentHex);
  if (!colorToken.trimmed().isEmpty() && QColor::isValidColorName(colorToken.trimmed())) {
    return QColor(colorToken.trimmed());
  }
  return QColor(pal.textHex);
}

GridLockThemeInfo buildCurrentPluginThemeInfo() {
  const auto& tm = gridlock::core::ThemeManager::instance();
  const QString themeId = tm.activeThemeId().trimmed().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId().trimmed();
  const auto pal = tm.paletteForTheme(themeId);
  GridLockThemeInfo info = {static_cast<uint32_t>(sizeof(GridLockThemeInfo)),
                         GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR, 0u,
                         pal.isDark ? 1 : 0, {}, {}, {}, {}, {}, {}, {}, {}, {}};
  std::snprintf(info.theme_id_utf8, sizeof(info.theme_id_utf8), "%s", themeId.toUtf8().constData());
  std::snprintf(info.bg_primary_hex, sizeof(info.bg_primary_hex), "%s", pal.canvasHex.toUtf8().constData());
  std::snprintf(info.bg_secondary_hex, sizeof(info.bg_secondary_hex), "%s", pal.headerHex.toUtf8().constData());
  std::snprintf(info.fg_primary_hex, sizeof(info.fg_primary_hex), "%s", pal.textHex.toUtf8().constData());
  std::snprintf(info.fg_muted_hex, sizeof(info.fg_muted_hex), "%s", pal.mutedTextHex.toUtf8().constData());
  std::snprintf(info.accent_hex, sizeof(info.accent_hex), "%s", pal.accentHex.toUtf8().constData());
  std::snprintf(info.selection_hex, sizeof(info.selection_hex), "%s", pal.selectionBgHex.toUtf8().constData());
  std::snprintf(info.warning_hex, sizeof(info.warning_hex), "%s", pal.warningHex.toUtf8().constData());
  std::snprintf(info.error_hex, sizeof(info.error_hex), "%s", pal.errorHex.toUtf8().constData());
  return info;
}

struct PluginUiRuntimeState {
  QHash<QString, QPointer<QToolButton>> statusButtons;
  QHash<QString, QString> statusColorTokens;
  QPointer<QFrame> toastBanner;
  QPointer<QLabel> toastLabel;
  QPointer<QTimer> toastTimer;
  QString lastBroadcastThemeId;
  int lastBroadcastIsDark = -1;
};

void styleStatusButton(QToolButton* btn, const QString& colorToken) {
  if (!btn) return;
  const auto& tm = gridlock::core::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QColor fg = resolvePluginColorToken(colorToken, pal);
  QColor tint = fg;
  tint.setAlpha(pal.isDark ? 36 : 28);
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const int minH = (std::max)(20, QFontMetrics(uiF).height() + 4);
  btn->setStyleSheet(QStringLiteral(
      "QToolButton { background-color: rgba(%1,%2,%3,%4); color: %5; border: 1px solid %6; "
      "border-radius: 3px; padding: 1px 6px; font-size: %7pt; font-weight: 600; min-height: %8px; } "
      "QToolButton:hover { border-color: %5; }")
      .arg(tint.red()).arg(tint.green()).arg(tint.blue()).arg(tint.alpha())
      .arg(fg.name(), colorToken.trimmed().isEmpty() ? pal.borderHex : fg.name(),
           QString::number(uiPt, 'f', 1), QString::number(minH)));
}

}  // namespace

gridlock::core::plugins::PluginManager* MainWindow::pluginManager() {
  if (m_state->debug.pluginManager == nullptr && !m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
    initializePluginSubsystem();
  }
  return m_state->debug.pluginManager;
}

void MainWindow::initializePluginSubsystem() {
  if (m_state->debug.pluginManager != nullptr) return;

  auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator);
  m_state->debug.pluginManager = new gridlock::core::plugins::PluginManager(gdbCoord, this);
  auto* bridge = m_state->debug.pluginManager->hostBridge();
  if (m_state->chrome.keyChordDispatcher) m_state->chrome.keyChordDispatcher->setPluginBridge(bridge);
  bridge->setActiveRank(m_state->debug.focusedRank);
  if (m_state->debug.collectiveAnalyzer != nullptr) bridge->setCollectiveAnalyzer(m_state->debug.collectiveAnalyzer);
  if (m_state->debug.queueAnalyzer != nullptr) bridge->setQueueAnalyzer(m_state->debug.queueAnalyzer);
  auto uiState = std::make_shared<PluginUiRuntimeState>();
  const GridLockThemeInfo initialTheme = buildCurrentPluginThemeInfo();
  uiState->lastBroadcastThemeId = QString::fromUtf8(initialTheme.theme_id_utf8);
  uiState->lastBroadcastIsDark = initialTheme.is_dark;

  if (m_state->chrome.variablesDockWidget != nullptr) {
    m_state->chrome.variablesDockWidget->setPluginHostBridge(bridge);
    connect(m_state->chrome.variablesDockWidget, &gridlock::VariablesDockWidget::coordinatorBound,
            this, &MainWindow::bindPluginCoordinatorSignals, Qt::UniqueConnection);
  }
  if (m_state->chrome.callStackDockWidget != nullptr) {
    m_state->chrome.callStackDockWidget->setPluginHostBridge(bridge);
    m_state->chrome.callStackDockWidget->setFocusedRank(m_state->debug.focusedRank);
  }
  if (m_state->chrome.serverRackView != nullptr) m_state->chrome.serverRackView->setPluginHostBridge(bridge);
  if (m_state->chrome.editorTabManager != nullptr) m_state->chrome.editorTabManager->setPluginHostBridge(bridge);

  if (!m_state->chrome.pluginReportDock) {
    m_state->chrome.pluginReportDock = new PluginReportDockWidget(this);
    m_state->chrome.pluginReportDock->installEventFilter(this);
    setupDockTitleBar(m_state->chrome.pluginReportDock, QStringLiteral("PLUGIN REPORTS"));
    addDockWidget(Qt::RightDockWidgetArea, m_state->chrome.pluginReportDock);
    if (auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock")))
      tabifyDockWidget(watchDock, m_state->chrome.pluginReportDock);
    m_state->zen.dockHomeSlots.insert(m_state->chrome.pluginReportDock, {nullptr, -1, Qt::RightDockWidgetArea});
    m_state->chrome.pluginReportDock->hide();
  }

  connect(this, &MainWindow::focusedRankChanged, this, [this, bridge](int rank) {
    bridge->setActiveRank(rank);
    if (m_state->chrome.callStackDockWidget != nullptr) m_state->chrome.callStackDockWidget->setFocusedRank(rank);
  });

  auto syncAnnotationsForView = [bridge](SourceCodeView* view) {
    if (!view || !bridge) return;
    view->clearPluginAnnotations();
    const QString viewCanon = canonicalOrAbsolutePath(view->currentFile());
    if (viewCanon.isEmpty()) return;
    for (const auto& ann : bridge->editorAnnotations())
      if (canonicalOrAbsolutePath(ann.filePath) == viewCanon)
        view->upsertPluginAnnotation({ann.pluginId, ann.annotationId, ann.line, ann.badgeText, ann.detailText, ann.colorToken});
  };

  if (m_state->chrome.editorTabManager != nullptr) {
    auto lookupEditorVarType = [this](const QString& expr) -> QString {
      if (!m_state->chrome.variablesDockWidget || !m_state->chrome.variablesDockWidget->variableModel() || expr.trimmed().isEmpty()) return {};
      if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator);
          gdb && gdb->processCount() > 0 && !gdb->getRankState(m_state->debug.focusedRank).isStopped()) {
        return {};
      }
      return resolveModelVariableType(m_state->chrome.variablesDockWidget->variableModel(), expr);
    };
    auto editorHook = [this, bridge, lookupEditorVarType](
                          QMenu* menu, const QString& filePath, int lineOneBased, int colOneBased,
                          const QString& symbol, const QString& selectedText) {
      if (!menu || !bridge) return;
      const QString resolvedSym = !symbol.isEmpty() ? symbol : selectedText.trimmed();
      const QString resolvedType = lookupEditorVarType(resolvedSym);
      const QString filterTarget = !selectedText.isEmpty() ? selectedText : (!symbol.isEmpty() ? symbol : filePath);
      auto matches = bridge->matchingContextActions(GRIDLOCK_SURFACE_CODE_EDITOR, filterTarget.left(2048));
      if (!resolvedType.isEmpty()) {
        for (const auto& tm : bridge->matchingContextActions(GRIDLOCK_SURFACE_CODE_EDITOR, resolvedType.left(2048))) {
          if (std::none_of(matches.cbegin(), matches.cend(), [&](const auto& x) { return x.actionId == tm.actionId; }))
            matches.append(tm);
        }
      }
      if (matches.isEmpty()) return;
      menu->addSeparator();
      QMenu* plugSub = menu->addMenu(QObject::tr("Plugin Actions"));
      plugSub->setObjectName(QStringLiteral("codeEditorPluginActionsMenu"));
      for (const auto& act : matches) {
        const QString actId = act.actionId;
        QAction* pAct = plugSub->addAction(act.menuLabel);
        pAct->setObjectName(QStringLiteral("pluginCtxAct_") + actId);
        connect(pAct, &QAction::triggered, this,
                [this, bridge, lookupEditorVarType, actId, filePath, lineOneBased, colOneBased, symbol, selectedText]() {
                  const int frameLvl = m_state->chrome.callStackDockWidget ? (std::max)(0, m_state->chrome.callStackDockWidget->activeFrameLevel()) : 0;
                  const QString symType = lookupEditorVarType(!symbol.isEmpty() ? symbol : selectedText.trimmed());
                  const QByteArray symUtf8 = symbol.toUtf8(), typeUtf8 = symType.toUtf8();
                  const QByteArray fileUtf8 = filePath.toUtf8(), selUtf8 = selectedText.toUtf8();
                  GridLockSurfaceContext ctx = {static_cast<uint32_t>(sizeof(GridLockSurfaceContext)),
                                             GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR, 0u,
                                             GRIDLOCK_SURFACE_CODE_EDITOR, m_state->debug.focusedRank, frameLvl,
                                             lineOneBased, colOneBased, -1, sourceLineToAddress(lineOneBased),
                                             symUtf8.isEmpty() ? nullptr : symUtf8.constData(),
                                             typeUtf8.isEmpty() ? nullptr : typeUtf8.constData(),
                                             fileUtf8.isEmpty() ? nullptr : fileUtf8.constData(),
                                             selUtf8.isEmpty() ? nullptr : selUtf8.constData()};
                  (void)bridge->invokeContextAction(actId, ctx);
                });
      }
    };

    auto breakpointHook = [this, bridge](QMenu* menu, const QString& filePath, int lineOneBased, int bpId) {
      if (!menu || !bridge) return;
      const QString locTarget = QStringLiteral("%1:%2").arg(filePath).arg(lineOneBased);
      const auto matches = bridge->matchingContextActions(GRIDLOCK_SURFACE_BREAKPOINTS, locTarget.left(2048));
      if (matches.isEmpty()) return;
      menu->addSeparator();
      QMenu* plugSub = menu->addMenu(QObject::tr("Plugin Actions"));
      plugSub->setObjectName(QStringLiteral("breakpointPluginActionsMenu"));
      for (const auto& act : matches) {
        const QString actId = act.actionId;
        QAction* pAct = plugSub->addAction(act.menuLabel);
        pAct->setObjectName(QStringLiteral("pluginCtxAct_") + actId);
        connect(pAct, &QAction::triggered, this, [this, bridge, actId, filePath, lineOneBased, bpId]() {
          const int frameLvl = m_state->chrome.callStackDockWidget ? (std::max)(0, m_state->chrome.callStackDockWidget->activeFrameLevel()) : 0;
          const QByteArray fileUtf8 = filePath.toUtf8();
          GridLockSurfaceContext ctx = {static_cast<uint32_t>(sizeof(GridLockSurfaceContext)),
                                     GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR, 0u,
                                     GRIDLOCK_SURFACE_BREAKPOINTS, m_state->debug.focusedRank, frameLvl,
                                     lineOneBased, -1, bpId, sourceLineToAddress(lineOneBased),
                                     nullptr, nullptr,
                                     fileUtf8.isEmpty() ? nullptr : fileUtf8.constData(), nullptr};
          (void)bridge->invokeContextAction(actId, ctx);
        });
      }
    };

    m_state->chrome.editorTabManager->setPluginMenuHooks(editorHook, breakpointHook);
    connect(m_state->chrome.editorTabManager, &EditorTabManager::sourceViewCreated, this, syncAnnotationsForView);
  }

  // Coalesce console preview updates on a 50 ms single-shot timer so tight stop loops never stall UI layout.
  auto consoleBatch = std::make_shared<PendingPluginConsoleBatch>();
  auto* consoleFlushTimer = new QTimer(this);
  consoleFlushTimer->setSingleShot(true); consoleFlushTimer->setInterval(kPluginConsoleBatchFlushMs);
  connect(consoleFlushTimer, &QTimer::timeout, this, [this, consoleBatch]() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->chrome.spackManager == nullptr) { consoleBatch->clear(); return; }
    if (consoleBatch->lines.isEmpty() && consoleBatch->droppedCount == 0) return;
    QStringList out = std::move(consoleBatch->lines);
    if (consoleBatch->droppedCount > 0)
      out.append(QStringLiteral("[Plugin] ... (%1 additional messages coalesced)").arg(consoleBatch->droppedCount));
    const bool isErr = consoleBatch->hasError;
    consoleBatch->clear();
    m_state->chrome.spackManager->appendMessage(out.join(QLatin1Char('\n')), isErr);
  });

  auto enqueueConsoleLine = [this, consoleBatch, consoleFlushTimer](const QString& rawLine, bool isError) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->chrome.spackManager == nullptr) return;
    if (consoleBatch->lines.size() < kMaxPluginLinesPerWindow) consoleBatch->lines.append(truncatePluginConsoleLine(rawLine));
    else ++consoleBatch->droppedCount;
    if (isError) consoleBatch->hasError = true;
    if (!consoleFlushTimer->isActive()) consoleFlushTimer->start();
  };

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::structuredEventEmitted, this,
          [this, enqueueConsoleLine](const QString& channel, const QString& jsonPayload) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
            enqueueConsoleLine(QStringLiteral("[Plugin:%1] %2").arg(channel, jsonPayload), false);
            emit pluginStructuredEventEmitted(channel, jsonPayload);
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::pluginLogReceived, this,
          [this, enqueueConsoleLine](const QString& pluginId, int level, const QString& message) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
            if (level <= GRIDLOCK_LOG_DEBUG && qEnvironmentVariableIntValue("GRIDLOCK_PLUGIN_VERBOSE_LOGS") != 1) return;
            const QString tag = pluginId.isEmpty() ? QStringLiteral("plugin") : pluginId;
            enqueueConsoleLine(QStringLiteral("[PluginLog:%1] %2").arg(tag, message), level >= GRIDLOCK_LOG_ERROR);
          });

  // Modal dialogs, input prompts, and timed non-modal toast banners.
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::messageBoxRequested, this,
          [this](const QString&, int severity, int buttons, const QString& title,
                 const QString& body, int32_t* outResult, bool* outHandled) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !outResult || !outHandled) return;
            setProperty("gl_last_plugin_msgbox_title", title); setProperty("gl_last_plugin_msgbox_body", body);
            if (property("gl_plugin_msgbox_auto_result").isValid()) {
              *outResult = property("gl_plugin_msgbox_auto_result").toInt(); *outHandled = true; return;
            }
            QMessageBox box(this); box.setWindowTitle(title); box.setText(body);
            box.setIcon(severity == GRIDLOCK_DIALOG_ERROR ? QMessageBox::Critical : severity == GRIDLOCK_DIALOG_WARNING ? QMessageBox::Warning : severity == GRIDLOCK_DIALOG_QUESTION ? QMessageBox::Question : QMessageBox::Information);
            box.setStandardButtons(buttons == GRIDLOCK_BUTTONS_YES_NO ? (QMessageBox::Yes | QMessageBox::No) : (buttons == GRIDLOCK_BUTTONS_OK_CANCEL ? (QMessageBox::Ok | QMessageBox::Cancel) : QMessageBox::Ok));
            const int clicked = box.exec();
            *outResult = (clicked == QMessageBox::Ok) ? GRIDLOCK_RESULT_OK : (clicked == QMessageBox::Yes) ? GRIDLOCK_RESULT_YES : (clicked == QMessageBox::No) ? GRIDLOCK_RESULT_NO : GRIDLOCK_RESULT_CANCEL;
            *outHandled = true;
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::promptInputRequested, this,
          [this](const QString&, const QString& title, const QString& label,
                 const QString& defaultValue, QString* outValue, bool* outAccepted, bool* outHandled) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !outValue || !outAccepted || !outHandled) return;
            setProperty("gl_last_plugin_prompt_title", title); setProperty("gl_last_plugin_prompt_label", label);
            if (property("gl_plugin_prompt_auto_accept").isValid()) {
              *outAccepted = property("gl_plugin_prompt_auto_accept").toBool();
              if (*outAccepted) *outValue = property("gl_plugin_prompt_auto_value").toString();
              *outHandled = true; return;
            }
            QInputDialog dlg(this); dlg.setInputMode(QInputDialog::TextInput);
            dlg.setWindowTitle(title); dlg.setLabelText(label); dlg.setTextValue(defaultValue);
            *outAccepted = (dlg.exec() == QDialog::Accepted);
            if (*outAccepted) *outValue = dlg.textValue();
            *outHandled = true;
          });

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::toastRequested, this,
          [this, uiState](const QString&, int severity, const QString& title, const QString& body, int durationMs) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
            if (statusBar()) statusBar()->showMessage(QStringLiteral("[%1] %2").arg(title, body), durationMs);
            if (!uiState->toastBanner) {
              auto* banner = new QFrame(this); banner->setObjectName(QStringLiteral("pluginToastBanner"));
              auto* hl = new QHBoxLayout(banner); hl->setContentsMargins(10, 6, 8, 6); hl->setSpacing(8);
              auto* lbl = new QLabel(banner); lbl->setObjectName(QStringLiteral("pluginToastLabel")); lbl->setWordWrap(true);
              auto* closeBtn = new QToolButton(banner); closeBtn->setObjectName(QStringLiteral("pluginToastDismissBtn"));
              const int closeSide = (std::max)(20, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 4);
              closeBtn->setText(QStringLiteral("✕")); closeBtn->setMinimumSize(closeSide, closeSide);
              closeBtn->setAccessibleName(tr("Dismiss Notification"));
              connect(closeBtn, &QToolButton::clicked, banner, &QWidget::hide);
              auto* escToast = new QShortcut(QKeySequence(Qt::Key_Escape), banner);
              escToast->setContext(Qt::WidgetWithChildrenShortcut);
              connect(escToast, &QShortcut::activated, banner, &QWidget::hide);
              hl->addWidget(lbl, 1); hl->addWidget(closeBtn);
              auto* timer = new QTimer(banner); timer->setSingleShot(true);
              connect(timer, &QTimer::timeout, banner, &QWidget::hide);
              connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
                      banner, [banner](const QString&) {
                        const auto p = gridlock::core::ThemeManager::activePalette();
                        const QFont uiF = gridlock::core::ThemeManager::uiFont();
                        const QString toastPt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
                        banner->setStyleSheet(QStringLiteral(
                            "QFrame#pluginToastBanner { background-color: %1; color: %2; border: 1px solid %3; "
                            "border-left: 4px solid %4; border-radius: 4px; } "
                            "QLabel#pluginToastLabel { color: %2; font-size: %5pt; background: transparent; border: none; }")
                            .arg(p.headerHex, p.textHex, p.borderHex, p.accentHex, toastPt));
                      });
              uiState->toastBanner = banner; uiState->toastLabel = lbl; uiState->toastTimer = timer;
            }
            const auto pal = gridlock::core::ThemeManager::activePalette();
            const QFont uiF = gridlock::core::ThemeManager::uiFont();
            const QString toastPt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
            const QString borderHex = (severity == GRIDLOCK_DIALOG_ERROR)     ? pal.errorHex
                                      : (severity == GRIDLOCK_DIALOG_WARNING) ? pal.warningHex
                                                                              : pal.accentHex;
            uiState->toastBanner->setStyleSheet(QStringLiteral(
                "QFrame#pluginToastBanner { background-color: %1; color: %2; border: 1px solid %3; "
                "border-left: 4px solid %4; border-radius: 4px; } "
                "QLabel#pluginToastLabel { color: %2; font-size: %5pt; background: transparent; border: none; }")
                .arg(pal.headerHex, pal.textHex, pal.borderHex, borderHex, toastPt));
            uiState->toastLabel->setText(QStringLiteral("<b>%1</b>: %2").arg(title.toHtmlEscaped(), body.toHtmlEscaped()));
            const int bannerW = std::clamp(width() / 3, 280, 440);
            uiState->toastBanner->setFixedWidth(bannerW);
            uiState->toastBanner->adjustSize();
            const int sbH = statusBar() ? statusBar()->height() : 24;
            uiState->toastBanner->move((std::max)(12, width() - bannerW - 16),
                                       (std::max)(36, height() - uiState->toastBanner->height() - sbH - 12));
            uiState->toastBanner->show();
            uiState->toastBanner->raise();
            uiState->toastTimer->start(std::clamp(durationMs, 500, 30000));
          });

  // Status-bar items, editor navigation/annotations, theme queries, and declarative reports.
  auto mountOrUpdateStatusItem = [this, bridge, uiState](const gridlock::core::plugins::PluginStatusItem& item) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !statusBar()) return;
    QToolButton* btn = uiState->statusButtons.value(item.itemId).data();
    if (!btn) {
      btn = new QToolButton(statusBar());
      btn->setObjectName(QStringLiteral("pluginStatusItem_") + item.itemId);
      btn->setMinimumHeight((std::max)(20, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 4));
      statusBar()->addPermanentWidget(btn);
      uiState->statusButtons.insert(item.itemId, btn);
    }
    uiState->statusColorTokens.insert(item.itemId, item.colorToken);
    btn->setText(item.text); btn->setToolTip(item.tooltip.isEmpty() ? item.text : item.tooltip);
    btn->setCursor(item.callback != nullptr ? Qt::PointingHandCursor : Qt::ArrowCursor);
    styleStatusButton(btn, item.colorToken);
    btn->disconnect(this);
    if (item.callback != nullptr) {
      const QString itemId = item.itemId;
      connect(btn, &QToolButton::clicked, this, [bridge, itemId]() { if (bridge) (void)bridge->invokeStatusItem(itemId); });
    }
    btn->show();
  };

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::statusItemUpdated, this, mountOrUpdateStatusItem);
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::statusItemRemoved, this,
          [this, uiState](const QString&, const QString& itemId) {
            uiState->statusColorTokens.remove(itemId);
            if (QToolButton* btn = uiState->statusButtons.take(itemId).data()) {
              if (statusBar()) statusBar()->removeWidget(btn);
              btn->setObjectName(QString()); btn->setParent(nullptr); btn->deleteLater();
            }
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::navigateRequested, this,
          [this](const QString&, const QString& filePath, int line, int column) {
            if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing) openFileAtLine(filePath, line, column);
          });

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::editorAnnotationUpdated, this,
          [this](const gridlock::core::plugins::PluginEditorAnnotation& ann) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->chrome.editorTabManager) return;
            const QString targetCanon = canonicalOrAbsolutePath(ann.filePath);
            for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews())
              if (v && canonicalOrAbsolutePath(v->currentFile()) == targetCanon)
                v->upsertPluginAnnotation({ann.pluginId, ann.annotationId, ann.line, ann.badgeText, ann.detailText, ann.colorToken});
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::editorAnnotationsCleared, this,
          [this](const QString& pluginId, const QString& idPrefix) {
            if (m_state->chrome.editorTabManager)
              for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) if (v) v->clearPluginAnnotations(pluginId, idPrefix);
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::themeInfoRequested, this,
          [](GridLockThemeInfo* outTheme, bool* outHandled) {
            if (outTheme && outHandled) { *outTheme = buildCurrentPluginThemeInfo(); *outHandled = true; }
          });
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          this, [this, uiState](bool) {
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->debug.pluginManager) return;
            for (auto it = uiState->statusButtons.cbegin(); it != uiState->statusButtons.cend(); ++it)
              if (it.value()) styleStatusButton(it.value(), uiState->statusColorTokens.value(it.key()));
            if (m_state->chrome.pluginReportDock) m_state->chrome.pluginReportDock->reloadStyle();
            const GridLockThemeInfo theme = buildCurrentPluginThemeInfo();
            const QString newId = QString::fromUtf8(theme.theme_id_utf8);
            if (newId != uiState->lastBroadcastThemeId || theme.is_dark != uiState->lastBroadcastIsDark) {
              uiState->lastBroadcastThemeId = newId; uiState->lastBroadcastIsDark = theme.is_dark;
              m_state->debug.pluginManager->notifyThemeChanged(theme);
            }
          });

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::reportViewPublished, this,
          [this](const gridlock::core::plugins::PluginReportPanel& panel) {
            if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing && m_state->chrome.pluginReportDock) m_state->chrome.pluginReportDock->upsertPanel(panel);
          });
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::reportViewClosed, this,
          [this](const QString& pluginId, const QString& panelId) {
            if (m_state->chrome.pluginReportDock) m_state->chrome.pluginReportDock->removePanel(pluginId, panelId);
          });
  if (m_state->chrome.pluginReportDock) {
    connect(m_state->chrome.pluginReportDock, &PluginReportDockWidget::panelClosedByUser, this, [this](const QString&, const QString&) {
      if (m_state->chrome.pluginReportDock && m_state->chrome.pluginReportDock->panelCount() == 0) m_state->chrome.pluginReportDock->hide();
    });
  }

  // Wire up the pre-mounted status-bar notification banner ("Hot-Reload Now" + "Restart GridLock Now").
  setupPluginRestartBanner();
  QFrame* restartNotice = findChild<QFrame*>(QStringLiteral("mainWindowPluginRestartBanner"));
  QLabel* noticeLbl = findChild<QLabel*>(QStringLiteral("mainWindowPluginRestartLabel"));
  if (auto* hotReloadBtn = findChild<QPushButton*>(QStringLiteral("pluginHotReloadBtn"))) {
    connect(hotReloadBtn, &QPushButton::clicked, this, [this, restartNotice, noticeLbl, enqueueConsoleLine]() {
      if (!m_state->debug.pluginManager) return;
      const int ranks = (m_state->debug.coordinator != nullptr && m_state->debug.coordinator->processCount() > 0)
                            ? m_state->debug.coordinator->processCount()
                            : (m_state->debug.debugSessionActive ? configuredRankCount() : 0);
      const bool hadPinnedUnique = m_state->debug.pluginManager->hasLoadedGnuUniquePlugins();
      const int rc = m_state->debug.pluginManager->hotReloadPlugins(ranks);
      const bool hasUniqueAfter = m_state->debug.pluginManager->hasLoadedGnuUniquePlugins();
      if (rc < 0 || hadPinnedUnique || hasUniqueAfter) {
        const QString warnMsg =
            (rc < 0)
                ? tr("Plugin callback active: full restart required")
                : tr("STB_GNU_UNIQUE ('u') symbols pinned by glibc (use -Wl,--version-script): full restart required");
        m_state->debug.pluginManager->setProperty("gl_restart_required", true);
        m_state->debug.pluginManager->setProperty("gl_gnu_unique_warning", rc >= 0);
        if (noticeLbl) noticeLbl->setText(warnMsg);
        if (restartNotice) restartNotice->setVisible(true);
        if (statusBar()) statusBar()->showMessage(warnMsg, 10000);
        enqueueConsoleLine(QStringLiteral("[Plugins] ") + warnMsg, true);
        return;
      }
      if (ranks > 0) m_state->debug.pluginSessionActive = true;
      if (noticeLbl) noticeLbl->setText(tr("Plugin changes require restart"));
      if (restartNotice) restartNotice->setVisible(false);
      if (statusBar()) statusBar()->showMessage(tr("Hot-reloaded %1 plugin(s) cleanly.").arg(rc), 5000);
    });
  }

  if (!m_state->chrome.toolsPluginsMenu && menuBar() != nullptr) {
    for (QAction* topAct : menuBar()->actions()) {
      QMenu* m = topAct ? topAct->menu() : nullptr;
      if (m != nullptr && topAct->text().contains(QStringLiteral("Tools"), Qt::CaseInsensitive)) {
        m->addSeparator();
        m_state->chrome.toolsPluginsMenu = m->addMenu(tr("Plugins"));
        m_state->chrome.toolsPluginsMenu->setObjectName(QStringLiteral("menuToolsPlugins"));
        connect(m_state->chrome.toolsPluginsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildToolsPluginsMenu);
        break;
      }
    }
  }

  auto reconcilePluginUiState = [this, bridge, uiState, mountOrUpdateStatusItem, syncAnnotationsForView]() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !bridge) return;
    QSet<QString> liveStatusIds;
    for (const auto& item : bridge->statusItems()) { liveStatusIds.insert(item.itemId); mountOrUpdateStatusItem(item); }
    for (const QString& existingId : uiState->statusButtons.keys()) {
      if (liveStatusIds.contains(existingId)) continue;
      uiState->statusColorTokens.remove(existingId);
      if (QToolButton* btn = uiState->statusButtons.take(existingId).data()) {
        if (statusBar()) statusBar()->removeWidget(btn);
        btn->setObjectName(QString()); btn->setParent(nullptr); btn->deleteLater();
      }
    }
    if (m_state->chrome.pluginReportDock) {
      QSet<QString> livePanelIds;
      for (const auto& p : bridge->reportPanels()) { livePanelIds.insert(p.panelId); m_state->chrome.pluginReportDock->upsertPanel(p); }
      if (livePanelIds.isEmpty() && m_state->chrome.pluginReportDock->panelCount() > 0) m_state->chrome.pluginReportDock->removePanelsForPlugin(QString());
    }
    if (m_state->chrome.editorTabManager) for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) syncAnnotationsForView(v);
  };

  connect(bridge, &gridlock::core::plugins::PluginHostBridge::registeredActionsChanged, this, &MainWindow::rebuildToolsPluginsMenu, Qt::QueuedConnection);
  connect(bridge, &gridlock::core::plugins::PluginHostBridge::menuActionsChanged, this, &MainWindow::rebuildToolsPluginsMenu, Qt::QueuedConnection);
  connect(bridge->commandRegistry(), &gridlock::core::plugins::CommandRegistry::commandsChanged, this, &MainWindow::rebuildToolsPluginsMenu, Qt::QueuedConnection);
  connect(m_state->debug.pluginManager, &gridlock::core::plugins::PluginManager::pluginsChanged, this,
          [this, restartNotice, noticeLbl, enqueueConsoleLine, reconcilePluginUiState]() {
            rebuildToolsPluginsMenu(); reconcilePluginUiState();
            if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->debug.pluginManager == nullptr) return;
            if (m_state->debug.coordinator != nullptr && m_state->debug.coordinator->processCount() > 0) m_state->debug.pluginSessionActive = true;
            const auto& list = m_state->debug.pluginManager->plugins();
            const bool needRestart = m_state->debug.pluginManager->property("gl_restart_required").toBool() ||
                                     std::any_of(list.cbegin(), list.cend(), [](const auto& i) { return i.requiresRestart; });
            if (restartNotice != nullptr) {
              if (noticeLbl != nullptr) {
                noticeLbl->setText(
                    m_state->debug.pluginManager->property("gl_gnu_unique_warning").toBool()
                        ? tr("STB_GNU_UNIQUE ('u') symbols pinned by glibc (use -Wl,--version-script): full restart required")
                        : tr("Plugin changes require restart"));
              }
              const bool wasHidden = restartNotice->isHidden();
              restartNotice->setVisible(needRestart);
              if (needRestart && wasHidden) {
                if (statusBar() != nullptr)
                  statusBar()->showMessage(tr("Plugin settings updated: click 'Hot-Reload Now' or 'Restart GridLock Now'."), 10000);
                enqueueConsoleLine(QStringLiteral("[Plugins] Click Hot-Reload Now or Restart GridLock to apply plugin updates."), false);
              }
            }
          });

  if (m_state->chrome.runAction != nullptr) {
    connect(m_state->chrome.runAction, &QAction::changed, this, [this]() {
      if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->debug.pluginManager == nullptr) return;
      const bool active = m_state->debug.debugSessionActive || (m_state->debug.coordinator != nullptr && m_state->debug.coordinator->processCount() > 0);
      if (active && !m_state->debug.pluginSessionActive) {
        const int ranks = (m_state->debug.coordinator != nullptr && m_state->debug.coordinator->processCount() > 0) ? m_state->debug.coordinator->processCount() : configuredRankCount();
        notifySessionStart(ranks, activeTargetBinaryPath());
      } else if (!active && m_state->debug.pluginSessionActive) notifySessionEnd();
    });
  }
  if (m_state->chrome.stopAction != nullptr) {
    connect(m_state->chrome.stopAction, &QAction::triggered, this, [this]() { if (m_state->debug.pluginSessionActive) notifySessionEnd(); });
  }

  initializeDeclarativePluginSurfaces(bridge);
  bindPluginCoordinatorSignals(m_state->debug.coordinator);
  m_state->debug.pluginManager->discoverAndLoad();
  reconcilePluginUiState();
  rebuildToolsPluginsMenu();
}

}  // namespace gridlock::ui
