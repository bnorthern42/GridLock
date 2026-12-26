/**
 * @file RefactorPreviewDialog.cpp
 * @brief Implementation of the theme-aware modal RefactorPreviewDialog.
 */

#include "RefactorPreviewDialog.hpp"

#include "../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QStringList>
#include <QTextEdit>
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

QString escapeCssFontFamily(const QString& family) {
  QString clean = family.trimmed();
  clean.replace(QLatin1Char('\''), QString());
  clean.replace(QLatin1Char('"'), QString());
  clean.replace(QLatin1Char(';'), QString());
  return clean.isEmpty() ? QStringLiteral("monospace") : clean;
}

QString buildSimpleUnifiedDiff(const QString& displayPath,
                               const QByteArray& beforeUtf8,
                               const QByteArray& afterUtf8) {
  QString beforeStr = QString::fromUtf8(beforeUtf8);
  QString afterStr = QString::fromUtf8(afterUtf8);
  beforeStr.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  afterStr.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  const QStringList oldLines = beforeStr.split(QLatin1Char('\n'));
  const QStringList newLines = afterStr.split(QLatin1Char('\n'));

  int prefix = 0;
  const int minLen = static_cast<int>((std::min)(oldLines.size(), newLines.size()));
  while (prefix < minLen && oldLines.at(prefix) == newLines.at(prefix)) ++prefix;

  int oldTail = static_cast<int>(oldLines.size()) - 1;
  int newTail = static_cast<int>(newLines.size()) - 1;
  while (oldTail >= prefix && newTail >= prefix && oldLines.at(oldTail) == newLines.at(newTail)) {
    --oldTail;
    --newTail;
  }

  QStringList out;
  out.append(QStringLiteral("--- a/%1").arg(displayPath));
  out.append(QStringLiteral("+++ b/%1").arg(displayPath));
  if (prefix > oldTail && prefix > newTail) {
    out.append(QStringLiteral("(No textual changes)"));
    return out.join(QLatin1Char('\n'));
  }

  constexpr int kContext = 2;
  const int ctxStart = (std::max)(0, prefix - kContext);
  const int oldEnd = (std::min)(static_cast<int>(oldLines.size()) - 1, oldTail + kContext);
  const int newEnd = (std::min)(static_cast<int>(newLines.size()) - 1, newTail + kContext);

  out.append(QStringLiteral("@@ -%1,%2 +%3,%4 @@")
                 .arg(ctxStart + 1)
                 .arg((std::max)(0, oldEnd - ctxStart + 1))
                 .arg(ctxStart + 1)
                 .arg((std::max)(0, newEnd - ctxStart + 1)));
  for (int i = ctxStart; i < prefix; ++i) {
    out.append(QLatin1Char(' ') + oldLines.at(i));
  }
  for (int i = prefix; i <= oldTail; ++i) {
    out.append(QLatin1Char('-') + oldLines.at(i));
  }
  for (int i = prefix; i <= newTail; ++i) {
    out.append(QLatin1Char('+') + newLines.at(i));
  }
  for (int i = oldTail + 1; i <= oldEnd; ++i) {
    out.append(QLatin1Char(' ') + oldLines.at(i));
  }
  return out.join(QLatin1Char('\n'));
}

