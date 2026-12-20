/**
 * @file ExtractDialog.cpp
 * @brief Implementation of the themed modal ExtractDialog with live C/C++ identifier validation.
 */

#include "ExtractDialog.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../../core/refactor/ExtractRefactorSyntax.hpp"

#include <QColor>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

using ThemePalette = core::managers::ThemeManager::ThemePalette;

QString legibleHexOn(const QString& candidateHex, const QString& bgHex, const ThemePalette& pal) {
  const QColor fg(candidateHex);
  const QColor bg(bgHex);
  if (fg.isValid() && bg.isValid() && ThemePalette::wcagContrastRatio(fg, bg) >= 4.5) {
    return fg.name();
  }
  return pal.contrastTextFor(bgHex);
}

QString blendedHex(const QString& baseHex, const QString& tintHex, double alpha) {
  const QColor b(baseHex);
  const QColor t(tintHex);
  if (!b.isValid() || !t.isValid()) return baseHex;
  const double a = std::clamp(alpha, 0.0, 1.0);
  const QColor out(
      static_cast<int>(b.red() * (1.0 - a) + t.red() * a),
      static_cast<int>(b.green() * (1.0 - a) + t.green() * a),
      static_cast<int>(b.blue() * (1.0 - a) + t.blue() * a));
  return out.name();
}

}  // namespace

