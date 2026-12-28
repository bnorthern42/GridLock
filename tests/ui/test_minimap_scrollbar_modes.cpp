/**
 * @file test_minimap_scrollbar_modes.cpp
 * @brief Headless UI regression tests verifying editor.minimap_scrollbar_mode ("both" vs
 *        "replace_scrollbar"), safe native scrollbar fallback on hide/disable/narrow/CSV views,
 *        minimap scroll parity (wheel, drag to top/bottom, PageDown, >= 18px slider on 50k lines),
 *        viewport width reclamation without horizontal scrollbar overlap, config persistence, and
 *        Preferences Cancel safety.
 */

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/editor/EditorViewport.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/CodeMinimapWidget.hpp"
#include "ui/views/editor/CsvTablePreviewWidget.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

using gridlock::core::ConfigManager;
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

QPoint codeViewportPoint(const SourceCodeView* editor) {
  const int x = editor ? (editor->lineNumberAreaWidth() + 24) : 80;
  return QPoint(x, 20);
}

QString makeNumberedCode(int lineCount, int extraColChars = 0) {
  QString out;
  out.reserve(lineCount * (42 + extraColChars));
  const QString pad(extraColChars, QLatin1Char('x'));
  for (int i = 1; i <= lineCount; ++i) {
    out.append(QStringLiteral("int compute_line_%1(int a) { return a + %1; }%2\n").arg(i).arg(pad));
  }
  return out;
}

}  // namespace

