/**
 * @file test_refactor_dialogs.cpp
 * @brief Headless UI smoke tests for FieldMethodPickerDialog and ExtractDialog (offscreen render,
 *        Select All/None, preset options, identifier validation, signature preview, and live
 *        Dark/Light theme refresh).
 */

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
#include <QObject>
#include <QPushButton>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include "core/managers/ThemeManager.hpp"
#include "core/refactor/ComparisonOperatorGenerator.hpp"
#include "core/refactor/ConstructorGenerator.hpp"
#include "core/refactor/ExtractRefactorEngine.hpp"
#include "core/refactor/SpecialMembersGenerator.hpp"
#include "ui/dialogs/ExtractDialog.hpp"
#include "ui/dialogs/FieldMethodPickerDialog.hpp"

using namespace gridlock::core::managers;
using namespace gridlock::core::refactor;
using namespace gridlock::ui;

namespace {

void verifyNoUnreplacedArgTokens(const QString& qss) {
  static const QRegularExpression kUnreplaced(QStringLiteral("%[0-9]+"));
  QVERIFY2(!kUnreplaced.match(qss).hasMatch(), qPrintable(qss));
}

}  // namespace

class TestRefactorDialogs final : public QObject {
  Q_OBJECT

 private slots:
  void testFieldMethodPickerSelectionPresetsAndThemeRefresh();
  void testExtractDialogIdentifierValidationPreviewAndThemeRefresh();
};

void TestRefactorDialogs::testFieldMethodPickerSelectionPresetsAndThemeRefresh() {
  // 1. Constructor preset: Select All / Select None + explicit option.
  EnclosingClassContext cls;
  cls.className = QStringLiteral("Particle");
  ClassFieldInfo f1;
  f1.type = QStringLiteral("double");
  f1.name = QStringLiteral("m_mass");
  ClassFieldInfo f2;
  f2.type = QStringLiteral("int");
  f2.name = QStringLiteral("m_id");
  cls.fields = {f1, f2};

  FieldMethodPickerDialog ctorDlg(FieldMethodPickerDialog::forConstructor(cls));
  ctorDlg.show();
  QCoreApplication::processEvents();
  QCOMPARE(ctorDlg.selectedIds(),
           (QStringList{QStringLiteral("m_mass"), QStringLiteral("m_id")}));
  QVERIFY(!ctorDlg.isOptionChecked(QStringLiteral("explicit")));

  ctorDlg.selectNoneButton()->click();
  QVERIFY(ctorDlg.selectedIds().isEmpty());
  QVERIFY(ctorDlg.acceptButton()->isEnabled());  // 0-arg constructor allowed.

  ctorDlg.selectAllButton()->click();
  QCOMPARE(ctorDlg.selectedIds().size(), 2);

  // Keyboard Space toggles current item in QListWidget.
  ctorDlg.listWidget()->setCurrentRow(0);
  QTest::keyClick(ctorDlg.listWidget(), Qt::Key_Space);
  QCOMPARE(ctorDlg.selectedIds(), QStringList{QStringLiteral("m_id")});

  // Live Dark/Light theme refresh produces clean QSS with zero unreplaced %N tokens.
  ThemeManager::instance().setDarkMode(true);
  QCoreApplication::processEvents();
  const QString darkQss = ctorDlg.styleSheet();
  QVERIFY(!darkQss.isEmpty());
  verifyNoUnreplacedArgTokens(darkQss);

  ThemeManager::instance().setDarkMode(false);
  QCoreApplication::processEvents();
  const QString lightQss = ctorDlg.styleSheet();
  QVERIFY(!lightQss.isEmpty());
  verifyNoUnreplacedArgTokens(lightQss);
  QVERIFY(darkQss != lightQss);
  ThemeManager::instance().setDarkMode(true);

  // 2. Special Members preset: already-declared members disabled, mode combo + virtual ~ work.
  ExistingSpecialMembers existing;
  existing.hasDestructor = true;
  existing.hasCopyConstructor = true;

  FieldMethodPickerDialog smDlg(
      FieldMethodPickerDialog::forSpecialMembers(QStringLiteral("Handle"), existing));
  smDlg.show();
  QCoreApplication::processEvents();
  QCOMPARE(smDlg.selectedIds(),
           (QStringList{QStringLiteral("copy_assign"), QStringLiteral("move_ctor"),
                        QStringLiteral("move_assign")}));
  QCOMPARE(smDlg.selectedModeId(), QStringLiteral("default"));
  QVERIFY(smDlg.modeCombo() != nullptr);
  smDlg.modeCombo()->setCurrentIndex(2);
  QCOMPARE(smDlg.selectedModeId(), QStringLiteral("stub"));
  QVERIFY(!smDlg.optionCheckBox(QStringLiteral("virtual_destructor"))->isEnabled());
  QVERIFY(smDlg.isOptionChecked(QStringLiteral("noexcept_moves")));

  smDlg.selectNone();
  QVERIFY(!smDlg.acceptButton()->isEnabled());  // Requires at least one special member.
  smDlg.selectAll();
  QCOMPARE(smDlg.selectedIds().size(), 3);      // Still skips already-declared disabled items.
  QVERIFY(smDlg.acceptButton()->isEnabled());

  // 3. Comparison Operators preset: fields + C++20 spaceship option.
  ExistingComparisonOperators existingCmp;
  FieldMethodPickerDialog cmpDlg(
      FieldMethodPickerDialog::forComparisonOperators(cls, existingCmp, true));
  QVERIFY(cmpDlg.isOptionChecked(QStringLiteral("spaceship")));
  QVERIFY(!cmpDlg.isOptionChecked(QStringLiteral("not_equal")));
}