QString renderThemedDiffHtml(const QString& unifiedDiff,
                             const ThemePalette& pal,
                             const QFont& codeFont) {
  const QString codeFam = escapeCssFontFamily(codeFont.family());
  const int pt = std::clamp(codeFont.pointSize() > 0 ? codeFont.pointSize() : 10, 8, 16);
  const QString bgHex = pal.canvasHex;
  const QString baseFg = legibleHexOn(pal.textHex, bgHex, pal);
  const QString mutedFg = legibleHexOn(pal.mutedTextHex, bgHex, pal);
  const QString hunkBg = blendedHex(bgHex, pal.accentHex, pal.isDark ? 0.16 : 0.11);
  const QString hunkFg = legibleHexOn(pal.accentHex, hunkBg, pal);
  const QString addBg = blendedHex(bgHex, pal.successHex, pal.isDark ? 0.18 : 0.14);
  const QString addFg = legibleHexOn(pal.successHex, addBg, pal);
  const QString delBg = blendedHex(bgHex, pal.errorHex, pal.isDark ? 0.18 : 0.14);
  const QString delFg = legibleHexOn(pal.errorHex, delBg, pal);

  QString html;
  html.reserve(unifiedDiff.size() * 2 + 256);
  html += QStringLiteral("<html><body style=\"font-family:'") + codeFam +
          QStringLiteral("', monospace; font-size:") + QString::number(pt) +
          QStringLiteral("pt; background-color:") + bgHex +
          QStringLiteral("; color:") + baseFg + QStringLiteral("; margin:0; padding:0;\">");

  const QStringList lines = unifiedDiff.split(QLatin1Char('\n'));
  for (const QString& line : lines) {
    QString lineBg = bgHex;
    QString lineFg = baseFg;
    if (line.startsWith(QStringLiteral("@@"))) {
      lineBg = hunkBg;
      lineFg = hunkFg;
    } else if (line.startsWith(QStringLiteral("--- ")) || line.startsWith(QStringLiteral("+++ "))) {
      lineFg = mutedFg;
    } else if (line.startsWith(QLatin1Char('+'))) {
      lineBg = addBg;
      lineFg = addFg;
    } else if (line.startsWith(QLatin1Char('-'))) {
      lineBg = delBg;
      lineFg = delFg;
    }
    const QString escaped = line.isEmpty() ? QStringLiteral("&nbsp;") : line.toHtmlEscaped();
    html += QStringLiteral("<div style=\"background-color:") + lineBg +
            QStringLiteral("; color:") + lineFg +
            QStringLiteral("; white-space:pre; padding:1px 6px;\">") + escaped +
            QStringLiteral("</div>");
  }
  html += QStringLiteral("</body></html>");
  return html;
}

}  // namespace

