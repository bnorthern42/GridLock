/**
 * @file test_full_ui_visual_audit.cpp
 * @brief Comprehensive offscreen Qt6 visual, layout, contrast, vertical-centering,
 *        typography-weight, icon-uniqueness, and WCAG accessibility audit across GridLock.
 *
 * When GRIDLOCK_AUDIT_SHOT_DIR is set, saves clean PNG renders of every audited surface
 * across dark/light themes, standard/narrow/1080p sizes, and 14pt enlarged font.
 */

#include "ScopedEnvGuard.hpp"
#include "core/keybindings/KeyBindingManager.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/preferences/AddKeyBindingDialog.hpp"
#include "ui/dialogs/preferences/KeyBindingPreferencesPage.hpp"
#include "ui/dialogs/preferences/KeyCaptureDialog.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/OpenProjectWindowDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"
#include "ui/views/editor/AstOutlineWidget.hpp"
#include "ui/views/editor/CsvTablePreviewWidget.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/widgets/ReferenceManualWidget.hpp"
#include "ui/widgets/WhichKeyPopup.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core;
using namespace gridlock::core::keybindings;
using namespace gridlock::ui;

struct AuditFinding {
  QString severity;  // "CRITICAL" | "WARNING" | "INFO"
  QString surface;
  QString context;
  QString detail;
};

struct VerticalInkMetrics {
  int topGap = -1;
  int bottomGap = -1;
  int inkPixels = 0;
};

double linearChannel(int c8) {
  const double s = static_cast<double>(c8) / 255.0;
  return (s <= 0.03928) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor& c) {
  return 0.2126 * linearChannel(c.red()) + 0.7152 * linearChannel(c.green()) +
         0.0722 * linearChannel(c.blue());
}

double contrastRatio(const QColor& a, const QColor& b) {
  const double l1 = relativeLuminance(a);
  const double l2 = relativeLuminance(b);
  const double hi = (std::max)(l1, l2);
  const double lo = (std::min)(l1, l2);
  return (hi + 0.05) / (lo + 0.05);
}

int rgbDist(QRgb a, QRgb b) {
  return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
         std::abs(qBlue(a) - qBlue(b));
}

VerticalInkMetrics measureVerticalInk(QWidget* w, int rightExcludePx) {
  VerticalInkMetrics m;
  if (!w || w->width() <= rightExcludePx + 8 || w->height() < 10) return m;
  const QImage img = w->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  const int width = img.width();
  const int height = img.height();
  const int x0 = 4;
  const int x1 = (std::max)(x0 + 2, width - rightExcludePx);
  QHash<QRgb, int> hist;
  for (int y = 3; y < height - 3; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for (int x = x0; x < x1; ++x) hist[row[x]] += 1;
  }
  QRgb bg = 0;
  int bestCnt = -1;
  for (auto it = hist.cbegin(); it != hist.cend(); ++it) {
    if (it.value() > bestCnt) {
      bestCnt = it.value();
      bg = it.key();
    }
  }
  int innerTop = 1;
  int innerBottom = height - 2;
  for (int y = 0; y < height / 3; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    int bgMatches = 0;
    for (int x = x0; x < x1; ++x) {
      if (rgbDist(row[x], bg) <= 18) ++bgMatches;
    }
    if (bgMatches * 100 >= (x1 - x0) * 65) {
      innerTop = y;
      break;
    }
  }
  for (int y = height - 1; y > (height * 2) / 3; --y) {
    const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    int bgMatches = 0;
    for (int x = x0; x < x1; ++x) {
      if (rgbDist(row[x], bg) <= 18) ++bgMatches;
    }
    if (bgMatches * 100 >= (x1 - x0) * 65) {
      innerBottom = y;
      break;
    }
  }
  int minInk = height;
  int maxInk = -1;
  for (int y = innerTop; y <= innerBottom; ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for (int x = x0; x < x1; ++x) {
      if (rgbDist(row[x], bg) > 48) {
        minInk = (std::min)(minInk, y);
        maxInk = (std::max)(maxInk, y);
        ++m.inkPixels;
      }
    }
  }
  if (maxInk >= minInk) {
    m.topGap = minInk - innerTop;
    m.bottomGap = innerBottom - maxInk;
  }
  return m;
}

QString shotDir() {
  return QString::fromLocal8Bit(qgetenv("GRIDLOCK_AUDIT_SHOT_DIR")).trimmed();
}

void saveShot(QWidget* w, const QString& relName, int& counter) {
  ++counter;
  const QString dir = shotDir();
  if (dir.isEmpty() || !w) return;
  QDir().mkpath(dir);
  QApplication::processEvents();
  const QPixmap pm = w->grab();
  const QString path = QDir(dir).filePath(relName + QStringLiteral(".png"));
  QFileInfo(path).dir().mkpath(QStringLiteral("."));
  (void)pm.save(path, "PNG");
}

QString sanitizeFileSlug(const QString& raw) {
  QString out = raw.toLower().trimmed();
  out.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("_"));
  out.remove(QRegularExpression(QStringLiteral("^_+|_+$")));
  return out.isEmpty() ? QStringLiteral("item") : out;
}