void TestRefactorDialogs::testExtractDialogIdentifierValidationPreviewAndThemeRefresh() {
  ExtractAnalysis analysis;
  analysis.isMethod = true;
  analysis.isConstMethod = true;
  analysis.enclosingClassName = QStringLiteral("Solver");
  analysis.returnType = QStringLiteral("double");
  InferredParameter p1;
  p1.name = QStringLiteral("step");
  p1.baseType = QStringLiteral("double");
  p1.signatureType = QStringLiteral("double");
  InferredParameter p2;
  p2.name = QStringLiteral("label");
  p2.baseType = QStringLiteral("std::string");
  p2.signatureType = QStringLiteral("const std::string&");
  analysis.parameters = {p1, p2};

  ExtractDialog dlg(analysis, QStringLiteral("computeResidual"));
  dlg.show();
  QCoreApplication::processEvents();

  QVERIFY(dlg.isNameValid());
  QVERIFY(dlg.acceptButton()->isEnabled());
  QVERIFY(dlg.validationErrorText().isEmpty());
  QCOMPARE(dlg.signaturePreviewText(),
           QStringLiteral("double computeResidual(double step, const std::string& label) const"));

  // Invalid identifiers and reserved keywords disable the Extract button with inline errors.
  const QStringList invalidInputs = {
      QStringLiteral(""),
      QStringLiteral("123invalid"),
      QStringLiteral("has space"),
      QStringLiteral("bad-dash"),
      QStringLiteral("class"),
      QStringLiteral("return"),
  };
  for (const QString& bad : invalidInputs) {
    dlg.nameEdit()->setText(bad);
    QCoreApplication::processEvents();
    QVERIFY2(!dlg.isNameValid(), qPrintable(bad));
    QVERIFY2(!dlg.acceptButton()->isEnabled(), qPrintable(bad));
    QVERIFY2(!dlg.validationErrorText().isEmpty(), qPrintable(bad));
  }

  // Valid identifier re-enables Extract and updates live signature preview.
  dlg.nameEdit()->setText(QStringLiteral("eval_step"));
  QCoreApplication::processEvents();
  QVERIFY(dlg.isNameValid());
  QVERIFY(dlg.acceptButton()->isEnabled());
  QVERIFY(dlg.validationErrorText().isEmpty());
  QCOMPARE(dlg.signaturePreviewText(),
           QStringLiteral("double eval_step(double step, const std::string& label) const"));

  // Toggling placement to Out-of-Line Method qualifies `Solver::eval_step(...) const`.
  const int outIdx =
      dlg.placementCombo()->findData(static_cast<int>(ExtractPlacement::OutOfLineMethod));
  QVERIFY(outIdx >= 0);
  dlg.placementCombo()->setCurrentIndex(outIdx);
  QCoreApplication::processEvents();
  QCOMPARE(dlg.signaturePreviewText(),
           QStringLiteral("double Solver::eval_step(double step, const std::string& label) const"));

  // Toggling placement to Free Function removes class qualification and trailing const.
  const int freeIdx =
      dlg.placementCombo()->findData(static_cast<int>(ExtractPlacement::FreeFunction));
  QVERIFY(freeIdx >= 0);
  dlg.placementCombo()->setCurrentIndex(freeIdx);
  QCoreApplication::processEvents();
  QCOMPARE(dlg.signaturePreviewText(),
           QStringLiteral("double eval_step(double step, const std::string& label)"));

  // Live Dark/Light theme refresh produces clean QSS with zero unreplaced %N tokens.
  ThemeManager::instance().setDarkMode(true);
  QCoreApplication::processEvents();
  const QString darkQss = dlg.styleSheet();
  QVERIFY(!darkQss.isEmpty());
  verifyNoUnreplacedArgTokens(darkQss);

  ThemeManager::instance().setDarkMode(false);
  QCoreApplication::processEvents();
  const QString lightQss = dlg.styleSheet();
  QVERIFY(!lightQss.isEmpty());
  verifyNoUnreplacedArgTokens(lightQss);
  QVERIFY(darkQss != lightQss);
  ThemeManager::instance().setDarkMode(true);
}

QTEST_MAIN(TestRefactorDialogs)
#include "test_refactor_dialogs.moc"