RefactorPreviewDialog::RefactorPreviewDialog(
    const core::refactor::RefactorPlan& plan,
    const core::refactor::RefactorValidator::SnapshotLookup& snapshotLookup,
    QWidget* parent)
    : QDialog(parent),
      m_planTitle(plan.title.trimmed().isEmpty() ? tr("Refactor Preview") : plan.title.trimmed()),
      m_planDescription(plan.description.trimmed()) {
  setObjectName(QStringLiteral("refactorPreviewDialog"));
  setWindowTitle(tr("Refactor Preview: %1").arg(m_planTitle));
  setModal(true);

  for (const QString& diag : plan.diagnostics) {
    if (!diag.trimmed().isEmpty()) m_diagnostics.append(diag.trimmed());
  }
  buildDiffPreviews(plan, snapshotLookup);

  int totalEdits = 0;
  for (const auto& p : m_previews) totalEdits += p.editCount;
  const int totalFileOps = static_cast<int>(plan.fileOperations.size());

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(14, 12, 14, 12);
  root->setSpacing(10);

  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);
  m_titleLabel = new QLabel(m_planTitle, this);
  m_titleLabel->setObjectName(QStringLiteral("refactorPreviewTitle"));
  m_titleLabel->setWordWrap(true);
  headerRow->addWidget(m_titleLabel, 1);

  const QString summaryText =
      (totalFileOps > 0)
          ? tr("%1 file(s), %2 edit(s), %3 file op(s)")
                .arg(m_previews.size())
                .arg(totalEdits)
                .arg(totalFileOps)
          : tr("%1 file(s), %2 edit(s)").arg(m_previews.size()).arg(totalEdits);
  m_summaryBadge = new QLabel(summaryText, this);
  m_summaryBadge->setObjectName(QStringLiteral("refactorPreviewSummaryBadge"));
  headerRow->addWidget(m_summaryBadge, 0, Qt::AlignRight | Qt::AlignVCenter);
  root->addLayout(headerRow);

  m_descLabel = new QLabel(m_planDescription, this);
  m_descLabel->setObjectName(QStringLiteral("refactorPreviewDescription"));
  m_descLabel->setWordWrap(true);
  m_descLabel->setVisible(!m_planDescription.isEmpty());
  root->addWidget(m_descLabel);

  m_warningBanner = new QFrame(this);
  m_warningBanner->setObjectName(QStringLiteral("refactorPreviewWarningBanner"));
  auto* warnLay = new QVBoxLayout(m_warningBanner);
  warnLay->setContentsMargins(10, 8, 10, 8);
  m_warningLabel = new QLabel(m_warningBanner);
  m_warningLabel->setObjectName(QStringLiteral("refactorPreviewWarningLabel"));
  m_warningLabel->setWordWrap(true);
  if (!m_diagnostics.isEmpty()) {
    m_warningLabel->setText(tr("Warnings:\n- %1").arg(m_diagnostics.join(QStringLiteral("\n- "))));
  }
  warnLay->addWidget(m_warningLabel);
  m_warningBanner->setVisible(!m_diagnostics.isEmpty());
  root->addWidget(m_warningBanner);

  m_splitter = new QSplitter(Qt::Horizontal, this);
  m_splitter->setObjectName(QStringLiteral("refactorPreviewSplitter"));
  m_filesList = new QListWidget(m_splitter);
  m_filesList->setObjectName(QStringLiteral("refactorPreviewFilesList"));
  m_filesList->setAccessibleName(tr("Affected files"));
  for (const auto& preview : m_previews) {
    auto* item = new QListWidgetItem(
        tr("%1 (%2)").arg(preview.displayPath).arg(preview.editCount), m_filesList);
    item->setToolTip(preview.fullPath);
  }

  m_diffView = new QTextEdit(m_splitter);
  m_diffView->setObjectName(QStringLiteral("refactorPreviewDiffView"));
  m_diffView->setAccessibleName(tr("Refactoring diff preview"));
  m_diffView->setReadOnly(true);
  m_diffView->setLineWrapMode(QTextEdit::NoWrap);

  m_splitter->addWidget(m_filesList);
  m_splitter->addWidget(m_diffView);
  m_splitter->setStretchFactor(0, 1);
  m_splitter->setStretchFactor(1, 3);
  root->addWidget(m_splitter, 1);

  m_buttonBox = new QDialogButtonBox(this);
  m_buttonBox->setObjectName(QStringLiteral("refactorPreviewButtonBox"));
  m_applyButton = m_buttonBox->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
  m_applyButton->setObjectName(QStringLiteral("refactorPreviewApplyBtn"));
  m_applyButton->setAccessibleName(tr("Apply refactoring"));
  m_cancelButton = m_buttonBox->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
  m_cancelButton->setObjectName(QStringLiteral("refactorPreviewCancelBtn"));
  m_cancelButton->setAccessibleName(tr("Cancel refactoring"));
  connect(m_buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(m_buttonBox);

  if (hasDiagnosticsWarning()) {
    m_cancelButton->setDefault(true);
    m_cancelButton->setFocus();
  } else {
    m_applyButton->setDefault(true);
  }

  connect(m_filesList, &QListWidget::currentRowChanged, this,
          &RefactorPreviewDialog::renderSelectedDiff);
  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeChanged,
          this, [this](const QString&) { reloadStyle(); });
  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });

  // Size from QFontMetrics and clamp to the active screen availableGeometry().
  const QFontMetrics fm(core::managers::ThemeManager::uiFont());
  const int charW = (std::max)(7, fm.averageCharWidth());
  const int lineH = (std::max)(16, fm.height());
  int targetW = charW * 105;
  int targetH = lineH * 28;
  const QScreen* scr = (parent && parent->screen()) ? parent->screen() : QGuiApplication::primaryScreen();
  if (scr && scr->availableGeometry().isValid()) {
    const QRect avail = scr->availableGeometry();
    targetW = std::clamp(targetW, (std::min)(520, avail.width() - 32), (std::max)(420, avail.width() - 64));
    targetH = std::clamp(targetH, (std::min)(360, avail.height() - 32), (std::max)(300, avail.height() - 64));
  }
  resize(targetW, targetH);
  m_splitter->setSizes({(std::max)(180, targetW / 4), (std::max)(340, (targetW * 3) / 4)});

  reloadStyle();
  if (m_filesList->count() > 0) {
    m_filesList->setCurrentRow(0);
  } else {
    renderSelectedDiff(-1);
  }
}