QString ExtractDialog::validateIdentifier(const QString& candidate) {
  if (candidate.isEmpty()) {
    return tr("Name cannot be empty.");
  }
  for (const QChar ch : candidate) {
    if (ch.isSpace()) {
      return tr("Identifier cannot contain whitespace.");
    }
  }
  const QChar first = candidate.at(0);
  if (first >= QLatin1Char('0') && first <= QLatin1Char('9')) {
    return tr("Identifier cannot start with a digit.");
  }
  const bool validStart = (first >= QLatin1Char('a') && first <= QLatin1Char('z')) ||
                          (first >= QLatin1Char('A') && first <= QLatin1Char('Z')) ||
                          first == QLatin1Char('_');
  if (!validStart) {
    return tr("Identifier must start with a letter or underscore.");
  }
  for (qsizetype i = 1; i < candidate.size(); ++i) {
    const QChar c = candidate.at(i);
    const bool ok = (c >= QLatin1Char('a') && c <= QLatin1Char('z')) ||
                    (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) ||
                    (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_');
    if (!ok) {
      return tr("Identifier may only contain letters, digits, and underscores.");
    }
  }
  if (core::refactor::extract_detail::cppKeywords().contains(candidate)) {
    return tr("'%1' is a reserved C/C++ keyword.").arg(candidate);
  }
  return {};
}

ExtractDialog::ExtractDialog(const core::refactor::ExtractAnalysis& analysis,
                             const QString& initialName,
                             core::refactor::ExtractPlacement initialPlacement,
                             QWidget* parent)
    : QDialog(parent), m_analysis(analysis) {
  setObjectName(QStringLiteral("extractDialog"));
  const QString titleText =
      m_analysis.isMethod ? tr("Extract Method") : tr("Extract Function");
  setWindowTitle(titleText);
  setModal(true);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(14, 12, 14, 12);
  root->setSpacing(10);

  m_titleLabel = new QLabel(titleText, this);
  m_titleLabel->setObjectName(QStringLiteral("extractDialogTitle"));
  root->addWidget(m_titleLabel);

  const QString summary =
      tr("Inferred %1 parameter(s), return type: %2")
          .arg(m_analysis.parameters.size())
          .arg(m_analysis.returnType.isEmpty() ? QStringLiteral("void") : m_analysis.returnType);
  m_summaryLabel = new QLabel(summary, this);
  m_summaryLabel->setObjectName(QStringLiteral("extractDialogSummary"));
  m_summaryLabel->setWordWrap(true);
  root->addWidget(m_summaryLabel);

  auto* nameRow = new QHBoxLayout();
  nameRow->setSpacing(8);
  m_nameLabel = new QLabel(tr("Name:"), this);
  m_nameLabel->setObjectName(QStringLiteral("extractDialogNameLabel"));
  m_nameEdit = new QLineEdit(initialName, this);
  m_nameEdit->setObjectName(QStringLiteral("extractDialogNameEdit"));
  m_nameEdit->setAccessibleName(tr("Extracted function name"));
  m_nameEdit->setPlaceholderText(tr("Enter C/C++ identifier"));
  m_nameLabel->setBuddy(m_nameEdit);
  nameRow->addWidget(m_nameLabel);
  nameRow->addWidget(m_nameEdit, 1);
  root->addLayout(nameRow);

  m_errorLabel = new QLabel(this);
  m_errorLabel->setObjectName(QStringLiteral("extractDialogErrorLabel"));
  m_errorLabel->setWordWrap(true);
  m_errorLabel->setVisible(false);
  root->addWidget(m_errorLabel);

  auto* placeRow = new QHBoxLayout();
  placeRow->setSpacing(8);
  m_placementLabel = new QLabel(tr("Placement:"), this);
  m_placementLabel->setObjectName(QStringLiteral("extractDialogPlacementLabel"));
  m_placementCombo = new QComboBox(this);
  m_placementCombo->setObjectName(QStringLiteral("extractDialogPlacementCombo"));
  m_placementCombo->setAccessibleName(tr("Extracted function placement"));
  m_placementCombo->addItem(tr("Free function"),
                            static_cast<int>(core::refactor::ExtractPlacement::FreeFunction));
  if (m_analysis.isMethod) {
    m_placementCombo->addItem(tr("Method (inline in %1)").arg(m_analysis.enclosingClassName),
                              static_cast<int>(core::refactor::ExtractPlacement::InlineMethod));
    m_placementCombo->addItem(tr("Method (out-of-line for %1)").arg(m_analysis.enclosingClassName),
                              static_cast<int>(core::refactor::ExtractPlacement::OutOfLineMethod));
  }
  m_placementLabel->setBuddy(m_placementCombo);
  placeRow->addWidget(m_placementLabel);
  placeRow->addWidget(m_placementCombo, 1);
  root->addLayout(placeRow);

  core::refactor::ExtractPlacement resolvedPlacement = initialPlacement;
  if (resolvedPlacement == core::refactor::ExtractPlacement::Auto) {
    resolvedPlacement = m_analysis.isMethod ? core::refactor::ExtractPlacement::InlineMethod
                                            : core::refactor::ExtractPlacement::FreeFunction;
  }
  const int placeIdx = m_placementCombo->findData(static_cast<int>(resolvedPlacement));
  m_placementCombo->setCurrentIndex(placeIdx >= 0 ? placeIdx : 0);

  m_previewLabel = new QLabel(tr("Signature preview:"), this);
  m_previewLabel->setObjectName(QStringLiteral("extractDialogPreviewLabel"));
  root->addWidget(m_previewLabel);

  m_previewEdit = new QPlainTextEdit(this);
  m_previewEdit->setObjectName(QStringLiteral("extractDialogPreviewEdit"));
  m_previewEdit->setAccessibleName(tr("Generated signature preview"));
  m_previewEdit->setReadOnly(true);
  m_previewEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
  root->addWidget(m_previewEdit);

  m_buttonBox = new QDialogButtonBox(this);
  m_buttonBox->setObjectName(QStringLiteral("extractDialogButtonBox"));
  m_acceptButton = m_buttonBox->addButton(tr("Extract"), QDialogButtonBox::AcceptRole);
  m_acceptButton->setObjectName(QStringLiteral("extractDialogAcceptBtn"));
  m_acceptButton->setAccessibleName(tr("Extract selection"));
  m_acceptButton->setDefault(true);
  m_cancelButton = m_buttonBox->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
  m_cancelButton->setObjectName(QStringLiteral("extractDialogCancelBtn"));
  m_cancelButton->setAccessibleName(tr("Cancel extraction"));
  connect(m_buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(m_buttonBox);

  connect(m_nameEdit, &QLineEdit::textChanged, this,
          [this](const QString&) { refreshValidationAndPreview(); });
  connect(m_placementCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int) { refreshValidationAndPreview(); });
  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeChanged,
          this, [this](const QString&) { reloadStyle(); });
  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });

  const QFontMetrics uiFm(core::managers::ThemeManager::uiFont());
  const QFontMetrics codeFm(core::managers::ThemeManager::codeFont());
  const int charW = (std::max)(7, uiFm.averageCharWidth());
  const int lineH = (std::max)(16, uiFm.height());
  const int previewH = (std::max)(44, codeFm.lineSpacing() * 3 + 12);
  m_previewEdit->setMinimumHeight(previewH);
  m_previewEdit->setMaximumHeight(previewH + codeFm.lineSpacing());

  int targetW = charW * 68;
  int targetH = lineH * 16 + previewH;
  const QScreen* scr =
      (parent && parent->screen()) ? parent->screen() : QGuiApplication::primaryScreen();
  if (scr && scr->availableGeometry().isValid()) {
    const QRect avail = scr->availableGeometry();
    targetW = std::clamp(targetW, (std::min)(420, avail.width() - 32),
                         (std::max)(360, avail.width() - 64));
    targetH = std::clamp(targetH, (std::min)(240, avail.height() - 32),
                         (std::max)(220, avail.height() - 64));
  }
  resize(targetW, targetH);

  reloadStyle();
  refreshValidationAndPreview();
  m_nameEdit->selectAll();
  m_nameEdit->setFocus();
}

QString ExtractDialog::functionName() const {
  return m_nameEdit ? m_nameEdit->text() : QString();
}

core::refactor::ExtractPlacement ExtractDialog::placement() const {
  if (!m_placementCombo || m_placementCombo->currentIndex() < 0) {
    return core::refactor::ExtractPlacement::Auto;
  }
  return static_cast<core::refactor::ExtractPlacement>(m_placementCombo->currentData().toInt());
}

