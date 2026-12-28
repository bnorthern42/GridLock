/**
 * @file test_code_minimap.cpp
 * @brief Verifies CodeMinimapWidget visibility, View/context menu toggles, Preferences master gate,
 *        click/drag scroll navigation, dark/light theme sync, large-buffer performance, and config persistence.
 */

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFile>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/CodeMinimapWidget.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::ThemeManager;
using gridlock::ui::CodeMinimapWidget;
using gridlock::ui::MainWindow;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::SourceCodeView;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

QAction* findActionRecursive(const QMenu* menu, const QString& objectName) {
  if (!menu) return nullptr;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (act->objectName() == objectName) return act;
    if (QMenu* sub = act->menu()) {
      if (QAction* found = findActionRecursive(sub, objectName)) return found;
    }
  }
  return nullptr;
}

QMenu* findTopMenu(MainWindow& mw, const QString& plainTitle) {
  if (!mw.menuBar()) return nullptr;
  for (QAction* act : mw.menuBar()->actions()) {
    if (!act || !act->menu()) continue;
    QString title = act->text();
    title.remove(QLatin1Char('&'));
    if (title.compare(plainTitle, Qt::CaseInsensitive) == 0) return act->menu();
  }
  return nullptr;
}

void triggerPreferencesMinimapMaster(bool enabled) {
  PreferencesDialog dlg;
  auto* cb = dlg.findChild<QCheckBox*>(QStringLiteral("editorMinimapEnabledCheck"));
  QVERIFY2(cb != nullptr, "Preferences -> Editing must expose editorMinimapEnabledCheck");
  cb->setChecked(enabled);
  auto* box = dlg.findChild<QDialogButtonBox*>();
  QVERIFY2(box != nullptr, "PreferencesDialog must have QDialogButtonBox");
  QPushButton* applyBtn = box->button(QDialogButtonBox::Apply);
  QVERIFY2(applyBtn != nullptr, "PreferencesDialog must expose Apply button");
  applyBtn->click();
  QCoreApplication::processEvents();
}

QPoint codeViewportPoint(const SourceCodeView* editor) {
  const int x = editor ? (editor->lineNumberAreaWidth() + 24) : 80;
  return QPoint(x, 20);
}

}  // namespace