void RefactorPreviewDialog::buildDiffPreviews(
    const core::refactor::RefactorPlan& plan,
    const core::refactor::RefactorValidator::SnapshotLookup& snapshotLookup) {
  m_previews.clear();
  m_previews.reserve(static_cast<qsizetype>(plan.documents.size()));
  for (const auto& docEdit : plan.documents) {
    FileDiffPreview preview;
    preview.fullPath = docEdit.document.filePath.isEmpty()
                           ? QStringLiteral("buffer:%1").arg(docEdit.document.bufferId)
                           : docEdit.document.filePath;
    preview.displayPath = docEdit.document.filePath.isEmpty()
                              ? preview.fullPath
                              : QFileInfo(docEdit.document.filePath).fileName();
    preview.editCount = static_cast<int>(docEdit.edits.size());

    if (snapshotLookup) {
      if (const auto snap = snapshotLookup(docEdit.document); snap.has_value()) {
        const QByteArray beforeBytes = snap->materializeUtf8();
        const auto afterRes = core::refactor::RefactorValidator::applyDocumentEdit(docEdit, *snap);
        if (afterRes.has_value()) {
          preview.unifiedDiffText =
              buildSimpleUnifiedDiff(preview.displayPath, beforeBytes, *afterRes);
        } else {
          preview.unifiedDiffText = tr("Unable to compute diff preview: %1").arg(afterRes.error().message);
        }
      } else {
        preview.unifiedDiffText = tr("Snapshot unavailable for %1.").arg(preview.fullPath);
      }
    } else {
      preview.unifiedDiffText = tr("%1 pending edit(s) in %2.").arg(preview.editCount).arg(preview.fullPath);
    }
    m_previews.append(std::move(preview));
  }

  for (const auto& op : plan.fileOperations) {
    FileDiffPreview preview;
    preview.fullPath = op.path;
    preview.editCount = 1;
    const QString baseName = QFileInfo(op.path).fileName();
    if (op.kind == core::refactor::FileOperationKind::Create) {
      preview.displayPath = tr("[Create] %1").arg(baseName.isEmpty() ? op.path : baseName);
      preview.unifiedDiffText =
          tr("--- /dev/null\n+++ %1\n@@ File Operation: Create @@\n+ Create file: %1\n")
              .arg(op.path);
    } else if (op.kind == core::refactor::FileOperationKind::Rename) {
      const QString dstBase = QFileInfo(op.newPath).fileName();
      preview.displayPath = tr("[Rename] %1 -> %2")
                                .arg(baseName.isEmpty() ? op.path : baseName,
                                     dstBase.isEmpty() ? op.newPath : dstBase);
      preview.unifiedDiffText =
          tr("--- %1\n+++ %2\n@@ File Operation: Rename @@\n- %1\n+ %2\n")
              .arg(op.path, op.newPath);
    } else {
      preview.displayPath = tr("[Delete] %1").arg(baseName.isEmpty() ? op.path : baseName);
      preview.unifiedDiffText =
          tr("--- %1\n+++ /dev/null\n@@ File Operation: Delete @@\n- Delete file: %1\n")
              .arg(op.path);
    }
    m_previews.append(std::move(preview));
  }
}

int RefactorPreviewDialog::affectedFileCount() const noexcept {
  return static_cast<int>(m_previews.size());
}

QString RefactorPreviewDialog::diffPreviewText() const {
  return m_diffView ? m_diffView->toPlainText() : QString();
}

QString RefactorPreviewDialog::diffPreviewHtml() const {
  return m_diffView ? m_diffView->toHtml() : QString();
}

