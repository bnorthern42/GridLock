/**
 * @file SnippetHoverCard.cpp
 * @brief Implementation of Neovim-style floating `SnippetHoverCard`.
 */

#include "SnippetHoverCard.hpp"

#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScreen>
#include <QTextEdit>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QString originBadgeForSnippet(const core::editor::SnippetTemplate& sn) {
  switch (sn.origin) {
    case core::editor::SnippetOrigin::Workspace:
      return QStringLiteral("Workspace");
    case core::editor::SnippetOrigin::Global:
      return QStringLiteral("Global");
    case core::editor::SnippetOrigin::ImportedPack:
      return sn.packSlug.isEmpty() ? QStringLiteral("Pack")
                                   : QStringLiteral("snippets-%1.toml").arg(sn.packSlug);
    case core::editor::SnippetOrigin::LegacyJson:
      return QStringLiteral("Legacy JSON");
    case core::editor::SnippetOrigin::BuiltIn:
      return QStringLiteral("Built-In");
  }
  return QStringLiteral("Global");
}

QString buildTintedCodeHtml(const QString& expanded,
                            const core::managers::ThemeManager::ThemePalette& pal) {
  QString html = expanded.toHtmlEscaped();
  const QString kwCol = pal.isDark ? QStringLiteral("#c678dd") : QStringLiteral("#7c3aed");
  const QString strCol = pal.isDark ? QStringLiteral("#98c379") : QStringLiteral("#15803d");
  const QString ppCol = pal.isDark ? QStringLiteral("#e06c75") : QStringLiteral("#be123c");

  static const QRegularExpression ppRe(
      QStringLiteral("(^|\\n)(\\s*(?:#[A-Za-z_]+|!\\$omp[^\\n]*))"));
  html.replace(ppRe,
               QStringLiteral("\\1<span style=\"color:%1;font-weight:600;\">\\2</span>").arg(ppCol));

  static const QRegularExpression kwRe(QStringLiteral(
      "\\b(for|const|auto|size_t|int|struct|class|public|private|namespace|return|subroutine|"
      "function|implicit|none|module|contains|end|do|local|then|if)\\b"));
  html.replace(kwRe, QStringLiteral("<span style=\"color:%1;\">\\1</span>").arg(kwCol));

  static const QRegularExpression strRe(QStringLiteral("(&quot;[^&]*&quot;)"));
  html.replace(strRe, QStringLiteral("<span style=\"color:%1;\">\\1</span>").arg(strCol));

  return QStringLiteral("<pre style=\"margin:0;white-space:pre-wrap;color:%1;\">%2</pre>")
      .arg(pal.textHex, html);
}

}  // namespace

SnippetHoverCard::SnippetHoverCard(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("snippetHoverCard"));
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setMinimumWidth(320);
  setMaximumWidth(520);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(12, 10, 12, 10);
  root->setSpacing(6);

  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);
  m_titleLabel = new QLabel(this);
  QFont tf = m_titleLabel->font();
  tf.setBold(true);
  m_titleLabel->setFont(tf);

  m_badgesLabel = new QLabel(this);
  m_badgesLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  headerRow->addWidget(m_titleLabel, 1);
  headerRow->addWidget(m_badgesLabel, 0);
  root->addLayout(headerRow);

  m_div1 = new QFrame(this);
  m_div1->setFixedHeight(1);
  root->addWidget(m_div1);

  m_descLabel = new QLabel(this);
  m_descLabel->setWordWrap(true);
  root->addWidget(m_descLabel);

  m_div2 = new QFrame(this);
  m_div2->setFixedHeight(1);
  root->addWidget(m_div2);

  m_codePreview = new QTextEdit(this);
  m_codePreview->setReadOnly(true);
  m_codePreview->setFrameShape(QFrame::NoFrame);
  m_codePreview->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_codePreview->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_codePreview->setFont(core::managers::ThemeManager::codeFont());
  root->addWidget(m_codePreview);

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this,
          [this](const QString&) { applyThemeChrome(); });
  applyThemeChrome();
}