class TestMinimapScrollbarModes : public QObject {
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
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);
    QCoreApplication::processEvents();
  }

  void bothModeKeepsMinimapAndNativeScrollbarActive() {
    auto& cfg = ConfigManager::instance();
    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::Both);
    QVERIFY(cfg.minimapEnabled());
    QVERIFY(cfg.minimapVisible());

    SourceCodeView view;
    view.setPlainText(makeNumberedCode(300));
    view.resize(800, 420);
    view.show();
    QCoreApplication::processEvents();

    QVERIFY(view.isMinimapVisible());
    QCOMPARE(view.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QVERIFY(view.editorViewport()->verticalScrollBar()->maximum() > 0);
    QVERIFY(view.editorViewport()->verticalScrollBar()->isVisible());
  }

  void replaceScrollbarModeAndSafetyFallbacksAcrossAllPaths() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    const QString srcFile = m_tmpDir->filePath(QStringLiteral("scroll_demo.cpp"));
    {
      QFile f(srcFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write(makeNumberedCode(400).toUtf8());
    }
    mw.loadSourceFile(srcFile);
    QCoreApplication::processEvents();

    SourceCodeView* mainEditor = mw.getSourceCodeView();
    QVERIFY(mainEditor != nullptr);
    SourceCodeView secondaryEditor;
    secondaryEditor.setPlainText(makeNumberedCode(400));
    secondaryEditor.resize(700, 420);
    secondaryEditor.show();
    QCoreApplication::processEvents();

    // Apply replace_scrollbar via Preferences -> Editing.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* modeCombo = dlg.findChild<QComboBox*>(QStringLiteral("prefsMinimapScrollbarModeCombo"));
      QVERIFY2(modeCombo != nullptr, "Preferences -> Editing must expose prefsMinimapScrollbarModeCombo");
      QVERIFY(!modeCombo->accessibleName().trimmed().isEmpty());
      const int repIdx = modeCombo->findData(QStringLiteral("replace_scrollbar"));
      QVERIFY2(repIdx >= 0, "prefsMinimapScrollbarModeCombo must include replace_scrollbar option");
      modeCombo->setCurrentIndex(repIdx);

      auto* box = dlg.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      QPushButton* applyBtn = box->button(QDialogButtonBox::Apply);
      QVERIFY(applyBtn != nullptr);
      applyBtn->click();
      QCoreApplication::processEvents();
    }

    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    QVERIFY(mainEditor->isMinimapVisible());
    QVERIFY(secondaryEditor.isMinimapVisible());
    QCOMPARE(mainEditor->editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QVERIFY(!secondaryEditor.editorViewport()->verticalScrollBar()->isVisible());

    // Safety fallback #1: toggling minimap hidden via View menu restores native scrollbar immediately.
    QMenu* viewMenu = findTopMenu(mw, QStringLiteral("View"));
    QVERIFY(viewMenu != nullptr);
    QAction* viewToggle = findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap"));
    QVERIFY(viewToggle != nullptr);
    viewToggle->setChecked(false);
    QCoreApplication::processEvents();

    QVERIFY(!mainEditor->isMinimapVisible());
    QVERIFY(!secondaryEditor.isMinimapVisible());
    QCOMPARE(mainEditor->editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QVERIFY(secondaryEditor.editorViewport()->verticalScrollBar()->isVisible());

    // Re-show via Editor context menu -> hides scrollbar again in replace_scrollbar mode.
    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QVERIFY(ctxMenu != nullptr);
      QAction* ctxToggle = findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap"));
      QVERIFY(ctxToggle != nullptr);
      QVERIFY(!ctxToggle->isChecked());
      ctxToggle->setChecked(true);
      QCoreApplication::processEvents();
    }
    QVERIFY(mainEditor->isMinimapVisible());
    QCOMPARE(mainEditor->editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);

    // Safety fallback #2: narrow editor where minimap auto-hides restores native scrollbar.
    secondaryEditor.resize(200, 420);
    QCoreApplication::processEvents();
    QVERIFY(!secondaryEditor.isMinimapVisible());
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    secondaryEditor.resize(700, 420);
    QCoreApplication::processEvents();
    QVERIFY(secondaryEditor.isMinimapVisible());
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);

    // Safety fallback #3: disabling Enable Code Minimap in Preferences disables the mode combo,
    // removes View/context toggles, hides minimaps, and guarantees native scrollbar visible.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* masterCb = dlg.findChild<QCheckBox*>(QStringLiteral("editorMinimapEnabledCheck"));
      auto* modeCombo = dlg.findChild<QComboBox*>(QStringLiteral("prefsMinimapScrollbarModeCombo"));
      auto* noteLbl = dlg.findChild<QLabel*>(QStringLiteral("prefsMinimapScrollbarDisabledNote"));
      QVERIFY(masterCb != nullptr);
      QVERIFY(modeCombo != nullptr);
      QVERIFY(noteLbl != nullptr);
      QVERIFY(modeCombo->isEnabled());
      QVERIFY(!noteLbl->isVisibleTo(&dlg));

      masterCb->setChecked(false);
      QCoreApplication::processEvents();
      QVERIFY2(!modeCombo->isEnabled(), "Mode combo must disable when Enable Code Minimap is unchecked");
      QVERIFY2(noteLbl->isVisibleTo(&dlg), "Disabled note must appear when Enable Code Minimap is unchecked");

      auto* box = dlg.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      box->button(QDialogButtonBox::Apply)->click();
      QCoreApplication::processEvents();
    }

    QVERIFY(!cfg.minimapEnabled());
    QVERIFY(!mainEditor->isMinimapVisible());
    QVERIFY(!secondaryEditor.isMinimapVisible());
    QCOMPARE(mainEditor->editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionViewToggleMinimap")) == nullptr);
    {
      std::unique_ptr<QMenu> ctxMenu(mainEditor->createEditorContextMenuAt(codeViewportPoint(mainEditor)));
      QVERIFY(findActionRecursive(ctxMenu.get(), QStringLiteral("editorContextToggleMinimap")) == nullptr);
    }

    // Re-enabling Enable Code Minimap restores prior replace_scrollbar mode and minimap visibility.
    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* masterCb = dlg.findChild<QCheckBox*>(QStringLiteral("editorMinimapEnabledCheck"));
      auto* modeCombo = dlg.findChild<QComboBox*>(QStringLiteral("prefsMinimapScrollbarModeCombo"));
      QVERIFY(masterCb != nullptr);
      QVERIFY(modeCombo != nullptr);
      QVERIFY(!modeCombo->isEnabled());
      QCOMPARE(modeCombo->currentData().toString(), QStringLiteral("replace_scrollbar"));

      masterCb->setChecked(true);
      QCoreApplication::processEvents();
      QVERIFY(modeCombo->isEnabled());
      dlg.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
      QCoreApplication::processEvents();
    }

    QVERIFY(cfg.minimapEnabled());
    QVERIFY(cfg.minimapVisible());
    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    QVERIFY(mainEditor->isMinimapVisible());
    QVERIFY(secondaryEditor.isMinimapVisible());
    QCOMPARE(mainEditor->editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QCOMPARE(secondaryEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);

    // Non-text preview widget (CSV table) keeps its native vertical scrollbar unaffected.
    const QString bigCsv = m_tmpDir->filePath(QStringLiteral("big.csv"));
    {
      QFile f(bigCsv);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("col_a,col_b,col_c\n");
      for (int i = 0; i < 12000; ++i) {
        f.write("12345678,87654321,abcdefghi\n");
      }
    }
    gridlock::ui::CsvTablePreviewWidget csvPreview;
    QVERIFY(csvPreview.loadFile(bigCsv));
    csvPreview.resize(640, 360);
    csvPreview.show();
    QCoreApplication::processEvents();
    auto* csvTable = csvPreview.findChild<QAbstractScrollArea*>();
    QVERIFY(csvTable != nullptr);
    QVERIFY(csvTable->verticalScrollBarPolicy() != Qt::ScrollBarAlwaysOff);
  }

  void scrollParityAndMinimumSliderHeightInReplaceScrollbarMode() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);

    // 1. 500-line file: wheel over minimap, drag to bottom, drag to top, and PageDown.
    SourceCodeView view;
    view.setPlainText(makeNumberedCode(500));
    view.resize(800, 420);
    view.show();
    QCoreApplication::processEvents();

    QCOMPARE(view.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    CodeMinimapWidget* mm = view.minimapWidget();
    QScrollBar* vsb = view.editorViewport()->verticalScrollBar();
    QVERIFY(mm != nullptr && mm->isVisible());
    QVERIFY(vsb != nullptr && vsb->maximum() > 0);
    QCOMPARE(vsb->value(), vsb->minimum());

    // Mouse wheel down over minimap scrolls editor even though native scrollbar is hidden.
    const QPointF wheelPos(mm->width() * 0.5, mm->height() * 0.5);
    QWheelEvent wheelDown(wheelPos, mm->mapToGlobal(wheelPos), QPoint(), QPoint(0, -240),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(mm, &wheelDown);
    QCoreApplication::processEvents();
    QVERIFY2(vsb->value() > 0, "Wheel scroll over minimap must scroll editor in replace_scrollbar mode");

    // Drag slider cleanly to the very bottom (exact maximum()) and back to the very top (exact minimum()).
    const QRectF startSlider = mm->viewportIndicatorRect();
    const QPointF grabPt(startSlider.center().x(), startSlider.center().y());
    QMouseEvent pressEv(QEvent::MouseButtonPress, grabPt, mm->mapToGlobal(grabPt),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &pressEv);

    const QPointF bottomPt(mm->width() * 0.5, static_cast<qreal>(mm->height() + 40));
    QMouseEvent dragBotEv(QEvent::MouseMove, bottomPt, mm->mapToGlobal(bottomPt),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &dragBotEv);
    QCoreApplication::processEvents();
    QCOMPARE(vsb->value(), vsb->maximum());

    const QPointF topPt(mm->width() * 0.5, -40.0);
    QMouseEvent dragTopEv(QEvent::MouseMove, topPt, mm->mapToGlobal(topPt),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &dragTopEv);
    QCoreApplication::processEvents();
    QCOMPARE(vsb->value(), vsb->minimum());

    QMouseEvent relEv(QEvent::MouseButtonRelease, topPt, mm->mapToGlobal(topPt),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &relEv);
    QCoreApplication::processEvents();

    // Keyboard PageDown scrolls editor and advances minimap slider position.
    const qreal sliderTopBeforePgDn = mm->viewportIndicatorRect().top();
    view.editorViewport()->setFocus();
    QKeyEvent pgDn(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
    QCoreApplication::sendEvent(view.editorViewport(), &pgDn);
    QCoreApplication::processEvents();
    QVERIFY2(vsb->value() > 0, "PageDown must scroll editor when vertical scrollbar is hidden");
    QVERIFY2(mm->viewportIndicatorRect().top() > sliderTopBeforePgDn,
             "Minimap viewport slider must advance after PageDown");

    // 2. 50,000-line file: slider height stays >= 18px and reaches exact minimum/maximum.
    view.setPlainText(makeNumberedCode(50000));
    QCoreApplication::processEvents();
    QVERIFY(vsb->maximum() > 100000);
    const QRectF bigSlider = mm->viewportIndicatorRect();
    QVERIFY2(bigSlider.height() >= 18.0,
             qPrintable(QStringLiteral("Expected 50k-line slider height >= 18px, got %1")
                            .arg(bigSlider.height())));

    const QPointF clickBottom(mm->width() * 0.5, static_cast<qreal>(mm->height() - 1));
    QMouseEvent botClick(QEvent::MouseButtonPress, clickBottom, mm->mapToGlobal(clickBottom),
                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &botClick);
    QMouseEvent botRel(QEvent::MouseButtonRelease, clickBottom, mm->mapToGlobal(clickBottom),
                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &botRel);
    QCoreApplication::processEvents();
    QCOMPARE(vsb->value(), vsb->maximum());

    const QPointF clickTop(mm->width() * 0.5, 0.0);
    QMouseEvent topClick(QEvent::MouseButtonPress, clickTop, mm->mapToGlobal(clickTop),
                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &topClick);
    QMouseEvent topRel(QEvent::MouseButtonRelease, clickTop, mm->mapToGlobal(clickTop),
                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(mm, &topRel);
    QCoreApplication::processEvents();
    QCOMPARE(vsb->value(), vsb->minimum());
  }

  void togglingModesReclaimsScrollbarWidthWithoutHorizontalOverlap() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);

    SourceCodeView view;
    view.setLineWrapMode(SourceCodeView::NoWrap);
    view.setPlainText(makeNumberedCode(300, /*extraColChars=*/180));
    view.resize(760, 420);
    view.show();
    QCoreApplication::processEvents();
    (void)view.grab();
    QCoreApplication::processEvents();

    CodeMinimapWidget* mm = view.minimapWidget();
    QVERIFY(mm != nullptr && mm->isVisible());
    const int vpWidthBoth = view.editorViewport()->viewport()->width();
    QScrollBar* hsb = view.editorViewport()->horizontalScrollBar();
    QVERIFY(hsb != nullptr && hsb->maximum() > 0);
    QVERIFY(hsb->isVisible());
    const QRect hsbInView(view.editorViewport()->mapTo(&view, hsb->geometry().topLeft()), hsb->size());
    QVERIFY2(!hsbInView.intersects(mm->geometry()),
             "Horizontal scrollbar must not overlap minimap in both mode");

    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    QCoreApplication::processEvents();
    const int vpWidthReplace = view.editorViewport()->viewport()->width();
    QVERIFY2(vpWidthReplace > vpWidthBoth,
             qPrintable(QStringLiteral("Expected viewport width to reclaim scrollbar strip (%1 -> %2)")
                            .arg(vpWidthBoth)
                            .arg(vpWidthReplace)));
    const QRect hsbInViewReplace(view.editorViewport()->mapTo(&view, hsb->geometry().topLeft()), hsb->size());
    QVERIFY2(!hsbInViewReplace.intersects(mm->geometry()),
             "Horizontal scrollbar must not overlap minimap in replace_scrollbar mode");
    QVERIFY2(view.editorViewport()->geometry().right() + 1 == mm->geometry().left(),
             "Editor viewport must sit flush against minimap with zero stale gap");

    // Switching back to both restores the scrollbar and shrinks viewport width cleanly.
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);
    QCoreApplication::processEvents();
    QCOMPARE(view.editorViewport()->viewport()->width(), vpWidthBoth);
  }

  void configPersistenceGarbageFallbackAndPreferencesCancelSafety() {
    auto& cfg = ConfigManager::instance();
    cfg.setMinimapEnabled(true);
    cfg.setMinimapVisible(true);
    cfg.setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);

    // Persisted to config.toml without clobbering sibling [editor] keys.
    {
      QFile tomlFile(cfg.configFilePath());
      QVERIFY(tomlFile.open(QIODevice::ReadOnly));
      const QString raw = QString::fromUtf8(tomlFile.readAll());
      QVERIFY2(raw.contains(QStringLiteral("minimap_scrollbar_mode = 'replace_scrollbar'")) ||
                   raw.contains(QStringLiteral("minimap_scrollbar_mode = \"replace_scrollbar\"")),
               qPrintable(QStringLiteral("Expected minimap_scrollbar_mode in config.toml:\n%1").arg(raw)));
      QVERIFY(raw.contains(QStringLiteral("minimap_enabled = true")));
      QVERIFY(raw.contains(QStringLiteral("minimap_visible = true")));
    }

    QVERIFY(cfg.reloadGlobalConfigStaged().ok);
    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);

    // Corrupt / unknown TOML value falls back cleanly to "both".
    {
      QFile tomlFile(cfg.configFilePath());
      QVERIFY(tomlFile.open(QIODevice::ReadOnly));
      QString raw = QString::fromUtf8(tomlFile.readAll());
      tomlFile.close();
      raw.replace(QRegularExpression(QStringLiteral("minimap_scrollbar_mode\\s*=\\s*['\"]replace_scrollbar['\"]")),
                  QStringLiteral("minimap_scrollbar_mode = \"totally_invalid_mode\""));
      QVERIFY(raw.contains(QStringLiteral("totally_invalid_mode")));
      QVERIFY(tomlFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
      const QByteArray bytes = raw.toUtf8();
      QCOMPARE(tomlFile.write(bytes), bytes.size());
    }
    QVERIFY(cfg.reloadGlobalConfigStaged().ok);
    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::Both);

    // Preferences Cancel must NOT mutate live open editors or persisted mode.
    SourceCodeView liveEditor;
    liveEditor.setPlainText(makeNumberedCode(300));
    liveEditor.resize(760, 420);
    liveEditor.show();
    QCoreApplication::processEvents();
    QCOMPARE(liveEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);

    {
      PreferencesDialog dlg(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
      auto* modeCombo = dlg.findChild<QComboBox*>(QStringLiteral("prefsMinimapScrollbarModeCombo"));
      QVERIFY(modeCombo != nullptr);
      const int repIdx = modeCombo->findData(QStringLiteral("replace_scrollbar"));
      QVERIFY(repIdx >= 0);
      modeCombo->setCurrentIndex(repIdx);
      QCoreApplication::processEvents();

      // Still unchanged live before Apply/OK.
      QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::Both);
      QCOMPARE(liveEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);

      auto* box = dlg.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      box->button(QDialogButtonBox::Cancel)->click();
      QCoreApplication::processEvents();
    }

    QCOMPARE(cfg.minimapScrollbarMode(), ConfigManager::MinimapScrollbarMode::Both);
    QCOMPARE(liveEditor.editorViewport()->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestMinimapScrollbarModes)
#include "test_minimap_scrollbar_modes.moc"
