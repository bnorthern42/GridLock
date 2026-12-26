/**
 * @file LspSymbolHoverCard.cpp
 * @brief Implementation of `LspSymbolHoverCard` with safe HTML-escaped Markdown rendering.
 */

#include "LspSymbolHoverCard.hpp"

#include <QFontMetrics>
#include <QGuiApplication>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScreen>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

constexpr int kHoverShadowMarginPx = 4;
constexpr qreal kHoverCornerRadiusPx = 8.0;

QString renderInlineMarkdownEscaped(const QString& rawLine,
                                    const QString& inlineCodeBg,
                                    const QString& codeFontCss) {
  // Escape HTML first so raw tags like <script> or <img onerror=...> can never inject HTML.
  QString escaped = rawLine.toHtmlEscaped();

  static const QRegularExpression kInlineCodeRe(QStringLiteral("`([^`]+)`"));
  QString withCode;
  withCode.reserve(escaped.size() + 32);
  qsizetype pos = 0;
  auto it = kInlineCodeRe.globalMatch(escaped);
  while (it.hasNext()) {
    const QRegularExpressionMatch m = it.next();
    withCode.append(escaped.mid(pos, m.capturedStart() - pos));
    withCode.append(QStringLiteral(
                        "<code style=\"background:%1;padding:1px 3px;border-radius:3px;"
                        "font-family:%2;\">%3</code>")
                        .arg(inlineCodeBg, codeFontCss, m.captured(1)));
    pos = m.capturedEnd();
  }
  withCode.append(escaped.mid(pos));

  static const QRegularExpression kBoldRe(QStringLiteral("\\*\\*([^*]+)\\*\\*"));
  withCode.replace(kBoldRe, QStringLiteral("<b>\\1</b>"));
  return withCode;
}

}  // namespace

LspSymbolHoverCard::LspSymbolHoverCard(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspSymbolHoverCard"));
  setAccessibleName(tr("Symbol Hover Information"));
  setFrameShape(QFrame::NoFrame);
  setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAutoFillBackground(false);
  setFocusPolicy(Qt::NoFocus);

  const QFontMetrics fm(core::ThemeManager::uiFont());
  const int padH = kHoverShadowMarginPx + (std::max)(8, fm.height() / 2);
  const int padV = kHoverShadowMarginPx + (std::max)(6, fm.height() / 3);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(padH, padV, padH, padV);
  root->setSpacing(4);

  m_contentLabel = new QLabel(this);
  m_contentLabel->setObjectName(QStringLiteral("symbolHoverContentLabel"));
  m_contentLabel->setTextFormat(Qt::RichText);
  m_contentLabel->setOpenExternalLinks(false);
  m_contentLabel->setWordWrap(true);
  m_contentLabel->setFocusPolicy(Qt::NoFocus);
  m_contentLabel->setMaximumWidth(540);
  root->addWidget(m_contentLabel);

  reloadStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged, this,
          [this](bool) { reloadStyle(); });
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged, this,
          [this](const QString&) { reloadStyle(); });
}

QString LspSymbolHoverCard::extractHoverPlainText(const QString& markdown) {
  QString normalized = markdown;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  const QStringList lines = normalized.split(QLatin1Char('\n'));
  QStringList out;
  out.reserve(lines.size());
  for (const QString& line : lines) {
    const QString trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("```"))) continue;
    if (trimmed == QLatin1String("---") || trimmed == QLatin1String("***")) continue;
    out.append(line);
  }
  return out.join(QLatin1Char('\n')).trimmed();
}

QString LspSymbolHoverCard::formatHoverMarkdownToSafeHtml(
    const QString& markdown,
    const core::ThemeManager::ThemePalette& pal) {
  QString normalized = markdown;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  if (normalized.trimmed().isEmpty()) return {};

  const QString codeFontCss = core::ThemeManager::codeFontCssStack();
  const QStringList lines = normalized.split(QLatin1Char('\n'));
  QStringList blocks;
  QStringList codeAccum;
  QStringList proseAccum;
  bool inCodeFence = false;

  auto flushCode = [&]() {
    if (codeAccum.isEmpty()) return;
    const QString escapedCode = codeAccum.join(QLatin1Char('\n')).toHtmlEscaped();
    blocks.append(QStringLiteral(
                      "<pre style=\"margin:2px 0;padding:5px 7px;background:%1;color:%2;"
                      "border:1px solid %3;border-radius:4px;font-family:%4;white-space:pre-wrap;\">%5</pre>")
                      .arg(pal.headerHex, pal.textHex, pal.borderHex, codeFontCss, escapedCode));
    codeAccum.clear();
  };

  auto flushProse = [&]() {
    if (proseAccum.isEmpty()) return;
    blocks.append(QStringLiteral("<div style=\"margin:2px 0;color:%1;\">%2</div>")
                      .arg(pal.textHex, proseAccum.join(QStringLiteral("<br/>"))));
    proseAccum.clear();
  };

  for (const QString& line : lines) {
    const QString trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("```"))) {
      if (inCodeFence) {
        flushCode();
        inCodeFence = false;
      } else {
        flushProse();
        inCodeFence = true;
      }
      continue;
    }
    if (inCodeFence) {
      codeAccum.append(line);
      continue;
    }
    if (trimmed.isEmpty()) {
      flushProse();
      continue;
    }
    if (trimmed == QLatin1String("---") || trimmed == QLatin1String("***")) {
      flushProse();
      blocks.append(QStringLiteral("<hr style=\"border:none;border-top:1px solid %1;margin:4px 0;\"/>")
                        .arg(pal.borderHex));
      continue;
    }
    if (trimmed.startsWith(QStringLiteral("### ")) || trimmed.startsWith(QStringLiteral("## ")) ||
        trimmed.startsWith(QStringLiteral("# "))) {
      flushProse();
      const qsizetype sp = trimmed.indexOf(QLatin1Char(' '));
      const QString heading = trimmed.mid(sp + 1).trimmed();
      blocks.append(QStringLiteral("<div style=\"margin:2px 0;font-weight:700;color:%1;\">%2</div>")
                        .arg(pal.accentHex,
                             renderInlineMarkdownEscaped(heading, pal.headerHex, codeFontCss)));
      continue;
    }
    proseAccum.append(renderInlineMarkdownEscaped(line, pal.headerHex, codeFontCss));
  }
  flushCode();
  flushProse();
  return blocks.join(QString());
}