class TestCodeMinimap : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    m_tmpDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmpDir->isValid());
    const QByteArray cfgPath = m_tmpDir->filePath(QStringLiteral("cfg")).toUtf8();
    const QByteArray statePath = m_tmpDir->filePath(QStringLiteral("state")).toUtf8();
    const QByteArray cachePath = m_tmpDir->filePath(QStringLiteral("cache")).toUtf8();
    m_cfgGuard = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", cfgPath);
    m_xdgCfgGuard = std::make_unique<ScopedEnvGuard>("XDG_CONFIG_HOME", cfgPath);
    m_xdgStateGuard = std::make_unique<ScopedEnvGuard>("XDG_STATE_HOME", statePath);
    m_xdgCacheGuard = std::make_unique<ScopedEnvGuard>("XDG_CACHE_HOME", cachePath);
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void cleanup() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
  }

  void defaultEnabledAndMenuToggleSync() {
    auto& cfg = ConfigManager::instance();
    QVERIFY(cfg.minimapEnabled());
    QVERIFY(cfg.minimapVisible());

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    const QString srcFile = m_tmpDir->filePath(QStringLiteral("minimap_demo.cpp"));
    {
      QFile f(srcFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int main() {\n  return 0;\n}\n");
    }
    mw.loadSourceFile(srcFile);
    QCoreApplication::processEvents();

    SourceCodeView* mainEditor = mw.getSourceCodeView();
    QVERIFY(mainEditor != nullptr);
    SourceCodeView secondaryEditor;
    secondaryEditor.resize(640, 480);
    secondaryEditor.show();
    QCoreApplication::processEvents();

    QVERIFY(mainEditor->minimapWidget() != nullptr);
    QVERIFY(secondaryEditor.minimapWidget() != nullptr);
    QVERIFY(mainEditor->isMinimapVisible());
    QVERIFY(secondaryEditor.isMinimapVisible());

    QMenu* viewMenu = findTopMenu(mw, QStringLiteral("View"));
    QVERIFY(viewMenu != nullptr);
    QAction* viewToggle = findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap"));
    QVERIFY2(viewToggle != nullptr, "View menu must contain actionViewToggleMinimap when enabled");
    QVERIFY(viewToggle->isCheckable());
    QVERIFY(viewToggle->isChecked());

    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QVERIFY(ctxMenu != nullptr);
      QAction* ctxToggle = findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap"));
      QVERIFY2(ctxToggle != nullptr, "Editor context menu must contain editorContextToggleMinimap when enabled");
      QVERIFY(ctxToggle->isCheckable());
      QVERIFY(ctxToggle->isChecked());
    }

    // Toggle off via View menu -> hides minimaps across all open editors and syncs context menu.
    viewToggle->setChecked(false);
    QCoreApplication::processEvents();
    QVERIFY(!cfg.minimapVisible());
    QVERIFY(!mainEditor->isMinimapVisible());
    QVERIFY(!secondaryEditor.isMinimapVisible());

    // Toggle back on via Editor context menu -> shows minimaps and syncs View menu.
    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QAction* ctxToggle = findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap"));
      QVERIFY(ctxToggle != nullptr);
      QVERIFY(!ctxToggle->isChecked());
      ctxToggle->setChecked(true);
      QCoreApplication::processEvents();
    }

    QVERIFY(cfg.minimapVisible());
    QVERIFY(mainEditor->isMinimapVisible());
    QVERIFY(secondaryEditor.isMinimapVisible());
    QVERIFY(viewToggle->isChecked());
  }

  void preferencesMasterDisableRemovesMenuTogglesAndPreservesVisibleState() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    const QString srcFile = m_tmpDir->filePath(QStringLiteral("minimap_demo.cpp"));
    {
      QFile f(srcFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int main() {\n  return 0;\n}\n");
    }
    mw.loadSourceFile(srcFile);
    QCoreApplication::processEvents();

    SourceCodeView* mainEditor = mw.getSourceCodeView();
    QVERIFY(mainEditor != nullptr);
    SourceCodeView secondaryEditor;
    secondaryEditor.resize(640, 480);
    secondaryEditor.show();
    QCoreApplication::processEvents();

    QMenu* viewMenu = findTopMenu(mw, QStringLiteral("View"));
    QVERIFY(viewMenu != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap")) != nullptr);

    // Disable master switch via Preferences -> Editing.
    triggerPreferencesMinimapMaster(false);

    QVERIFY(!cfg.minimapEnabled());
    QVERIFY2(cfg.minimapVisible(), "Disabling master switch must preserve saved minimap_visible preference");
    QVERIFY(!mainEditor->isMinimapVisible());
    QVERIFY(!secondaryEditor.isMinimapVisible());

    // Both View menu and Editor context menu must completely omit the toggle action.
    QVERIFY2(findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap")) == nullptr,
             "View menu must remove actionViewToggleMinimap when master gate is disabled");
    QVERIFY2(mw.findChild<QAction*>(QStringLiteral("actionViewToggleMinimap")) == nullptr,
             "MainWindow QObject tree must not retain detached actionViewToggleMinimap");
    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QVERIFY(ctxMenu != nullptr);
      QVERIFY2(findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap")) == nullptr,
               "Editor context menu must omit editorContextToggleMinimap when master gate is disabled");
    }

    // Re-enable master switch via Preferences -> restores both toggles and previous visible state immediately.
    triggerPreferencesMinimapMaster(true);

    QVERIFY(cfg.minimapEnabled());
    QVERIFY(cfg.minimapVisible());
    QVERIFY(mainEditor->isMinimapVisible());
    QVERIFY(secondaryEditor.isMinimapVisible());

    QAction* restoredViewToggle = findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap"));
    QVERIFY2(restoredViewToggle != nullptr, "View menu must restore actionViewToggleMinimap immediately");
    QVERIFY(restoredViewToggle->isChecked());

    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QAction* restoredCtxToggle = findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap"));
      QVERIFY2(restoredCtxToggle != nullptr, "Context menu must restore editorContextToggleMinimap immediately");
      QVERIFY(restoredCtxToggle->isChecked());
    }

    // Verify preserving visible=false across disable -> re-enable round-trip as well.
    restoredViewToggle->setChecked(false);
    QCoreApplication::processEvents();
    QVERIFY(!cfg.minimapVisible());
    QVERIFY(!mainEditor->isMinimapVisible());

    triggerPreferencesMinimapMaster(false);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap")) == nullptr);
    triggerPreferencesMinimapMaster(true);

    QAction* reRestored = findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap"));
    QVERIFY(reRestored != nullptr);
    QVERIFY2(!reRestored->isChecked(), "Re-enabling master gate must preserve prior minimap_visible=false");
    QVERIFY(!mainEditor->isMinimapVisible());
  }

  void clickAndDragNavigationScrollsProportionally() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);

    SourceCodeView view;
    QStringList lines;
    lines.reserve(400);
    for (int i = 1; i <= 400; ++i) {
      lines.append(QStringLiteral("int compute_line_%1(int x) { return x * %1; }").arg(i));
    }
    view.setPlainText(lines.join(QLatin1Char('\n')));
    view.resize(800, 480);
    view.show();
    QCoreApplication::processEvents();

    CodeMinimapWidget* mm = view.minimapWidget();
    QVERIFY(mm != nullptr);
    QVERIFY(mm->isVisible());
    QVERIFY(mm->width() > 20);
    QVERIFY(mm->height() > 200);
    QCOMPARE(view.editorViewport()->first_visible_line(), size_t{0});

    // Click at ~75% down the minimap -> editor scrolls cleanly into the lower half.
    const QPointF clickPos(mm->width() * 0.5, mm->height() * 0.75);
    QMouseEvent pressEv(QEvent::MouseButtonPress, clickPos, mm->mapToGlobal(clickPos),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &pressEv);
    QCoreApplication::processEvents();

    const size_t afterClickLine = view.editorViewport()->first_visible_line();
    QVERIFY2(afterClickLine >= 180,
             qPrintable(QStringLiteral("Expected scroll into lower half, got line %1").arg(afterClickLine)));

    // Drag further down to ~95% -> scrolls further toward end of file.
    const QPointF dragPos(mm->width() * 0.5, mm->height() * 0.95);
    QMouseEvent moveEv(QEvent::MouseMove, dragPos, mm->mapToGlobal(dragPos),
                       Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &moveEv);
    QCoreApplication::processEvents();

    const size_t afterDragLine = view.editorViewport()->first_visible_line();
    QVERIFY2(afterDragLine > afterClickLine,
             qPrintable(QStringLiteral("Expected drag to advance scroll (%1 -> %2)").arg(afterClickLine).arg(afterDragLine)));

    QMouseEvent releaseEv(QEvent::MouseButtonRelease, dragPos, mm->mapToGlobal(dragPos),
                          Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &releaseEv);
    QCoreApplication::processEvents();
  }

  void themeSwitchAndLargeBufferPerformance() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);

    SourceCodeView view;
    view.resize(800, 480);
    view.show();
    QCoreApplication::processEvents();

    CodeMinimapWidget* mm = view.minimapWidget();
    QVERIFY(mm != nullptr);

    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    view.reloadStyle();
    const QColor darkBg = mm->backgroundColor();

    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    view.reloadStyle();
    const QColor lightBg = mm->backgroundColor();

    QVERIFY2(lightBg != darkBg, "Minimap background must update when switching dark -> light theme");
    QVERIFY2(lightBg.lightness() > darkBg.lightness() + 80,
             qPrintable(QStringLiteral("Expected light theme bg (%1) much brighter than dark bg (%2)")
                            .arg(lightBg.name(), darkBg.name())));

    // 50,000-line buffer must render quickly via bounded sampling without hanging.
    QString big;
    big.reserve(50000 * 32);
    for (int i = 0; i < 50000; ++i) {
      big.append(QStringLiteral("  double val_%1 = compute(%1);\n").arg(i));
    }
    view.setPlainText(big);
    QCoreApplication::processEvents();

    QElapsedTimer timer;
    timer.start();
    const QPixmap rendered = mm->grab();
    const qint64 elapsedMs = timer.elapsed();
    QVERIFY(!rendered.isNull());
    QVERIFY2(elapsedMs < 2000,
             qPrintable(QStringLiteral("Expected 50k-line minimap paint under 2000ms, took %1ms").arg(elapsedMs)));

    // Scrolling must reuse the cached code pixmap rather than rebuilding it.
    const uint64_t buildsAfterFirstPaint = mm->cacheRebuildCount();
    QVERIFY(buildsAfterFirstPaint >= 1);
    QScrollBar* vsb = view.editorViewport()->verticalScrollBar();
    QVERIFY(vsb != nullptr);
    vsb->setValue(vsb->maximum() / 2);
    QCoreApplication::processEvents();
    (void)mm->grab();
    QCOMPARE(mm->cacheRebuildCount(), buildsAfterFirstPaint);
  }

  void configPersistenceRoundTrip() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(false);
    cfg.setMinimapVisible(false);

    QFile tomlFile(cfg.configFilePath());
    QVERIFY(tomlFile.open(QIODevice::ReadOnly));
    const QByteArray raw = tomlFile.readAll();
    tomlFile.close();
    QVERIFY(raw.contains("minimap_enabled = false"));
    QVERIFY(raw.contains("minimap_visible = false"));

    const auto reload1 = cfg.reloadGlobalConfigStaged();
    QVERIFY(reload1.ok);
    QVERIFY(!cfg.minimapEnabled());
    QVERIFY(!cfg.minimapVisible());

    cfg.setMinimapEnabled(true);
    const auto reload2 = cfg.reloadGlobalConfigStaged();
    QVERIFY(reload2.ok);
    QVERIFY(cfg.minimapEnabled());
    QVERIFY(!cfg.minimapVisible());
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestCodeMinimap)
#include "test_code_minimap.moc"