core::refactor::ExtractOptions ExtractDialog::extractOptions() const {
  return core::refactor::ExtractOptions{
      .functionName = functionName(),
      .placement = placement(),
  };
}

QString ExtractDialog::signaturePreviewText() const {
  return m_previewEdit ? m_previewEdit->toPlainText() : QString();
}

QString ExtractDialog::validationErrorText() const {
  return (m_errorLabel && m_errorLabel->isVisible()) ? m_errorLabel->text() : QString();
}

QString ExtractDialog::formatSignaturePreview(const QString& name) const {
  const QString ret =
      m_analysis.returnType.isEmpty() ? QStringLiteral("void") : m_analysis.returnType;
  const QString displayName = name.isEmpty() ? QStringLiteral("<name>") : name;

  QStringList paramParts;
  paramParts.reserve(static_cast<qsizetype>(m_analysis.parameters.size()));
  for (const auto& p : m_analysis.parameters) {
    const QString sigType = p.signatureType.isEmpty() ? p.baseType : p.signatureType;
    paramParts.append(QStringLiteral("%1 %2").arg(sigType, p.name));
  }

  const auto place = placement();
  QString qualName = displayName;
  QString trailingConst;
  if (m_analysis.isMethod && place != core::refactor::ExtractPlacement::FreeFunction) {
    if (place == core::refactor::ExtractPlacement::OutOfLineMethod &&
        !m_analysis.enclosingClassName.isEmpty()) {
      qualName = m_analysis.enclosingClassName + QStringLiteral("::") + displayName;
    }
    if (m_analysis.isConstMethod) {
      trailingConst = QStringLiteral(" const");
    }
  }
  return QStringLiteral("%1 %2(%3)%4")
      .arg(ret, qualName, paramParts.join(QStringLiteral(", ")), trailingConst);
}

void ExtractDialog::refreshValidationAndPreview() {
  const QString candidate = functionName();
  const QString err = validateIdentifier(candidate);
  m_isValid = err.isEmpty();

  if (m_errorLabel) {
    m_errorLabel->setText(err);
    m_errorLabel->setVisible(!m_isValid);
  }
  if (m_acceptButton) {
    m_acceptButton->setEnabled(m_isValid);
  }
  if (m_previewEdit) {
    m_previewEdit->setPlainText(formatSignaturePreview(candidate));
  }
}

void ExtractDialog::reloadStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  QFont titleF = uiF;
  titleF.setBold(true);

  if (m_titleLabel) m_titleLabel->setFont(titleF);
  if (m_summaryLabel) m_summaryLabel->setFont(uiF);
  if (m_nameLabel) m_nameLabel->setFont(uiF);
  if (m_nameEdit) m_nameEdit->setFont(codeF);
  if (m_errorLabel) m_errorLabel->setFont(uiF);
  if (m_placementLabel) m_placementLabel->setFont(uiF);
  if (m_placementCombo) m_placementCombo->setFont(uiF);
  if (m_previewLabel) m_previewLabel->setFont(uiF);
  if (m_previewEdit) m_previewEdit->setFont(codeF);

  const QString textFg = legibleHexOn(pal.textHex, pal.canvasHex, pal);
  const QString mutedFg = legibleHexOn(pal.mutedTextHex, pal.canvasHex, pal);
  const QString errFg = legibleHexOn(pal.errorHex, pal.canvasHex, pal);
  const QString btnBg = pal.headerHex;
  const QString btnHover = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.16 : 0.10);
  const QString btnFg = legibleHexOn(pal.textHex, btnBg, pal);

  QString qss;
  qss += QStringLiteral("QDialog#extractDialog { background-color: ") + pal.canvasHex +
         QStringLiteral("; color: ") + textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QLabel#extractDialogTitle { color: ") + textFg +
         QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QLabel#extractDialogSummary { color: ") + mutedFg +
         QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QLabel#extractDialogErrorLabel { color: ") + errFg +
         QStringLiteral("; font-weight: 600; }\n");
  qss += QStringLiteral("QDialog#extractDialog QLineEdit#extractDialogNameEdit { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + btnFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 4px 8px; }\n");
  qss += QStringLiteral("QDialog#extractDialog QLineEdit#extractDialogNameEdit:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QComboBox#extractDialogPlacementCombo { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + btnFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 4px 8px; }\n");
  qss += QStringLiteral("QDialog#extractDialog QComboBox#extractDialogPlacementCombo:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPlainTextEdit#extractDialogPreviewEdit { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + btnFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 4px 6px; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPlainTextEdit#extractDialogPreviewEdit:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPushButton { background-color: ") + btnBg +
         QStringLiteral("; color: ") + btnFg + QStringLiteral("; border: 1px solid ") +
         pal.borderHex + QStringLiteral("; border-radius: 4px; padding: 4px 12px; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPushButton:hover { background-color: ") + btnHover +
         QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPushButton:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#extractDialog QPushButton:disabled { color: ") + mutedFg +
         QStringLiteral("; }\n");
  setStyleSheet(qss);
}

}  // namespace gridlock::ui