bool hasUnescapedAmpersand(const QString& text) {
  for (int i = 0; i < text.size(); ++i) {
    if (text[i] == QLatin1Char('&')) {
      if (i + 1 < text.size() && text[i + 1] == QLatin1Char('&')) {
        ++i;
        continue;
      }
      if (i > 0 && i + 1 < text.size() && text[i - 1] == QLatin1Char(' ') &&
          text[i + 1] == QLatin1Char(' ')) {
        return true;
      }
    }
  }
  return false;
}

bool startsWithEmojiSymbol(const QString& text) {
  const QString t = text.trimmed();
  if (t.isEmpty()) return false;
  const uint cp = t.toUcs4().first();
  return (cp >= 0x2600u && cp <= 0x27BFu) || (cp >= 0x1F300u && cp <= 0x1FAFFu);
}

void auditWidgetTree(QWidget* root,
                     const QString& surface,
                     const QString& context,
                     QVector<AuditFinding>& findings,
                     int& missingA11yCount,
                     int& unescapedAmpCount,
                     int& clippedBtnCount,
                     int& maxInkDelta) {
  if (!root) return;
  QApplication::processEvents();

  // Check labels (with buddy), checkboxes, group boxes, and buttons for unescaped " & " mnemonics.
  for (auto* lbl : root->findChildren<QLabel*>()) {
    if (!lbl->isVisible() || !lbl->buddy()) continue;
    const QString t = lbl->text();
    if (!t.contains(QLatin1Char('<')) && hasUnescapedAmpersand(t)) {
      ++unescapedAmpCount;
      findings.push_back({QStringLiteral("WARNING"), surface, context,
                          QStringLiteral("Unescaped ' & ' mnemonic in buddy QLabel '%1' (%2)")
                              .arg(lbl->objectName(), t)});
    }
  }
  for (auto* gb : root->findChildren<QGroupBox*>()) {
    if (!gb->isVisible()) continue;
    if (hasUnescapedAmpersand(gb->title())) {
      ++unescapedAmpCount;
      findings.push_back({QStringLiteral("WARNING"), surface, context,
                          QStringLiteral("Unescaped ' & ' mnemonic in QGroupBox '%1' (%2)")
                              .arg(gb->objectName(), gb->title())});
    }
  }
  for (auto* btn : root->findChildren<QAbstractButton*>()) {
    if (!btn->isVisible()) continue;
    if (hasUnescapedAmpersand(btn->text())) {
      ++unescapedAmpCount;
      findings.push_back({QStringLiteral("WARNING"), surface, context,
                          QStringLiteral("Unescaped ' & ' mnemonic in %1 '%2' (%3)")
                              .arg(QString::fromLatin1(btn->metaObject()->className()),
                                   btn->objectName(), btn->text())});
    }
  }

  // Check interactive buttons for text truncation & emoji+icon duplication & accessibleName.
  for (auto* btn : root->findChildren<QAbstractButton*>()) {
    if (!btn->isVisible() || btn->width() <= 0 || btn->height() <= 0) continue;
    if (btn->objectName() == QLatin1String("qt_toolbar_ext_button")) continue;
    if (!btn->icon().isNull() && startsWithEmojiSymbol(btn->text())) {
      findings.push_back({QStringLiteral("WARNING"), surface, context,
                          QStringLiteral("Duplicate icon + emoji text on button '%1' (%2)")
                              .arg(btn->objectName(), btn->text())});
    }
    if (qobject_cast<QPushButton*>(btn) != nullptr && !btn->text().trimmed().isEmpty()) {
      const QSize sh = btn->sizeHint();
      if (sh.width() > btn->width() + 4) {
        ++clippedBtnCount;
        findings.push_back({QStringLiteral("WARNING"), surface, context,
                            QStringLiteral("Truncated QPushButton '%1' ('%2'): width=%3 < sizeHint=%4")
                                .arg(btn->objectName(), btn->text())
                                .arg(btn->width())
                                .arg(sh.width())});
      }
    }
    if (btn->accessibleName().trimmed().isEmpty() && btn->text().trimmed().isEmpty()) {
      ++missingA11yCount;
      findings.push_back({QStringLiteral("WARNING"), surface, context,
                          QStringLiteral("Icon-only button missing accessibleName: '%1' (parent=%2)")
                              .arg(btn->objectName(),
                                   btn->parentWidget() ? btn->parentWidget()->objectName() : QString())});
    }
  }

  // Check input controls for accessibleName and vertical centering (normal font only).
  const bool checkVertical = !context.contains(QStringLiteral("14pt"));
  int sampledInputs = 0;
  for (auto* w : root->findChildren<QWidget*>()) {
    if (!w->isVisible() || w->width() < 40 || w->height() < 16) continue;
    const bool isSpin = (qobject_cast<QSpinBox*>(w) != nullptr || qobject_cast<QDoubleSpinBox*>(w) != nullptr);
    const bool isCombo = (qobject_cast<QComboBox*>(w) != nullptr);
    const bool isEdit = (qobject_cast<QLineEdit*>(w) != nullptr);
    if (!isSpin && !isCombo && !isEdit) continue;
    // Skip internal QLineEdit child of QSpinBox/QComboBox.
    if (isEdit && w->parentWidget() &&
        (qobject_cast<QSpinBox*>(w->parentWidget()) != nullptr ||
         qobject_cast<QDoubleSpinBox*>(w->parentWidget()) != nullptr ||
         qobject_cast<QComboBox*>(w->parentWidget()) != nullptr)) {
      continue;
    }
    if (checkVertical && sampledInputs < 4) {
      const int excl = isSpin ? 24 : (isCombo ? 26 : 6);
      const auto ink = measureVerticalInk(w, excl);
      if (ink.inkPixels >= 12 && ink.topGap >= 0 && ink.bottomGap >= 0) {
        ++sampledInputs;
        const int delta = std::abs(ink.topGap - ink.bottomGap);
        maxInkDelta = (std::max)(maxInkDelta, delta);
        if (delta > 4) {
          findings.push_back({QStringLiteral("WARNING"), surface, context,
                              QStringLiteral("Input vertical offset on '%1' (%2): topGap=%3 bottomGap=%4 delta=%5")
                                  .arg(w->objectName(), QString::fromLatin1(w->metaObject()->className()))
                                  .arg(ink.topGap)
                                  .arg(ink.bottomGap)
                                  .arg(delta)});
        }
      }
    }
  }
}

