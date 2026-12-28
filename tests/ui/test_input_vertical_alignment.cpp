/**
 * @file test_input_vertical_alignment.cpp
 * @brief Headless UI regression tests verifying vertical text centering inside QSpinBox,
 *        QDoubleSpinBox, QComboBox, and QLineEdit across dark/light themes and font sizes,
 *        escaped literal ampersands on Preferences controls, and zero left-edge label clipping.
 */

#include "ScopedEnvGuard.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/ProjectDialogStyle.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtTest/QtTest>

namespace {

using gridlock::core::ConfigManager;
using gridlock::core::ThemeManager;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::WorkstationProxyStyle;

struct VerticalInkMetrics {
  int widgetHeight = 0;
  int innerTop = 0;
  int innerBottom = 0;
  int minInkY = -1;
  int maxInkY = -1;
  int topGap = -1;
  int bottomGap = -1;
  int inkPixels = 0;
};

int rgbDistance(QRgb a, QRgb b) {
  return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
         std::abs(qBlue(a) - qBlue(b));
}

VerticalInkMetrics measureWidgetTextVerticalInk(QWidget* widget, int rightExcludePx) {
  VerticalInkMetrics m;
  if (!widget || widget->width() <= rightExcludePx + 8 || widget->height() < 10) {
    return m;
  }
  const QImage img = widget->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  const int w = img.width();
  const int h = img.height();
  m.widgetHeight = h;

  const int xStart = 4;
  const int xEnd = std::max(xStart + 2, w - rightExcludePx);

  // Determine dominant interior fill color inside [xStart, xEnd) x [3, h - 3).
  QHash<QRgb, int> hist;
  for (int y = 3; y < h - 3; ++y) {
    const auto* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for (int x = xStart; x < xEnd; ++x) {
      const QRgb px = scan[x] | 0xFF000000u;
      hist[px] = hist.value(px, 0) + 1;
    }
  }
  QRgb bgColor = 0xFF000000u;
  int bestCount = -1;
  for (auto it = hist.constBegin(); it != hist.constEnd(); ++it) {
    if (it.value() > bestCount) {
      bestCount = it.value();
      bgColor = it.key();
    }
  }

  // Locate exact inner top/bottom edges by scanning a blank interior column (rightmost
  // column inside text area that matches bgColor across the middle band).
  int probeX = xEnd - 2;
  for (int x = xEnd - 1; x >= xStart; --x) {
    bool colClean = true;
    for (int y = 3; y < h - 3; ++y) {
      const QRgb px = img.pixel(x, y) | 0xFF000000u;
      if (rgbDistance(px, bgColor) > 25) {
        colClean = false;
        break;
      }
    }
    if (colClean) {
      probeX = x;
      break;
    }
  }

  m.innerTop = 1;
  for (int y = 0; y < h / 2; ++y) {
    if (rgbDistance(img.pixel(probeX, y) | 0xFF000000u, bgColor) <= 20) {
      m.innerTop = y;
      break;
    }
  }
  m.innerBottom = h - 2;
  for (int y = h - 1; y >= h / 2; --y) {
    if (rgbDistance(img.pixel(probeX, y) | 0xFF000000u, bgColor) <= 20) {
      m.innerBottom = y;
      break;
    }
  }

  // Measure glyph ink bounding rows within [innerTop, innerBottom].
  constexpr int kInkThreshold = 48;
  for (int y = m.innerTop; y <= m.innerBottom; ++y) {
    const auto* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for (int x = xStart; x < xEnd; ++x) {
      const QRgb px = scan[x] | 0xFF000000u;
      if (rgbDistance(px, bgColor) >= kInkThreshold) {
        if (m.minInkY < 0) m.minInkY = y;
        m.maxInkY = y;
        ++m.inkPixels;
      }
    }
  }

  if (m.minInkY >= 0 && m.maxInkY >= m.minInkY) {
    m.topGap = m.minInkY - m.innerTop;
    m.bottomGap = m.innerBottom - m.maxInkY;
  }
  return m;
}

void maybeDumpWidgetImage(QWidget* widget, const QString& tag) {
  const QByteArray prefix = qgetenv("GRIDLOCK_725_DUMP_PREFIX");
  if (prefix.isEmpty() || !widget) return;
  const QString path = QString::fromUtf8(prefix) + QLatin1Char('_') + tag + QStringLiteral(".png");
  widget->grab().save(path);
}

QString stripQtMnemonicAmpersands(const QString& text) {
  QString out;
  out.reserve(text.size());
  for (int i = 0; i < text.size(); ++i) {
    if (text.at(i) == QLatin1Char('&')) {
      if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('&')) {
        out.append(QLatin1Char('&'));
        ++i;
      }
      // Single '&' is consumed as a mnemonic prefix by Qt.
    } else {
      out.append(text.at(i));
    }
  }
  return out;
}