void RefactorPreviewDialog::renderSelectedDiff(int row) {
  if (!m_diffView) return;
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  const QString diffText = (row >= 0 && row < m_previews.size())
                               ? m_previews.at(row).unifiedDiffText
                               : tr("No file edits in this refactoring plan.");
  m_diffView->setFont(codeF);
  m_diffView->setHtml(renderThemedDiffHtml(diffText, pal, codeF));
}

void RefactorPreviewDialog::reloadStyle() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  QFont titleF = uiF;
  titleF.setBold(true);
  if (m_titleLabel) m_titleLabel->setFont(titleF);
  if (m_descLabel) m_descLabel->setFont(uiF);
  if (m_summaryBadge) m_summaryBadge->setFont(uiF);
  if (m_warningLabel) m_warningLabel->setFont(uiF);
  if (m_filesList) m_filesList->setFont(uiF);
  if (m_diffView) m_diffView->setFont(codeF);

  const QString badgeBg = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.20 : 0.12);
  const QString badgeFg = legibleHexOn(pal.accentHex, badgeBg, pal);
  const QString warnBg = blendedHex(pal.headerHex, pal.warningHex, pal.isDark ? 0.16 : 0.12);
  const QString warnFg = legibleHexOn(pal.textHex, warnBg, pal);
  const QString textFg = legibleHexOn(pal.textHex, pal.canvasHex, pal);
  const QString mutedFg = legibleHexOn(pal.mutedTextHex, pal.canvasHex, pal);
  const QString selBg = blendedHex(pal.canvasHex, pal.accentHex, pal.isDark ? 0.24 : 0.16);

  QString qss;
  qss += QStringLiteral("QDialog#refactorPreviewDialog { background-color: ") + pal.canvasHex +
         QStringLiteral("; color: ") + textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QLabel#refactorPreviewTitle { color: ") +
         textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QLabel#refactorPreviewDescription { color: ") +
         mutedFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QLabel#refactorPreviewSummaryBadge { background-color: ") +
         badgeBg + QStringLiteral("; color: ") + badgeFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex +
         QStringLiteral("; border-radius: 4px; padding: 2px 8px; font-weight: 600; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QFrame#refactorPreviewWarningBanner { background-color: ") +
         warnBg + QStringLiteral("; border: 1px solid ") + pal.warningHex +
         QStringLiteral("; border-radius: 5px; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QLabel#refactorPreviewWarningLabel { color: ") +
         warnFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QListWidget#refactorPreviewFilesList { background-color: ") +
         pal.headerHex + QStringLiteral("; color: ") + textFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex + QStringLiteral("; border-radius: 4px; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QListWidget#refactorPreviewFilesList:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QListWidget#refactorPreviewFilesList::item:selected { background-color: ") +
         selBg + QStringLiteral("; color: ") + textFg + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QTextEdit#refactorPreviewDiffView { background-color: ") +
         pal.canvasHex + QStringLiteral("; color: ") + textFg +
         QStringLiteral("; border: 1px solid ") + pal.borderHex + QStringLiteral("; border-radius: 4px; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QTextEdit#refactorPreviewDiffView:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  const QString btnHover = blendedHex(pal.headerHex, pal.accentHex, pal.isDark ? 0.16 : 0.10);
  const QString btnFg = legibleHexOn(pal.textHex, pal.headerHex, pal);
  qss += QStringLiteral("QDialog#refactorPreviewDialog QPushButton { background-color: ") + pal.headerHex +
         QStringLiteral("; color: ") + btnFg + QStringLiteral("; border: 1px solid ") +
         pal.borderHex + QStringLiteral("; border-radius: 4px; padding: 4px 12px; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QPushButton:hover { background-color: ") +
         btnHover + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QPushButton:focus { border: 1px solid ") +
         pal.accentHex + QStringLiteral("; }\n");
  qss += QStringLiteral("QDialog#refactorPreviewDialog QPushButton:disabled { color: ") + mutedFg +
         QStringLiteral("; }\n");
  setStyleSheet(qss);

  renderSelectedDiff(m_filesList ? m_filesList->currentRow() : -1);
}

}  // namespace gridlock::ui