void LspSymbolHoverCard::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  setFont(uiFont);
  setStyleSheet(QStringLiteral(
                    "#lspSymbolHoverCard { background: transparent; border: none; }\n"
                    "#symbolHoverContentLabel { color: %1; background: transparent; }\n")
                    .arg(pal.textHex));
  if (m_contentLabel) {
    m_contentLabel->setFont(uiFont);
    if (!m_rawMarkdown.isEmpty()) {
      m_richHtml = formatHoverMarkdownToSafeHtml(m_rawMarkdown, pal);
      m_contentLabel->setText(m_richHtml);
    }
  }
  update();
}

void LspSymbolHoverCard::showHoverMarkdown(const QString& markdown, const QPoint& globalAnchor) {
  const QString trimmed = markdown.trimmed();
  if (trimmed.isEmpty()) {
    m_rawMarkdown.clear();
    m_plainText.clear();
    m_richHtml.clear();
    hide();
    return;
  }

  m_rawMarkdown = trimmed;
  m_plainText = extractHoverPlainText(m_rawMarkdown);
  if (m_plainText.isEmpty()) {
    m_rawMarkdown.clear();
    m_richHtml.clear();
    hide();
    return;
  }

  const auto pal = core::ThemeManager::activePalette();
  m_richHtml = formatHoverMarkdownToSafeHtml(m_rawMarkdown, pal);
  if (m_contentLabel) {
    m_contentLabel->setText(m_richHtml);
    m_contentLabel->setAccessibleName(m_plainText);
    m_contentLabel->setAccessibleDescription(m_plainText);
  }
  setAccessibleDescription(m_plainText);
  reloadStyle();
  adjustSize();

  QPoint pos = globalAnchor + QPoint(8 - kHoverShadowMarginPx, 14 - kHoverShadowMarginPx);
  const QScreen* screen = QGuiApplication::screenAt(globalAnchor);
  if (!screen) screen = QGuiApplication::primaryScreen();
  QRect avail = (screen && screen->availableGeometry().isValid()) ? screen->availableGeometry()
                                                                  : QRect(0, 0, 1440, 900);
  if (parentWidget() && parentWidget()->window() &&
      QGuiApplication::platformName() == QLatin1String("offscreen")) {
    avail = avail.united(parentWidget()->window()->frameGeometry());
  }
  if (pos.x() + width() > avail.right() - 6) {
    pos.setX((std::max)(avail.left() + 6, avail.right() - width() - 6));
  }
  if (pos.y() + height() > avail.bottom() - 6) {
    pos.setY((std::max)(avail.top() + 6, globalAnchor.y() - height() - 10));
  }
  move(pos);
  show();
  raise();
}

void LspSymbolHoverCard::paintEvent(QPaintEvent* /*event*/) {
  const auto pal = core::ThemeManager::activePalette();
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QRectF cardRect(kHoverShadowMarginPx, kHoverShadowMarginPx,
                        (std::max)(1, width() - 2 * kHoverShadowMarginPx),
                        (std::max)(1, height() - 2 * kHoverShadowMarginPx));

  for (int layer = 2; layer >= 1; --layer) {
    QColor shadowCol = pal.isDark ? QColor(0, 0, 0, layer == 2 ? 42 : 76)
                                  : QColor(15, 23, 42, layer == 2 ? 20 : 38);
    QPainterPath sp;
    sp.addRoundedRect(cardRect.adjusted(-layer + 1, -layer + 2, layer - 1, layer),
                      kHoverCornerRadiusPx + 1.0, kHoverCornerRadiusPx + 1.0);
    painter.fillPath(sp, shadowCol);
  }

  QPainterPath cardPath;
  cardPath.addRoundedRect(cardRect.adjusted(0.5, 0.5, -0.5, -0.5), kHoverCornerRadiusPx,
                          kHoverCornerRadiusPx);
  painter.fillPath(cardPath, QColor(pal.surfaceHex));
  painter.setPen(QPen(QColor(pal.borderHex), 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(cardPath);
}

}  // namespace gridlock::ui