bool hasUnescapedSpaceAmpersandSpace(const QString& text) {
  // Matches literal " & " where '&' is neither preceded nor followed by '&'.
  static const QRegularExpression kUnescapedAmpRe(QStringLiteral(R"(\s&\s)"));
  return kUnescapedAmpRe.match(text).hasMatch();
}

}  // namespace

class TestInputVerticalAlignment : public QObject {
  Q_OBJECT

 private slots:
  void testGlobalAndDialogInputsVerticallyCenteredAcrossThemesAndFonts() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard(
        "GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard(
        "XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard(
        "XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard(
        "XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    WorkstationProxyStyle::ensureInstalled();
    auto& tm = ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    const QString settingsPath = ConfigManager::debuggerSettingsPath();
    auto setUiFontPt = [&](int pt) {
      QSettings s(settingsPath, QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/ui_font_size"), pt);
      s.sync();
      ThemeManager::invalidateTypographyCache();
    };
    const auto restore = qScopeGuard([&]() {
      setUiFontPt(10);
      tm.applyTheme(origTheme, false);
    });

    struct CaseSpec {
      QString themeId;
      int fontPt;
      int maxAsymmetryPx;
      QString tag;
    };
    const QList<CaseSpec> cases = {
        {QStringLiteral("gridlock_slate"), 10, 2, QStringLiteral("dark_10pt")},
        {QStringLiteral("daylight_light"), 10, 2, QStringLiteral("light_10pt")},
        {QStringLiteral("gridlock_slate"), 14, 3, QStringLiteral("dark_14pt")},
    };

    QStringList failures;
    for (const CaseSpec& cs : cases) {
      setUiFontPt(cs.fontPt);
      tm.applyTheme(cs.themeId, false);

      // 1. Global ThemeManager form inputs (QSpinBox, QDoubleSpinBox, QComboBox, QLineEdit).
      QWidget host;
      host.setWindowTitle(QStringLiteral("Global Inputs"));
      auto* form = new QFormLayout(&host);
      form->setContentsMargins(16, 16, 16, 16);
      form->setSpacing(10);

      auto* spin = new QSpinBox(&host);
      spin->setRange(0, 999);
      spin->setValue(80);
      spin->setSuffix(QStringLiteral(" chars"));
      spin->setMinimumWidth(180);
      form->addRow(QStringLiteral("SpinBox:"), spin);

      auto* dspin = new QDoubleSpinBox(&host);
      dspin->setRange(0.0, 999.0);
      dspin->setDecimals(2);
      dspin->setValue(80.25);
      dspin->setMinimumWidth(180);
      form->addRow(QStringLiteral("DoubleSpinBox:"), dspin);

      auto* combo = new QComboBox(&host);
      combo->addItems({QStringLiteral("Spaces"), QStringLiteral("Hidden"), QStringLiteral("Gyjpq")});
      combo->setCurrentIndex(0);
      combo->setMinimumWidth(180);
      form->addRow(QStringLiteral("ComboBox:"), combo);

      auto* editCombo = new QComboBox(&host);
      editCombo->setEditable(true);
      editCombo->addItems({QStringLiteral("Gyjpq"), QStringLiteral("Spaces")});
      editCombo->setCurrentText(QStringLiteral("Gyjpq"));
      editCombo->setMinimumWidth(180);
      form->addRow(QStringLiteral("EditableCombo:"), editCombo);

      auto* lineEdit = new QLineEdit(QStringLiteral("Gyjpq 80"), &host);
      lineEdit->setMinimumWidth(180);
      form->addRow(QStringLiteral("LineEdit:"), lineEdit);

      host.resize(420, 260);
      host.show();
      QCoreApplication::processEvents();
      maybeDumpWidgetImage(&host, QStringLiteral("global_inputs_") + cs.tag);

      auto checkInput = [&](const char* label, QWidget* w, int rightExclude, int maxAsym) {
        const VerticalInkMetrics m = measureWidgetTextVerticalInk(w, rightExclude);
        qInfo().noquote() << QStringLiteral("[725 %1] %2: h=%3 inner=[%4..%5] ink=[%6..%7] topGap=%8 bottomGap=%9 diff=%10")
                                 .arg(cs.tag, QLatin1String(label))
                                 .arg(m.widgetHeight)
                                 .arg(m.innerTop)
                                 .arg(m.innerBottom)
                                 .arg(m.minInkY)
                                 .arg(m.maxInkY)
                                 .arg(m.topGap)
                                 .arg(m.bottomGap)
                                 .arg(std::abs(m.topGap - m.bottomGap));
        if (m.inkPixels <= 10) {
          failures << QStringLiteral("[%1] %2 rendered no visible text ink")
                          .arg(cs.tag, QLatin1String(label));
        } else if (m.topGap < 1 || m.bottomGap < 1) {
          failures << QStringLiteral("[%1] %2 clipped vertically (topGap=%3 bottomGap=%4 h=%5)")
                          .arg(cs.tag, QLatin1String(label))
                          .arg(m.topGap)
                          .arg(m.bottomGap)
                          .arg(m.widgetHeight);
        } else if (std::abs(m.topGap - m.bottomGap) > maxAsym) {
          failures << QStringLiteral("[%1] %2 not vertically centered (topGap=%3 bottomGap=%4 diff=%5 max=%6)")
                          .arg(cs.tag, QLatin1String(label))
                          .arg(m.topGap)
                          .arg(m.bottomGap)
                          .arg(std::abs(m.topGap - m.bottomGap))
                          .arg(maxAsym);
        }
      };

      checkInput("Global QSpinBox", spin, 26, cs.maxAsymmetryPx);
      checkInput("Global QDoubleSpinBox", dspin, 26, cs.maxAsymmetryPx);
      checkInput("Global QComboBox", combo, 24, cs.maxAsymmetryPx);
      checkInput("Global Editable QComboBox", editCombo, 24, cs.maxAsymmetryPx);
      checkInput("Global QLineEdit", lineEdit, 6, cs.maxAsymmetryPx);

      // 2. PreferencesDialog Editing page inputs (exact surface reported in Prompt 725).
      PreferencesDialog prefs(nullptr, /*lazyPages=*/true, /*initialPage=*/1);
      prefs.resize(1280, 720);
      prefs.show();
      QCoreApplication::processEvents();
      maybeDumpWidgetImage(&prefs, QStringLiteral("prefs_editing_") + cs.tag);

      auto* editingPage = prefs.findChild<QWidget*>(QStringLiteral("inlayTypeNameLimitBox"))
                              ? prefs.findChild<QWidget*>(QStringLiteral("inlayTypeNameLimitBox"))->parentWidget()
                              : nullptr;
      QVERIFY2(editingPage != nullptr, "Failed to locate EditingSettingsPage inside PreferencesDialog");

      auto* limitSpin = editingPage->findChild<QSpinBox*>(QStringLiteral("inlayTypeNameLimitBox"));
      auto* minCharsSpin = editingPage->findChild<QSpinBox*>(QStringLiteral("lspCompletionMinCharsSpin"));
      auto* previewCombo = editingPage->findChild<QComboBox*>(QStringLiteral("lspCompletionPreviewModeCombo"));
      QVERIFY(limitSpin != nullptr);
      QVERIFY(minCharsSpin != nullptr);
      QVERIFY(previewCombo != nullptr);

      checkInput("Prefs inlayTypeNameLimitBox", limitSpin, 26, cs.maxAsymmetryPx);
      checkInput("Prefs lspCompletionMinCharsSpin", minCharsSpin, 26, cs.maxAsymmetryPx);
      checkInput("Prefs lspCompletionPreviewModeCombo", previewCombo, 24, cs.maxAsymmetryPx);

      // 3. ProjectDialogStyle modal dialog inputs.
      QDialog projDlg;
      projDlg.setStyleSheet(gridlock::ui::workstationDialogStyleSheet());
      auto* pForm = new QFormLayout(&projDlg);
      auto* pSpin = new QSpinBox(&projDlg);
      pSpin->setValue(42);
      pSpin->setMinimumWidth(160);
      auto* pCombo = new QComboBox(&projDlg);
      pCombo->addItems({QStringLiteral("Spaces"), QStringLiteral("Gyjpq")});
      pCombo->setMinimumWidth(160);
      auto* pEdit = new QLineEdit(QStringLiteral("Gyjpq 42"), &projDlg);
      pEdit->setMinimumWidth(160);
      pForm->addRow(QStringLiteral("Ranks:"), pSpin);
      pForm->addRow(QStringLiteral("Mode:"), pCombo);
      pForm->addRow(QStringLiteral("Target:"), pEdit);
      projDlg.resize(360, 180);
      projDlg.show();
      QCoreApplication::processEvents();

      checkInput("ProjectDialog QSpinBox", pSpin, 26, cs.maxAsymmetryPx);
      checkInput("ProjectDialog QComboBox", pCombo, 24, cs.maxAsymmetryPx);
      checkInput("ProjectDialog QLineEdit", pEdit, 6, cs.maxAsymmetryPx);
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
  }

  void testPreferencesAmpersandsAndLeftColumnLabelBounds() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard(
        "GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard(
        "XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard(
        "XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard(
        "XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    WorkstationProxyStyle::ensureInstalled();
    auto& tm = ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    const auto restore = qScopeGuard([&]() { tm.applyTheme(origTheme, false); });
    tm.applyTheme(QStringLiteral("gridlock_slate"), false);

    PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/1);
    prefs.resize(1280, 720);
    prefs.show();
    QCoreApplication::processEvents();

    // Verify all 3 Editor Preferences checkboxes escape literal '&' as "&&" so Qt renders '&'
    // instead of a swallowed double-space gap.
    for (const QString& objName : {QStringLiteral("dataDocHighlightingCheck"),
                                   QStringLiteral("inlayHintsCheck"),
                                   QStringLiteral("semanticHighlightingCheck")}) {
      auto* cb = prefs.findChild<QCheckBox*>(objName);
      QVERIFY2(cb != nullptr, qPrintable(QStringLiteral("Missing checkbox %1").arg(objName)));
      const QString raw = cb->text();
      const QString rendered = stripQtMnemonicAmpersands(raw);
      QVERIFY2(!hasUnescapedSpaceAmpersandSpace(raw),
               qPrintable(QStringLiteral("Checkbox %1 has unescaped ' & ': '%2'").arg(objName, raw)));
      QVERIFY2(rendered.contains(QStringLiteral(" & ")),
               qPrintable(QStringLiteral("Checkbox %1 rendered text missing literal ' & ': '%2'")
                              .arg(objName, rendered)));
      QVERIFY2(!rendered.contains(QStringLiteral("  ")),
               qPrintable(QStringLiteral("Checkbox %1 rendered text contains double-space gap: '%2'")
                              .arg(objName, rendered)));
    }

    // Audit every QCheckBox, QRadioButton, QPushButton, and QGroupBox across all Preferences pages
    // for accidental unescaped " & " mnemonics.
    for (QCheckBox* cb : prefs.findChildren<QCheckBox*>()) {
      QVERIFY2(!hasUnescapedSpaceAmpersandSpace(cb->text()),
               qPrintable(QStringLiteral("Unescaped ' & ' on QCheckBox '%1'").arg(cb->text())));
    }
    for (QRadioButton* rb : prefs.findChildren<QRadioButton*>()) {
      QVERIFY2(!hasUnescapedSpaceAmpersandSpace(rb->text()),
               qPrintable(QStringLiteral("Unescaped ' & ' on QRadioButton '%1'").arg(rb->text())));
    }
    for (QPushButton* btn : prefs.findChildren<QPushButton*>()) {
      QVERIFY2(!hasUnescapedSpaceAmpersandSpace(btn->text()),
               qPrintable(QStringLiteral("Unescaped ' & ' on QPushButton '%1'").arg(btn->text())));
    }
    for (QGroupBox* gb : prefs.findChildren<QGroupBox*>()) {
      QVERIFY2(!hasUnescapedSpaceAmpersandSpace(gb->title()),
               qPrintable(QStringLiteral("Unescaped ' & ' on QGroupBox '%1'").arg(gb->title())));
    }

    // Verify Preferences left-column labels are not clipped at 1280x720 or minimum size.
    auto checkEditingLabelsInsideViewport = [&](const QSize& dlgSize) {
      prefs.resize(dlgSize);
      QCoreApplication::processEvents();
      auto* limitSpin = prefs.findChild<QSpinBox*>(QStringLiteral("inlayTypeNameLimitBox"));
      QVERIFY(limitSpin != nullptr);
      QWidget* page = limitSpin->parentWidget();
      QVERIFY(page != nullptr);
      QScrollArea* scroll = nullptr;
      for (QWidget* p = page->parentWidget(); p != nullptr; p = p->parentWidget()) {
        if ((scroll = qobject_cast<QScrollArea*>(p)) != nullptr) break;
      }
      QVERIFY(scroll != nullptr);
      QWidget* vp = scroll->viewport();
      QVERIFY(vp != nullptr);

      for (const QString& expectedLabel : {QStringLiteral("Tab Width:"),
                                           QStringLiteral("Indent With:"),
                                           QStringLiteral("Whitespace:"),
                                           QStringLiteral("Edge Column:"),
                                           QStringLiteral("Edge Column Line Color:")}) {
        QLabel* found = nullptr;
        for (QLabel* lbl : page->findChildren<QLabel*>()) {
          if (lbl->text() == expectedLabel) {
            found = lbl;
            break;
          }
        }
        QVERIFY2(found != nullptr, qPrintable(QStringLiteral("Missing label %1").arg(expectedLabel)));
        const QPoint topLeftInVp = found->mapTo(vp, QPoint(0, 0));
        const int left = topLeftInVp.x();
        const int right = left + found->width();
        qInfo().noquote() << QStringLiteral("[725 label %1x%2] '%3': left=%4 right=%5 vpW=%6 textW=%7 lblW=%8")
                                 .arg(dlgSize.width())
                                 .arg(dlgSize.height())
                                 .arg(expectedLabel)
                                 .arg(left)
                                 .arg(right)
                                 .arg(vp->width())
                                 .arg(found->fontMetrics().horizontalAdvance(expectedLabel))
                                 .arg(found->width());
        QVERIFY2(left >= 0,
                 qPrintable(QStringLiteral("Label '%1' clipped on left at %2x%3 (left=%4)")
                                .arg(expectedLabel)
                                .arg(dlgSize.width())
                                .arg(dlgSize.height())
                                .arg(left)));
        QVERIFY2(right <= vp->width(),
                 qPrintable(QStringLiteral("Label '%1' overflows viewport right at %2x%3 (right=%4 vpW=%5)")
                                .arg(expectedLabel)
                                .arg(dlgSize.width())
                                .arg(dlgSize.height())
                                .arg(right)
                                .arg(vp->width())));
        QVERIFY2(found->width() >= found->fontMetrics().horizontalAdvance(expectedLabel),
                 qPrintable(QStringLiteral("Label '%1' narrower than its text width (%2 < %3)")
                                .arg(expectedLabel)
                                .arg(found->width())
                                .arg(found->fontMetrics().horizontalAdvance(expectedLabel))));
      }
    };

    checkEditingLabelsInsideViewport(QSize(1280, 720));
    checkEditingLabelsInsideViewport(prefs.minimumSize());
  }
};

QTEST_MAIN(TestInputVerticalAlignment)
#include "test_input_vertical_alignment.moc"