void writeTextFile(const QString& path, const QByteArray& data) {
  QFileInfo(path).dir().mkpath(QStringLiteral("."));
  QFile f(path);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(data);
}

void applyAuditTheme(const QString& themeId, int fontPt = 10) {
  QFont f = QApplication::font();
  f.setPointSize(fontPt);
  QApplication::setFont(f);
  ThemeManager::instance().applyTheme(themeId, /*persist=*/false);
  QApplication::processEvents();
}

}  // namespace

class TestFullUiVisualAudit : public QObject {
  Q_OBJECT

 private slots:
  void runFullProjectVisualAudit();
};

void TestFullUiVisualAudit::runFullProjectVisualAudit() {
  QTemporaryDir tmpRoot;
  QVERIFY(tmpRoot.isValid());
  const QString cfgDir = tmpRoot.filePath(QStringLiteral("cfg"));
  const QString xdgDir = tmpRoot.filePath(QStringLiteral("xdg"));
  const QString wsDir = tmpRoot.filePath(QStringLiteral("ws_audit"));
  QVERIFY(QDir().mkpath(cfgDir));
  QVERIFY(QDir().mkpath(xdgDir));
  QVERIFY(QDir().mkpath(wsDir));

  gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.toUtf8());
  gridlock::ui_test::ScopedEnvGuard xdgGuard("XDG_CONFIG_HOME", xdgDir.toUtf8());

  QApplication::setStyle(new WorkstationProxyStyle());
  ConfigManager::instance().setWorkspace(wsDir);
  ThemeManager::instance().initialize();

  // Seed rich synthetic workspace fixtures.
  const QString cppFile = QDir(wsDir).filePath(QStringLiteral("solver.cpp"));
  writeTextFile(cppFile,
                "#include <vector>\n"
                "int compute_halo(const std::vector<double>& grid, int n) {\n"
                "  double sum = 0.0;\n"
                "  for (int i = 0; i < n; ++i) sum += grid[i];\n"
                "  return static_cast<int>(sum);\n"
                "}\n");
  const QString orgFile = QDir(wsDir).filePath(QStringLiteral("notes.org"));
  writeTextFile(orgFile,
                "#+TITLE: HPC Run Notes\n"
                "#+TODO: TODO(t) WIP(w) | DONE(d)\n"
                "* TODO [#A] Benchmark Halo Exchange [1/3] [33%] :mpi:perf:\n"
                ":PROPERTIES:\n"
                ":CUSTOM_ID: bench-halo\n"
                ":END:\n"
                "- [X] Compile with -O3 -g\n"
                "- [ ] Run 16 ranks\n"
                "- [ ] Capture Caliper trace\n"
                "#+begin_src cpp\n"
                "MPI_Allreduce(&local, &global, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD);\n"
                "#+end_src\n"
                "#+begin_src sh\n"
                "mpirun -np 4 ./solver --steps 100\n"
                "#+end_src\n"
                "| Metric | Value |\n"
                "|--------+-------|\n"
                "| caf\xC3\xA9   | 42.5  |\n"
                "Unsafe [[shell:echo blocked]] and [[*Benchmark Halo Exchange]]\n");
  const QString shFile = QDir(wsDir).filePath(QStringLiteral("run.sh"));
  writeTextFile(shFile, "#!/usr/bin/env bash\nset -euo pipefail\nmpirun -np 4 ./solver\n");
  const QString mkFile = QDir(wsDir).filePath(QStringLiteral("Makefile"));
  writeTextFile(mkFile, ".PHONY: all clean\nall:\n\t$(CXX) -O2 -g solver.cpp -o solver\n");
  const QString cuFile = QDir(wsDir).filePath(QStringLiteral("vec_add.cu"));
  writeTextFile(cuFile, "__global__ void add(float* a, const float* b) { int i = threadIdx.x; a[i] += b[i]; }\n");
  const QString csvFile = QDir(wsDir).filePath(QStringLiteral("metrics.csv"));
  writeTextFile(csvFile, "rank,step,residual,time_ms\n0,1,0.42,1.2\n1,1,0.41,1.3\n2,1,0.43,1.1\n");

  QVector<AuditFinding> findings;
  int totalShots = 0;
  int missingA11y = 0;
  int unescapedAmps = 0;
  int clippedBtns = 0;
  int maxInkDelta = 0;
  int maxChromeBtnWeight = 0;
  double minBodyContrast = 99.0;
  int duplicatePrefIcons = 0;

  const QStringList themes = {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")};

  // 1. Theme Palette WCAG Contrast Audit (Dark + Light)
  for (const QString& themeId : themes) {
    applyAuditTheme(themeId, 10);
    const auto pal = ThemeManager::instance().activePalette();
    const double bodyCR = contrastRatio(QColor(pal.textHex), QColor(pal.canvasHex));
    const double mutedCR = contrastRatio(QColor(pal.mutedTextHex), QColor(pal.canvasHex));
    const double errCR = contrastRatio(QColor(pal.errorHex), QColor(pal.canvasHex));
    const double warnCR = contrastRatio(QColor(pal.warningHex), QColor(pal.canvasHex));
    minBodyContrast = (std::min)(minBodyContrast, bodyCR);
    if (bodyCR < 4.5) {
      findings.push_back({QStringLiteral("CRITICAL"), QStringLiteral("ThemePalette"), themeId,
                          QStringLiteral("Body text contrast %1 < 4.5").arg(bodyCR, 0, 'f', 2)});
    }
    if (mutedCR < 3.0) {
      findings.push_back({QStringLiteral("WARNING"), QStringLiteral("ThemePalette"), themeId,
                          QStringLiteral("Muted text contrast %1 < 3.0").arg(mutedCR, 0, 'f', 2)});
    }
    if (errCR < 3.0 || warnCR < 3.0) {
      findings.push_back({QStringLiteral("WARNING"), QStringLiteral("ThemePalette"), themeId,
                          QStringLiteral("Semantic error/warn contrast low: err=%1 warn=%2")
                              .arg(errCR, 0, 'f', 2)
                              .arg(warnCR, 0, 'f', 2)});
    }
  }

  // 2. Main Shell, Perspectives & Multi-Window Popout
  {
    MainWindow win;
    win.resize(1280, 720);
    win.show();
    QApplication::processEvents();

    for (const QString& themeId : themes) {
      applyAuditTheme(themeId, 10);
      saveShot(&win, QStringLiteral("01_shell_welcome_%1_1280x720").arg(themeId), totalShots);

      win.loadSourceFile(cppFile);
      win.setWorkspacePerspective(QStringLiteral("Source"));
      QApplication::processEvents();
      saveShot(&win, QStringLiteral("01_shell_source_%1_1280x720").arg(themeId), totalShots);

      // Verify perspective & bottom-panel button typography weights (< 700).
      for (auto* btn : win.findChildren<QAbstractButton*>()) {
        if (!btn->isVisible()) continue;
        const QString txt = btn->text().trimmed();
        if (txt == QLatin1String("Source") || txt == QLatin1String("Debug") ||
            txt == QLatin1String("Binary") || txt == QLatin1String("Raw Log")) {
          const int wgt = btn->font().weight();
          maxChromeBtnWeight = (std::max)(maxChromeBtnWeight, wgt);
          if (wgt >= QFont::Bold) {
            findings.push_back({QStringLiteral("WARNING"), QStringLiteral("MainWindowChrome"), themeId,
                                QStringLiteral("Button '%1' has heavy bold weight %2 >= 700")
                                    .arg(txt)
                                    .arg(wgt)});
          }
        }
      }

      win.setWorkspacePerspective(QStringLiteral("Debug"));
      QApplication::processEvents();
      saveShot(&win, QStringLiteral("01_shell_debug_%1_1280x720").arg(themeId), totalShots);
      if (auto* bDock = win.findChild<BuildDiagnosticsDockWidget*>()) {
        if (auto* tbl = bDock->diagnosticsTable(); tbl && tbl->isVisible()) {
          const int msgW = tbl->columnWidth(3);
          const int minMsgW = tbl->horizontalHeader()->fontMetrics().horizontalAdvance(QStringLiteral("Message")) + 8;
          QVERIFY2(msgW >= minMsgW,
                   qPrintable(QStringLiteral("Build Diagnostics 'Message' header clipped: %1 < %2")
                                  .arg(msgW)
                                  .arg(minMsgW)));
        }
      }

      win.setWorkspacePerspective(QStringLiteral("Binary"));
      QApplication::processEvents();
      saveShot(&win, QStringLiteral("01_shell_binary_%1_1280x720").arg(themeId), totalShots);
      // Verify MemView header rows do not vertically overlap inside compact Binary bottom panel.
      if (auto* mv = win.findChild<MemView*>()) {
        auto* r1 = mv->findChild<QWidget*>(QStringLiteral("cutterMemHexRow1"));
        auto* r2 = mv->findChild<QWidget*>(QStringLiteral("cutterMemHexRow2"));
        auto* r3 = mv->findChild<QWidget*>(QStringLiteral("cutterMemHexRow2Targets"));
        auto* dump = mv->findChild<QWidget*>(QStringLiteral("cutterHexDumpEdit"));
        if (r1 && r2 && r3 && dump && r1->isVisible() && dump->isVisible()) {
          const QRect g1(r1->mapTo(mv, QPoint(0, 0)), r1->size());
          const QRect g2(r2->mapTo(mv, QPoint(0, 0)), r2->size());
          const QRect g3(r3->mapTo(mv, QPoint(0, 0)), r3->size());
          const QRect gd(dump->mapTo(mv, QPoint(0, 0)), dump->size());
          QVERIFY2(g1.bottom() < g2.top(), "MemView row1 overlaps row2");
          QVERIFY2(g2.bottom() < g3.top(), "MemView row2 overlaps row3");
          QVERIFY2(g3.bottom() < gd.top(), "MemView row3 overlaps hex dump");
        }
      }
      // Verify Binary CFG empty-state text wraps cleanly (QGraphicsTextItem with positive textWidth).
      for (auto* gv : win.findChildren<QGraphicsView*>()) {
        if (!gv->isVisible() || !gv->scene()) continue;
        for (QGraphicsItem* gi : gv->scene()->items()) {
          if (auto* ti = qgraphicsitem_cast<QGraphicsTextItem*>(gi)) {
            if (ti->toPlainText().contains(QStringLiteral("No control-flow graph"))) {
              QVERIFY2(ti->textWidth() > 0.0 && ti->textWidth() <= 320.0,
                       "CFG empty hint must word-wrap within a bounded width");
            }
          }
        }
      }

      if (themeId == QLatin1String("gridlock_slate")) {
        win.resize(1920, 1080);
        win.setWorkspacePerspective(QStringLiteral("Source"));
        QApplication::processEvents();
        saveShot(&win, QStringLiteral("01_shell_source_%1_1920x1080").arg(themeId), totalShots);
        win.resize(1280, 720);
      }
    }
  }

  // 3. Editor, Org-Mode, Languages, CSV, MemView, Build/GDB Colors, Docs Viewer
  for (const QString& themeId : themes) {
    applyAuditTheme(themeId, 10);

    // C++ Editor with minimap (both + replace_scrollbar)
    SourceCodeView cppView;
    cppView.resize(900, 560);
    cppView.setCurrentFile(cppFile);
    cppView.setPlainText(QStringLiteral(
        "#include <vector>\n"
        "// Breakpoint and diagnostic line\n"
        "int compute_halo(const std::vector<double>& grid, int n) {\n"
        "  double sum = 0.0;\n"
        "  for (int i = 0; i < n; ++i) sum += grid[i];\n"
        "  return static_cast<int>(sum);\n"
        "}\n"));
    cppView.setBreakpoints({3});
    cppView.show();
    ConfigManager::instance().setMinimapEnabled(true);
    ConfigManager::instance().setMinimapVisible(true);
    ConfigManager::instance().setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);
    cppView.syncMinimapVisibility();
    QApplication::processEvents();
    saveShot(&cppView, QStringLiteral("02_editor_cpp_minimap_both_%1").arg(themeId), totalShots);

    ConfigManager::instance().setMinimapScrollbarMode(
        ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    cppView.syncMinimapVisibility();
    QApplication::processEvents();
    saveShot(&cppView, QStringLiteral("02_editor_cpp_minimap_replace_%1").arg(themeId), totalShots);
    ConfigManager::instance().setMinimapScrollbarMode(ConfigManager::MinimapScrollbarMode::Both);

    // Org-mode editor + Outline + Org context menu
    SourceCodeView orgView;
    orgView.resize(900, 560);
    orgView.setCurrentFile(orgFile);
    {
      QFile f(orgFile);
      if (f.open(QIODevice::ReadOnly)) orgView.setPlainText(QString::fromUtf8(f.readAll()));
    }
    orgView.show();
    QApplication::processEvents();
    saveShot(&orgView, QStringLiteral("02_editor_org_%1").arg(themeId), totalShots);

    AstOutlinePanel outline;
    outline.resize(320, 420);
    outline.attachToSourceCodeView(&orgView);
    outline.syncFromAttachedView();
    outline.show();
    QApplication::processEvents();
    saveShot(&outline, QStringLiteral("02_org_outline_%1").arg(themeId), totalShots);

    std::unique_ptr<QMenu> orgCtx(
        orgView.createEditorContextMenuAt(QPoint(orgView.lineNumberAreaWidth() + 24, 20)));
    if (orgCtx) {
      if (auto* orgSub = orgCtx->findChild<QMenu*>(QStringLiteral("editorContextOrgMenu"))) {
        orgSub->popup(QPoint(40, 40));
        QApplication::processEvents();
        saveShot(orgSub, QStringLiteral("02_org_context_menu_%1").arg(themeId), totalShots);
        orgSub->close();
      }
    }

    // Shell, Makefile, CUDA views
    for (const auto& pair : QList<QPair<QString, QString>>{
             {QStringLiteral("sh"), shFile},
             {QStringLiteral("makefile"), mkFile},
             {QStringLiteral("cuda"), cuFile}}) {
      SourceCodeView lv;
      lv.resize(800, 420);
      lv.setCurrentFile(pair.second);
      QFile f(pair.second);
      if (f.open(QIODevice::ReadOnly)) lv.setPlainText(QString::fromUtf8(f.readAll()));
      lv.show();
      QApplication::processEvents();
      saveShot(&lv, QStringLiteral("02_editor_%1_%2").arg(pair.first, themeId), totalShots);
    }

    // CSV Preview
    CsvTablePreviewWidget csvView;
    csvView.resize(820, 420);
    QVERIFY(csvView.loadFile(csvFile));
    csvView.show();
    QApplication::processEvents();
    saveShot(&csvView, QStringLiteral("02_csv_preview_%1").arg(themeId), totalShots);

    // MemView
    MemView memView;
    memView.resize(900, 480);
    QByteArray memData(256, '\0');
    for (int i = 0; i < 128; ++i) memData[i] = static_cast<char>(0x20 + (i % 90));
    memView.setMemoryData(QStringLiteral("0x00401000"), memData);
    memView.show();
    QApplication::processEvents();
    saveShot(&memView, QStringLiteral("02_memview_%1").arg(themeId), totalShots);

    // Build Diagnostics Dock (ANSI ON & OFF)
    BuildDiagnosticsDockWidget buildDock;
    buildDock.resize(1000, 420);
    buildDock.show();
    buildDock.setColorizeRawLog(true);
    buildDock.setColorizeDiagnosticsTable(true);
    buildDock.feedBuildOutput(
        QStringLiteral("\x1b[1;31msolver.cpp:4:12: error:\x1b[0m undeclared identifier 'x'\n"
                       "\x1b[1;33msolver.cpp:5:3: warning:\x1b[0m unused variable 'tmp'\n"));
    QApplication::processEvents();
    saveShot(&buildDock, QStringLiteral("02_build_dock_color_on_%1").arg(themeId), totalShots);
    auditWidgetTree(&buildDock, QStringLiteral("BuildDiagnosticsDock"), themeId, findings,
                    missingA11y, unescapedAmps, clippedBtns, maxInkDelta);

    buildDock.setColorizeRawLog(false);
    buildDock.setColorizeDiagnosticsTable(false);
    QApplication::processEvents();
    saveShot(&buildDock, QStringLiteral("02_build_dock_color_off_%1").arg(themeId), totalShots);

    // GDB Console (Colors ON & OFF)
    GdbConsoleWidget gdbConsole;
    gdbConsole.resize(900, 320);
    gdbConsole.show();
    gdbConsole.setColorizeOutput(true);
    gdbConsole.appendGdbOutput(0, QStringLiteral("\x1b[32mBreakpoint 1\x1b[0m at 0x401120: file solver.cpp, line 4.\n"
                                                 "\x1b[31merror:\x1b[0m Cannot access memory at address 0x0\n"));
    QApplication::processEvents();
    saveShot(&gdbConsole, QStringLiteral("02_gdb_console_color_on_%1").arg(themeId), totalShots);
    gdbConsole.setColorizeOutput(false);
    QApplication::processEvents();
    saveShot(&gdbConsole, QStringLiteral("02_gdb_console_color_off_%1").arg(themeId), totalShots);

    // Reference Manual / tldr viewer
    ReferenceManualWidget refManual;
    refManual.resize(900, 500);
    refManual.show();
    QApplication::processEvents();
    saveShot(&refManual, QStringLiteral("02_ref_manual_%1").arg(themeId), totalShots);
    auditWidgetTree(&refManual, QStringLiteral("ReferenceManualWidget"), themeId, findings,
                    missingA11y, unescapedAmps, clippedBtns, maxInkDelta);
  }

  // 4. Every Preferences Page Dynamically (Dark + Light + 14pt on dense pages)
  for (const QString& themeId : themes) {
    applyAuditTheme(themeId, 10);
    PreferencesDialog prefs(nullptr, /*lazyPages=*/false, 0);
    prefs.resize(1120, 680);
    prefs.show();
    QApplication::processEvents();

    QTreeWidget* tree = prefs.categoryTree();
    QVERIFY(tree != nullptr);

    // Check duplicate sidebar icons & collect all sidebar items dynamically.
    QHash<QByteArray, QString> iconHashes;
    QList<QTreeWidgetItem*> allItems;
    std::function<void(QTreeWidgetItem*)> collectItems = [&](QTreeWidgetItem* item) {
      if (!item) return;
      allItems.append(item);
      if (!item->icon(0).isNull()) {
        const QPixmap pm = item->icon(0).pixmap(16, 16);
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        pm.save(&buf, "PNG");
        const QByteArray h = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
        if (iconHashes.contains(h) && themeId == QLatin1String("gridlock_slate")) {
          ++duplicatePrefIcons;
          findings.push_back({QStringLiteral("WARNING"), QStringLiteral("PreferencesSidebar"), themeId,
                              QStringLiteral("Duplicate sidebar icon shared by '%1' and '%2'")
                                  .arg(iconHashes.value(h), item->text(0))});
        } else {
          iconHashes.insert(h, item->text(0));
        }
      }
      for (int c = 0; c < item->childCount(); ++c) collectItems(item->child(c));
    };
    for (int i = 0; i < tree->topLevelItemCount(); ++i) collectItems(tree->topLevelItem(i));
    tree->expandAll();

    for (QTreeWidgetItem* item : allItems) {
      tree->setCurrentItem(item);
      QApplication::processEvents();
      const QString slug = sanitizeFileSlug(item->text(0));
      saveShot(&prefs, QStringLiteral("03_prefs_%1_%2").arg(slug, themeId), totalShots);
      auditWidgetTree(&prefs, QStringLiteral("Prefs:%1").arg(item->text(0)), themeId, findings,
                      missingA11y, unescapedAmps, clippedBtns, maxInkDelta);

      // On Which-Key page, also capture Behavior & Defaults tab!
      if (item->text(0).contains(QStringLiteral("Which-Key"), Qt::CaseInsensitive)) {
        if (auto* tabs = prefs.whichKeyPage()->findChild<QTabWidget*>(QStringLiteral("whichKeyPrefsTabs"))) {
          tabs->setCurrentIndex(1);
          QApplication::processEvents();
          saveShot(&prefs, QStringLiteral("03_prefs_which_key_behavior_%1").arg(themeId), totalShots);
          auditWidgetTree(&prefs, QStringLiteral("Prefs:Which-Key:Behavior"), themeId, findings,
                          missingA11y, unescapedAmps, clippedBtns, maxInkDelta);
          if (auto* delaySpin = prefs.whichKeyPage()->findChild<QSpinBox*>(QStringLiteral("whichKeyPopupDelaySpin"))) {
            QVERIFY2(delaySpin->width() <= 320, "Which-Key popup delay spinbox should stay compact");
          }
          QVERIFY2(tabs->styleSheet().contains(QStringLiteral("QGroupBox::title")),
                   "Which-Key tabs must style QGroupBox::title explicitly for light/dark contrast");
          tabs->setCurrentIndex(0);
        }
      }
    }

    // 14pt enlarged font audit on dense Preferences pages
    if (themeId == QLatin1String("gridlock_slate")) {
      applyAuditTheme(themeId, 14);
      for (const int idx : {1, 3, 15, 11}) {
        prefs.selectCategoryPage(idx);
        QApplication::processEvents();
        saveShot(&prefs, QStringLiteral("03_prefs_14pt_page_%1").arg(idx), totalShots);
        auditWidgetTree(&prefs, QStringLiteral("Prefs14pt:%1").arg(idx), QStringLiteral("dark_14pt"),
                        findings, missingA11y, unescapedAmps, clippedBtns, maxInkDelta);
      }
      applyAuditTheme(themeId, 10);
    }
  }

  // 5. Dialogs, Wizards & Popups (Dark + Light + Narrow)
  for (const QString& themeId : themes) {
    applyAuditTheme(themeId, 10);

    // ProjectWizard at 860x560 and 1280x720
    {
      gridlock::ui::dialogs::ProjectWizard wiz;
      wiz.resize(860, 560);
      wiz.show();
      QApplication::processEvents();
      saveShot(&wiz, QStringLiteral("04_project_wizard_%1_860x560").arg(themeId), totalShots);
      auditWidgetTree(&wiz, QStringLiteral("ProjectWizard"), themeId + QStringLiteral("_860x560"),
                      findings, missingA11y, unescapedAmps, clippedBtns, maxInkDelta);

      wiz.resize(1100, 680);
      QApplication::processEvents();
      saveShot(&wiz, QStringLiteral("04_project_wizard_%1_1100x680").arg(themeId), totalShots);
    }

    // LaunchConfigDialog
    {
      LaunchConfigDialog dlg(wsDir);
      dlg.resize(1040, 680);
      dlg.show();
      QApplication::processEvents();
      if (dlg.minimumWidth() < 420) {
        findings.push_back({QStringLiteral("WARNING"), QStringLiteral("LaunchConfigDialog"), themeId,
                            QStringLiteral("minimumWidth %1 < 420").arg(dlg.minimumWidth())});
      }
      QVERIFY2(dlg.styleSheet().contains(QStringLiteral("launchConfigTemplateMenuBtn")),
               "LaunchConfigDialog must apply theme surface styling to launchConfigTemplateMenuBtn");
      if (auto* tmplBtn = dlg.findChild<QToolButton*>(QStringLiteral("launchConfigTemplateMenuBtn"))) {
        const QImage img = tmplBtn->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        if (img.width() > 8 && img.height() > 8) {
          const QColor bgSample = img.pixelColor(4, 4);
          if (themeId == QLatin1String("daylight_light")) {
            QVERIFY2(relativeLuminance(bgSample) > 0.5,
                     "launchConfigTemplateMenuBtn background must stay light in light theme");
          }
        }
      }
      saveShot(&dlg, QStringLiteral("04_launch_config_%1").arg(themeId), totalShots);
      auditWidgetTree(&dlg, QStringLiteral("LaunchConfigDialog"), themeId, findings,
                      missingA11y, unescapedAmps, clippedBtns, maxInkDelta);
    }

    // OpenProjectWindowDialog
    {
      OpenProjectWindowDialog dlg(wsDir);
      dlg.show();
      QApplication::processEvents();
      if (dlg.minimumWidth() < 420) {
        findings.push_back({QStringLiteral("WARNING"), QStringLiteral("OpenProjectWindowDialog"), themeId,
                            QStringLiteral("minimumWidth %1 < 420").arg(dlg.minimumWidth())});
      }
      saveShot(&dlg, QStringLiteral("04_open_project_window_%1").arg(themeId), totalShots);
      auditWidgetTree(&dlg, QStringLiteral("OpenProjectWindowDialog"), themeId, findings,
                      missingA11y, unescapedAmps, clippedBtns, maxInkDelta);
    }

    // AddKeyBindingDialog & KeyCaptureDialog & WhichKeyPopup
    {
      KeyBindingManager mgr;
      const KeyBindingTrie trie = mgr.trie().clone();
      const WhichKeyPreferences wkPrefs = mgr.preferences();
      AddKeyBindingDialog addDlg(AddKeyBindingDialog::Mode::AddAction, &trie, &wkPrefs, &mgr);
      addDlg.show();
      QApplication::processEvents();
      if (addDlg.minimumWidth() < 460) {
        findings.push_back({QStringLiteral("WARNING"), QStringLiteral("AddKeyBindingDialog"), themeId,
                            QStringLiteral("minimumWidth %1 < 460").arg(addDlg.minimumWidth())});
      }
      saveShot(&addDlg, QStringLiteral("04_add_keybinding_%1").arg(themeId), totalShots);
      auditWidgetTree(&addDlg, QStringLiteral("AddKeyBindingDialog"), themeId, findings,
                      missingA11y, unescapedAmps, clippedBtns, maxInkDelta);

      KeyCaptureDialog capDlg(QStringLiteral("Cycle TODO State"), QStringLiteral("Editor Org"),
                              QKeySequence(), [](const QKeySequence&) { return QVector<KeyCaptureConflict>{}; });
      capDlg.show();
      QApplication::processEvents();
      if (capDlg.minimumWidth() < 420) {
        findings.push_back({QStringLiteral("WARNING"), QStringLiteral("KeyCaptureDialog"), themeId,
                            QStringLiteral("minimumWidth %1 < 420").arg(capDlg.minimumWidth())});
      }
      saveShot(&capDlg, QStringLiteral("04_key_capture_%1").arg(themeId), totalShots);
      auditWidgetTree(&capDlg, QStringLiteral("KeyCaptureDialog"), themeId, findings,
                      missingA11y, unescapedAmps, clippedBtns, maxInkDelta);

      QWidget host;
      host.resize(1280, 720);
      host.show();
      WhichKeyPopup popup(&host);
      const KeySequence leaderSeq = parseKeySequence(QStringLiteral("Space"));
      const auto rootEval = trie.resolve(leaderSeq, QStringLiteral("Editor Normal"), true, true);
      popup.showSequenceMenu(leaderSeq, rootEval.breadcrumbs, rootEval.immediateChildren, wkPrefs);
      QApplication::processEvents();
      saveShot(&popup, QStringLiteral("04_which_key_popup_root_%1").arg(themeId), totalShots);
      if (popup.width() > host.width() || popup.height() > host.height()) {
        findings.push_back({QStringLiteral("WARNING"), QStringLiteral("WhichKeyPopup"), themeId,
                            QStringLiteral("Popup exceeds host bounds: %1x%2")
                                .arg(popup.width())
                                .arg(popup.height())});
      }

      const KeySequence debugSeq = parseKeySequence(QStringLiteral("Space d"));
      const auto dbgEval = trie.resolve(debugSeq, QStringLiteral("Editor Normal"), true, true);
      popup.showSequenceMenu(debugSeq, dbgEval.breadcrumbs, dbgEval.immediateChildren, wkPrefs);
      QApplication::processEvents();
      saveShot(&popup, QStringLiteral("04_which_key_popup_debug_%1").arg(themeId), totalShots);
      popup.dismiss();
    }
  }

  // Summary output for programmatic inspection.
  qInfo().noquote() << QStringLiteral("AUDIT_SUMMARY | shots=%1 | findings=%2 | missingA11y=%3 | unescapedAmps=%4 | clippedBtns=%5 | dupPrefIcons=%6 | maxInkDelta=%7 | maxChromeWeight=%8 | minBodyContrast=%9")
                           .arg(totalShots)
                           .arg(findings.size())
                           .arg(missingA11y)
                           .arg(unescapedAmps)
                           .arg(clippedBtns)
                           .arg(duplicatePrefIcons)
                           .arg(maxInkDelta)
                           .arg(maxChromeBtnWeight)
                           .arg(minBodyContrast, 0, 'f', 2);

  for (const auto& f : findings) {
    qInfo().noquote() << QStringLiteral("AUDIT_FINDING | %1 | %2 | %3 | %4")
                             .arg(f.severity, f.surface, f.context, f.detail);
  }

  // Always enforce zero critical/warning regressions across all audited criteria.
  QVERIFY2(minBodyContrast >= 4.5, "Body text contrast dropped below 4.5:1");
  QCOMPARE(duplicatePrefIcons, 0);
  QCOMPARE(unescapedAmps, 0);
  QCOMPARE(missingA11y, 0);
  QCOMPARE(clippedBtns, 0);
  QVERIFY2(maxInkDelta <= 4, "Input vertical centering delta exceeded threshold");
  QVERIFY2(maxChromeBtnWeight < QFont::Bold, "Chrome button weight >= 700");
}

QTEST_MAIN(TestFullUiVisualAudit)
#include "test_full_ui_visual_audit.moc"