QString SnippetHoverCard::formatExpandedPreviewText(const QString& rawBody) {
  const auto parsed = core::editor::SnippetEngine::parse(rawBody.toStdString());
  return QString::fromStdString(parsed.expandedText);
}

QString SnippetHoverCard::renderedPreviewPlainText() const {
  return m_codePreview ? m_codePreview->toPlainText() : QString();
}

QString SnippetHoverCard::headerTitleText() const {
  return m_titleLabel ? m_titleLabel->text() : QString();
}

void SnippetHoverCard::applyThemeChrome() {
  const auto pal = core::managers::ThemeManager::activePalette();
  if (m_titleLabel) m_titleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.textHex));
  if (m_badgesLabel) m_badgesLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.accentHex));
  if (m_descLabel) m_descLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.mutedTextHex));
  const QString divCss = QStringLiteral("background-color: %1; border: none;").arg(pal.borderHex);
  if (m_div1) m_div1->setStyleSheet(divCss);
  if (m_div2) m_div2->setStyleSheet(divCss);
  if (m_codePreview) {
    m_codePreview->setFont(core::managers::ThemeManager::codeFont());
    m_codePreview->setStyleSheet(
        QStringLiteral("QTextEdit { background: %1; color: %2; border-radius: 4px; padding: 4px; }")
            .arg(pal.headerHex, pal.textHex));
  }
}

void SnippetHoverCard::showSnippet(const core::editor::SnippetTemplate& snippet,
                                   const QPoint& globalAnchor) {
  applyThemeChrome();
  const auto pal = core::managers::ThemeManager::activePalette();
  m_currentPrefix = snippet.prefix;

  const QString name = snippet.label.isEmpty() ? snippet.prefix : snippet.label;
  m_titleLabel->setText(QStringLiteral("%1  [%2]").arg(name, snippet.prefix));
  const QString ver = snippet.version.isEmpty() ? QStringLiteral("1.0.0") : snippet.version;
  m_badgesLabel->setText(QStringLiteral("%1 • v%2 • %3")
                             .arg(snippet.language.toUpper(), ver, originBadgeForSnippet(snippet)));

  const bool hasDesc = !snippet.description.trimmed().isEmpty();
  m_descLabel->setText(snippet.description.trimmed());
  m_descLabel->setVisible(hasDesc);
  m_div2->setVisible(hasDesc);

  const QString expanded = formatExpandedPreviewText(snippet.body);
  m_codePreview->setHtml(buildTintedCodeHtml(expanded, pal));
  const int lineCount = (std::max)(1, static_cast<int>(expanded.count(QLatin1Char('\n')) + 1));
  const int lineH = QFontMetrics(m_codePreview->font()).lineSpacing();
  m_codePreview->setFixedHeight(std::clamp(lineCount * lineH + 16, 44, 210));

  adjustSize();

  const QScreen* scr = QGuiApplication::screenAt(globalAnchor);
  if (!scr) scr = QGuiApplication::primaryScreen();
  const QRect avail =
      (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry() : QRect(0, 0, 1440, 900);

  int x = globalAnchor.x() + 6;
  int y = globalAnchor.y() + 14;
  if (x + width() > avail.right() - 8) x = (std::max)(avail.left() + 8, avail.right() - width() - 8);
  if (y + height() > avail.bottom() - 8) y = (std::max)(avail.top() + 8, globalAnchor.y() - height() - 10);

  move(x, y);
  show();
}

void SnippetHoverCard::paintEvent(QPaintEvent*) {
  const auto pal = core::managers::ThemeManager::activePalette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath path;
  path.addRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);
  p.fillPath(path, QColor(pal.canvasHex));
  p.setPen(QPen(QColor(pal.accentHex), 1.0));
  p.drawPath(path);
}

void SnippetHoverCard::keyPressEvent(QKeyEvent* event) {
  if (event && event->key() == Qt::Key_Escape) {
    hide();
    event->accept();
    return;
  }
  QFrame::keyPressEvent(event);
}

}  // namespace gridlock::ui
