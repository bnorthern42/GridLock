/**
 * @file CompletionDocFormatter.cpp
 * @brief Implementation of theme-aware Doxygen/Markdown completion documentation formatting.
 */

#include "CompletionDocFormatter.hpp"

#include "../../views/editor/SnippetSyntaxHighlighter.hpp"
#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"

#include <QColor>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QStringList>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QVector>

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

QString blendedTintHex(const QString& baseHex, const QString& accentHex, double alpha) {
  const QColor base(baseHex);
  const QColor acc(accentHex);
  if (!base.isValid() || !acc.isValid()) return baseHex;
  const double a = std::clamp(alpha, 0.0, 1.0);
  const QColor out(
      static_cast<int>(base.red() * (1.0 - a) + acc.red() * a),
      static_cast<int>(base.green() * (1.0 - a) + acc.green() * a),
      static_cast<int>(base.blue() * (1.0 - a) + acc.blue() * a));
  return out.name();
}

QString escapeCssFontFamily(const QString& family) {
  QString clean = family.trimmed();
  clean.replace(QLatin1Char('\''), QString());
  clean.replace(QLatin1Char('"'), QString());
  clean.replace(QLatin1Char(';'), QString());
  return clean.isEmpty() ? QStringLiteral("sans-serif") : clean;
}

QString formatInlineProse(const QString& text,
                          const QString& codeFontCss,
                          const QString& codeBgHex,
                          const QString& codeFgHex) {
  QString out;
  out.reserve(text.size() + 64);

  auto appendCodeSpan = [&](const QString& rawCode) {
    out += QStringLiteral("<code style=\"font-family:'") + codeFontCss +
           QStringLiteral("', monospace; background-color:") + codeBgHex +
           QStringLiteral("; color:") + codeFgHex +
           QStringLiteral("; padding:1px 4px; border-radius:3px;\">") +
           rawCode.toHtmlEscaped() + QStringLiteral("</code>");
  };

  const qsizetype n = text.size();
  qsizetype i = 0;
  while (i < n) {
    // Markdown inline backticks: `code`
    if (text.at(i) == QLatin1Char('`')) {
      const qsizetype end = text.indexOf(QLatin1Char('`'), i + 1);
      if (end > i + 1) {
        appendCodeSpan(text.mid(i + 1, end - i - 1));
        i = end + 1;
        continue;
      }
    }

    // Doxygen inline formatting commands: @c, \c, @p, \p, @a, \a, @b, \b, @e, \e
    const bool atBoundary = (i == 0 || text.at(i - 1).isSpace() ||
                             text.at(i - 1) == QLatin1Char('(') ||
                             text.at(i - 1) == QLatin1Char('['));
    if (atBoundary && (text.at(i) == QLatin1Char('@') || text.at(i) == QLatin1Char('\\')) &&
        i + 2 < n && text.at(i + 2).isSpace()) {
      const QChar cmd = text.at(i + 1).toLower();
      if (cmd == QLatin1Char('c') || cmd == QLatin1Char('p') || cmd == QLatin1Char('a') ||
          cmd == QLatin1Char('b') || cmd == QLatin1Char('e')) {
        qsizetype tokStart = i + 2;
        while (tokStart < n && text.at(tokStart).isSpace()) ++tokStart;
        qsizetype tokEnd = tokStart;
        while (tokEnd < n && !text.at(tokEnd).isSpace()) ++tokEnd;
        qsizetype coreEnd = tokEnd;
        while (coreEnd > tokStart) {
          const QChar tail = text.at(coreEnd - 1);
          if (tail == QLatin1Char('.') || tail == QLatin1Char(',') || tail == QLatin1Char(';') ||
              tail == QLatin1Char(':') || tail == QLatin1Char(')') || tail == QLatin1Char(']')) {
            --coreEnd;
          } else {
            break;
          }
        }
        if (coreEnd > tokStart) {
          const QString token = text.mid(tokStart, coreEnd - tokStart);
          const QString punct = text.mid(coreEnd, tokEnd - coreEnd);
          if (cmd == QLatin1Char('b')) {
            out += QStringLiteral("<b>") + token.toHtmlEscaped() + QStringLiteral("</b>");
          } else if (cmd == QLatin1Char('e')) {
            out += QStringLiteral("<i>") + token.toHtmlEscaped() + QStringLiteral("</i>");
          } else {
            appendCodeSpan(token);
          }
          out += punct.toHtmlEscaped();
          i = tokEnd;
          continue;
        }
      }
    }

    const QChar ch = text.at(i);
    if (ch == QLatin1Char('&')) {
      out += QStringLiteral("&amp;");
    } else if (ch == QLatin1Char('<')) {
      out += QStringLiteral("&lt;");
    } else if (ch == QLatin1Char('>')) {
      out += QStringLiteral("&gt;");
    } else if (ch == QLatin1Char('"')) {
      out += QStringLiteral("&quot;");
    } else {
      out += ch;
    }
    ++i;
  }
  return out;
}

QString stripCommentLeader(const QString& line) {
  QString s = line;
  const QString trimmed = s.trimmed();
  if (trimmed.startsWith(QStringLiteral("///"))) {
    s = trimmed.mid(3);
    if (s.startsWith(QLatin1Char(' '))) s.remove(0, 1);
    return s;
  }
  if (trimmed.startsWith(QStringLiteral("//!"))) {
    s = trimmed.mid(3);
    if (s.startsWith(QLatin1Char(' '))) s.remove(0, 1);
    return s;
  }
  if (trimmed == QStringLiteral("/**") || trimmed == QStringLiteral("/*!") ||
      trimmed == QStringLiteral("*/")) {
    return QString();
  }
  if (trimmed.startsWith(QStringLiteral("* "))) {
    return trimmed.mid(2);
  }
  if (trimmed == QStringLiteral("*")) {
    return QString();
  }
  return line;
}

struct NamedEntry {
  QString name;
  QString direction;
  QString description;
};

struct CalloutEntry {
  QString label;
  QString text;
  bool isWarning = false;
};

struct ParsedDoc {
  QString brief;
  QStringList groups;
  QVector<NamedEntry> tparams;
  QVector<NamedEntry> params;
  QStringList returns;
  QVector<NamedEntry> throwsList;
  QVector<CalloutEntry> callouts;
  QStringList seeAlso;
  struct BodyBlock {
    bool isCode = false;
    QString text;
  };
  QVector<BodyBlock> bodyBlocks;
};

bool matchBlockTag(const QString& trimmedLine, QString* outTag, QString* outRest) {
  if (trimmedLine.size() < 2) return false;
  const QChar prefix = trimmedLine.at(0);
  if (prefix != QLatin1Char('@') && prefix != QLatin1Char('\\')) return false;
  qsizetype i = 1;
  while (i < trimmedLine.size() && trimmedLine.at(i).isLetter()) ++i;
  if (i == 1) return false;
  if (i < trimmedLine.size() && !trimmedLine.at(i).isSpace() && trimmedLine.at(i) != QLatin1Char('[')) {
    return false;
  }
  const QString tag = trimmedLine.mid(1, i - 1).toLower();
  static const QStringList kBlockTags = {
      QStringLiteral("brief"),      QStringLiteral("ingroup"),    QStringLiteral("tparam"),
      QStringLiteral("param"),      QStringLiteral("return"),     QStringLiteral("returns"),
      QStringLiteral("result"),     QStringLiteral("note"),       QStringLiteral("remark"),
      QStringLiteral("remarks"),    QStringLiteral("warning"),    QStringLiteral("attention"),
      QStringLiteral("throws"),     QStringLiteral("throw"),      QStringLiteral("exception"),
      QStringLiteral("see"),        QStringLiteral("sa"),         QStringLiteral("deprecated"),
      QStringLiteral("details"),    QStringLiteral("code"),       QStringLiteral("endcode"),
  };
  if (!kBlockTags.contains(tag)) return false;
  *outTag = tag;
  *outRest = trimmedLine.mid(i).trimmed();
  return true;
}

NamedEntry parseParamRest(const QString& rest, bool allowDirection) {
  NamedEntry entry;
  QString s = rest.trimmed();
  if (allowDirection && s.startsWith(QLatin1Char('['))) {
    const qsizetype close = s.indexOf(QLatin1Char(']'));
    if (close > 1) {
      entry.direction = s.mid(1, close - 1).trimmed();
      s = s.mid(close + 1).trimmed();
    }
  }
  qsizetype sep = 0;
  while (sep < s.size() && !s.at(sep).isSpace()) ++sep;
  entry.name = s.left(sep);
  entry.description = s.mid(sep).trimmed();
  return entry;
}

ParsedDoc parseCompletionDoc(const QString& rawDoc) {
  ParsedDoc doc;
  QString normalized = rawDoc;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  const QStringList lines = normalized.split(QLatin1Char('\n'));

  enum class ActiveSection {
    None,
    Brief,
    Prose,
    TParam,
    Param,
    Return,
    Throws,
    Callout,
    SeeAlso,
  };
  ActiveSection active = ActiveSection::None;
  bool inFence = false;
  bool inDoxyCode = false;
  QString codeAccum;
  QString proseAccum;

  auto flushProse = [&]() {
    const QString trimmed = proseAccum.trimmed();
    if (!trimmed.isEmpty()) {
      doc.bodyBlocks.append(ParsedDoc::BodyBlock{false, trimmed});
    }
    proseAccum.clear();
  };

  auto flushCode = [&]() {
    if (!codeAccum.isEmpty()) {
      if (codeAccum.endsWith(QLatin1Char('\n'))) codeAccum.chop(1);
      doc.bodyBlocks.append(ParsedDoc::BodyBlock{true, codeAccum});
    }
    codeAccum.clear();
  };

  auto appendContinuation = [&](const QString& text) {
    if (text.isEmpty()) return;
    switch (active) {
      case ActiveSection::Brief:
        if (!doc.brief.isEmpty()) doc.brief += QLatin1Char(' ');
        doc.brief += text;
        break;
      case ActiveSection::TParam:
        if (!doc.tparams.isEmpty()) {
          if (!doc.tparams.last().description.isEmpty()) doc.tparams.last().description += QLatin1Char(' ');
          doc.tparams.last().description += text;
        }
        break;
      case ActiveSection::Param:
        if (!doc.params.isEmpty()) {
          if (!doc.params.last().description.isEmpty()) doc.params.last().description += QLatin1Char(' ');
          doc.params.last().description += text;
        }
        break;
      case ActiveSection::Return:
        if (!doc.returns.isEmpty()) {
          if (!doc.returns.last().isEmpty()) doc.returns.last() += QLatin1Char(' ');
          doc.returns.last() += text;
        }
        break;
      case ActiveSection::Throws:
        if (!doc.throwsList.isEmpty()) {
          if (!doc.throwsList.last().description.isEmpty()) {
            doc.throwsList.last().description += QLatin1Char(' ');
          }
          doc.throwsList.last().description += text;
        }
        break;
      case ActiveSection::Callout:
        if (!doc.callouts.isEmpty()) {
          if (!doc.callouts.last().text.isEmpty()) doc.callouts.last().text += QLatin1Char(' ');
          doc.callouts.last().text += text;
        }
        break;
      case ActiveSection::SeeAlso:
        if (!doc.seeAlso.isEmpty()) {
          if (!doc.seeAlso.last().isEmpty()) doc.seeAlso.last() += QLatin1Char(' ');
          doc.seeAlso.last() += text;
        }
        break;
      case ActiveSection::None:
      case ActiveSection::Prose:
        if (!proseAccum.isEmpty()) proseAccum += QLatin1Char(' ');
        proseAccum += text;
        active = ActiveSection::Prose;
        break;
    }
  };

  for (const QString& rawLine : lines) {
    const QString cleanLine = stripCommentLeader(rawLine);
    const QString trimmed = cleanLine.trimmed();

    if (inFence) {
      if (trimmed.startsWith(QStringLiteral("```"))) {
        inFence = false;
        flushCode();
      } else {
        codeAccum += cleanLine + QLatin1Char('\n');
      }
      continue;
    }
    if (inDoxyCode) {
      QString tag, rest;
      if (matchBlockTag(trimmed, &tag, &rest) && tag == QLatin1String("endcode")) {
        inDoxyCode = false;
        flushCode();
      } else {
        codeAccum += cleanLine + QLatin1Char('\n');
      }
      continue;
    }

    if (trimmed.startsWith(QStringLiteral("```"))) {
      flushProse();
      active = ActiveSection::None;
      inFence = true;
      continue;
    }

    if (trimmed.isEmpty()) {
      flushProse();
      active = ActiveSection::None;
      continue;
    }

    QString tag, rest;
    if (matchBlockTag(trimmed, &tag, &rest)) {
      flushProse();
      if (tag == QLatin1String("code")) {
        active = ActiveSection::None;
        inDoxyCode = true;
      } else if (tag == QLatin1String("brief")) {
        if (!doc.brief.isEmpty() && !rest.isEmpty()) doc.brief += QLatin1Char(' ');
        doc.brief += rest;
        active = ActiveSection::Brief;
      } else if (tag == QLatin1String("details")) {
        if (!rest.isEmpty()) proseAccum = rest;
        active = ActiveSection::Prose;
      } else if (tag == QLatin1String("ingroup")) {
        for (const QString& g : rest.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts)) {
          if (!doc.groups.contains(g)) doc.groups.append(g);
        }
        active = ActiveSection::None;
      } else if (tag == QLatin1String("tparam")) {
        if (!rest.isEmpty()) doc.tparams.append(parseParamRest(rest, false));
        active = ActiveSection::TParam;
      } else if (tag == QLatin1String("param")) {
        if (!rest.isEmpty()) doc.params.append(parseParamRest(rest, true));
        active = ActiveSection::Param;
      } else if (tag == QLatin1String("return") || tag == QLatin1String("returns") ||
                 tag == QLatin1String("result")) {
        doc.returns.append(rest);
        active = ActiveSection::Return;
      } else if (tag == QLatin1String("throws") || tag == QLatin1String("throw") ||
                 tag == QLatin1String("exception")) {
        if (!rest.isEmpty()) doc.throwsList.append(parseParamRest(rest, false));
        active = ActiveSection::Throws;
      } else if (tag == QLatin1String("note") || tag == QLatin1String("remark") ||
                 tag == QLatin1String("remarks")) {
        doc.callouts.append(CalloutEntry{QStringLiteral("Note"), rest, false});
        active = ActiveSection::Callout;
      } else if (tag == QLatin1String("warning") || tag == QLatin1String("attention")) {
        doc.callouts.append(CalloutEntry{QStringLiteral("Warning"), rest, true});
        active = ActiveSection::Callout;
      } else if (tag == QLatin1String("deprecated")) {
        doc.callouts.append(CalloutEntry{QStringLiteral("Deprecated"), rest, true});
        active = ActiveSection::Callout;
      } else if (tag == QLatin1String("see") || tag == QLatin1String("sa")) {
        if (!rest.isEmpty()) doc.seeAlso.append(rest);
        active = ActiveSection::SeeAlso;
      }
      continue;
    }

    appendContinuation(trimmed);
  }

  flushProse();
  flushCode();
  return doc;
}

}  // namespace

QString formatCompletionDocHtml(const QString& rawDoc,
                                const ThemePalette& palette,
                                const QFont& uiFont,
                                const QFont& codeFont) {
  const QString uiFamily = escapeCssFontFamily(uiFont.family());
  const QString codeFamily = escapeCssFontFamily(codeFont.family());
  const int basePt = std::clamp(uiFont.pointSize() > 0 ? uiFont.pointSize() : 10, 8, 16);
  const int codePt = std::clamp(codeFont.pointSize() > 0 ? codeFont.pointSize() : basePt, 8, 16);

  const QString surfaceHex = palette.headerHex;
  const QString textHex = legibleHexOn(palette.textHex, surfaceHex, palette);
  const QString mutedHex = legibleHexOn(palette.mutedTextHex, surfaceHex, palette);
  const QString accentHex = legibleHexOn(palette.accentHex, surfaceHex, palette);
  const QString infoHex = legibleHexOn(palette.infoHex, surfaceHex, palette);
  const QString warnHex = legibleHexOn(palette.warningHex, surfaceHex, palette);
  const QString codeBgHex = palette.canvasHex;
  const QString codeFgHex = legibleHexOn(palette.textHex, codeBgHex, palette);
  const QString badgeBgHex = blendedTintHex(surfaceHex, palette.accentHex, palette.isDark ? 0.18 : 0.12);
  const QString badgeFgHex = legibleHexOn(palette.accentHex, badgeBgHex, palette);
  const QString noteBgHex = blendedTintHex(surfaceHex, palette.infoHex, palette.isDark ? 0.12 : 0.08);
  const QString warnBgHex = blendedTintHex(surfaceHex, palette.warningHex, palette.isDark ? 0.14 : 0.10);

  const ParsedDoc parsed = parseCompletionDoc(rawDoc);

  QString html;
  html.reserve(rawDoc.size() * 2 + 512);
  html += QStringLiteral("<html><body style=\"font-family:'") + uiFamily +
          QStringLiteral("', sans-serif; font-size:") + QString::number(basePt) +
          QStringLiteral("pt; color:") + textHex + QStringLiteral("; margin:0; padding:0;\">");

  auto appendSectionHeader = [&](const QString& title) {
    html += QStringLiteral("<div style=\"margin-top:8px; margin-bottom:3px; font-size:") +
            QString::number((std::max)(8, basePt - 1)) +
            QStringLiteral("pt; font-weight:600; color:") + accentHex +
            QStringLiteral("; letter-spacing:0.3px;\">") + title.toHtmlEscaped() +
            QStringLiteral("</div>");
  };

  if (!parsed.brief.isEmpty()) {
    html += QStringLiteral("<p style=\"margin:0 0 6px 0; line-height:1.35;\">") +
            formatInlineProse(parsed.brief, codeFamily, codeBgHex, codeFgHex) +
            QStringLiteral("</p>");
  }

  if (!parsed.groups.isEmpty()) {
    html += QStringLiteral("<div style=\"margin:0 0 6px 0;\"><span style=\"color:") + mutedHex +
            QStringLiteral("; font-size:") + QString::number((std::max)(8, basePt - 1)) +
            QStringLiteral("pt; font-weight:600; margin-right:4px;\">Group:</span> ");
    for (const QString& grp : parsed.groups) {
      html += QStringLiteral("<span style=\"font-family:'") + codeFamily +
              QStringLiteral("', monospace; font-size:") + QString::number((std::max)(8, codePt - 1)) +
              QStringLiteral("pt; background-color:") + badgeBgHex +
              QStringLiteral("; color:") + badgeFgHex +
              QStringLiteral("; padding:1px 6px; border-radius:3px; margin-right:4px;\">") +
              grp.toHtmlEscaped() + QStringLiteral("</span> ");
    }
    html += QStringLiteral("</div>");
  }

  for (const auto& block : parsed.bodyBlocks) {
    if (block.isCode) {
      html += QStringLiteral("<pre style=\"font-family:'") + codeFamily +
              QStringLiteral("', monospace; font-size:") + QString::number(codePt) +
              QStringLiteral("pt; background-color:") + codeBgHex +
              QStringLiteral("; color:") + codeFgHex +
              QStringLiteral("; border:1px solid ") + palette.borderHex +
              QStringLiteral("; border-radius:4px; padding:6px 8px; margin:4px 0 6px 0; white-space:pre-wrap;\">") +
              block.text.toHtmlEscaped() + QStringLiteral("</pre>");
    } else {
      html += QStringLiteral("<p style=\"margin:0 0 6px 0; line-height:1.35;\">") +
              formatInlineProse(block.text, codeFamily, codeBgHex, codeFgHex) +
              QStringLiteral("</p>");
    }
  }

  auto appendNamedSection = [&](const QString& title, const QVector<NamedEntry>& entries) {
    if (entries.isEmpty()) return;
    appendSectionHeader(title);
    for (const auto& e : entries) {
      html += QStringLiteral("<div style=\"margin:2px 0 3px 6px; line-height:1.35;\">");
      html += QStringLiteral("<code style=\"font-family:'") + codeFamily +
              QStringLiteral("', monospace; font-size:") + QString::number(codePt) +
              QStringLiteral("pt; background-color:") + badgeBgHex +
              QStringLiteral("; color:") + badgeFgHex +
              QStringLiteral("; font-weight:600; padding:1px 4px; border-radius:3px;\">") +
              e.name.toHtmlEscaped() + QStringLiteral("</code>");
      if (!e.direction.isEmpty()) {
        html += QStringLiteral(" <span style=\"color:") + mutedHex +
                QStringLiteral("; font-size:") + QString::number((std::max)(8, basePt - 1)) +
                QStringLiteral("pt;\">[") + e.direction.toHtmlEscaped() + QStringLiteral("]</span>");
      }
      if (!e.description.isEmpty()) {
        html += QStringLiteral(" ") +
                formatInlineProse(e.description, codeFamily, codeBgHex, codeFgHex);
      }
      html += QStringLiteral("</div>");
    }
  };

  appendNamedSection(QStringLiteral("Template Parameters"), parsed.tparams);
  appendNamedSection(QStringLiteral("Parameters"), parsed.params);

  if (!parsed.returns.isEmpty()) {
    appendSectionHeader(QStringLiteral("Returns"));
    for (const QString& r : parsed.returns) {
      if (r.isEmpty()) continue;
      html += QStringLiteral("<div style=\"margin:2px 0 3px 6px; line-height:1.35;\">") +
              formatInlineProse(r, codeFamily, codeBgHex, codeFgHex) + QStringLiteral("</div>");
    }
  }

  appendNamedSection(QStringLiteral("Throws"), parsed.throwsList);

  for (const auto& c : parsed.callouts) {
    const QString borderCol = c.isWarning ? warnHex : infoHex;
    const QString bgCol = c.isWarning ? warnBgHex : noteBgHex;
    const QString labelCol = legibleHexOn(borderCol, bgCol, palette);
    const QString bodyCol = legibleHexOn(palette.textHex, bgCol, palette);
    html += QStringLiteral("<div style=\"margin:6px 0 4px 0; padding:4px 8px; background-color:") +
            bgCol + QStringLiteral("; border-left:3px solid ") + borderCol +
            QStringLiteral("; color:") + bodyCol + QStringLiteral("; line-height:1.35;\"><b style=\"color:") +
            labelCol + QStringLiteral(";\">") + c.label.toHtmlEscaped() + QStringLiteral(":</b> ") +
            formatInlineProse(c.text, codeFamily, codeBgHex, codeFgHex) + QStringLiteral("</div>");
  }

  if (!parsed.seeAlso.isEmpty()) {
    appendSectionHeader(QStringLiteral("See Also"));
    html += QStringLiteral("<div style=\"margin:2px 0 3px 6px; line-height:1.35;\">") +
            formatInlineProse(parsed.seeAlso.join(QStringLiteral(", ")), codeFamily, codeBgHex, codeFgHex) +
            QStringLiteral("</div>");
  }

  html += QStringLiteral("</body></html>");
  return html;
}

QString formatExpandedSnippetPreview(const QString& rawBody) {
  const auto parsed = core::editor::SnippetEngine::parse(rawBody.toStdString());
  QString text = QString::fromStdString(parsed.expandedText);

  QStringList stopLabels;
  for (const auto& ts : parsed.tabStops) {
    if (ts.index > 0 && !ts.spans.empty()) {
      const auto sp = ts.spans.front();
      const std::string defVal =
          (sp.end >= sp.start && sp.end <= parsed.expandedText.size())
              ? parsed.expandedText.substr(sp.start, sp.end - sp.start)
              : std::string{};
      stopLabels.append(defVal.empty()
                            ? QStringLiteral("$%1").arg(ts.index)
                            : QStringLiteral("$%1=%2")
                                  .arg(ts.index)
                                  .arg(QString::fromStdString(defVal)));
    }
  }
  if (!stopLabels.isEmpty()) {
    text += QStringLiteral("\n// Tab-stops: ") + stopLabels.join(QStringLiteral(" -> "));
  }
  return text;
}

LspCompletionPreviewDrawer::LspCompletionPreviewDrawer(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("lspCompletionPreviewDrawer"));
  setWindowFlags(kCompletionPopupWindowFlags);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setFocusPolicy(Qt::NoFocus);
  const int charW = (std::max)(7, QFontMetrics(core::managers::ThemeManager::uiFont()).averageCharWidth());
  setFixedWidth(std::clamp(charW * 48, 320, 480));

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(12, 10, 12, 10);
  root->setSpacing(6);

  m_titleLabel = new QLabel(this);
  m_titleLabel->setWordWrap(true);
  root->addWidget(m_titleLabel);

  m_metaLabel = new QLabel(this);
  m_metaLabel->setWordWrap(true);
  root->addWidget(m_metaLabel);

  m_divider = new QFrame(this);
  m_divider->setFixedHeight(1);
  root->addWidget(m_divider);

  m_descLabel = new QLabel(this);
  m_descLabel->setWordWrap(true);
  root->addWidget(m_descLabel);

  m_bodyView = new QTextEdit(this);
  m_bodyView->setReadOnly(true);
  m_bodyView->setFocusPolicy(Qt::NoFocus);
  if (m_bodyView->viewport()) m_bodyView->viewport()->setFocusPolicy(Qt::NoFocus);
  m_bodyView->setFrameShape(QFrame::NoFrame);
  m_bodyView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_syntaxHighlighter = new SnippetSyntaxHighlighter(nullptr);
  root->addWidget(m_bodyView, 1);

  reloadChrome();
}

LspCompletionPreviewDrawer::~LspCompletionPreviewDrawer() {
  if (m_syntaxHighlighter) {
    m_syntaxHighlighter->setDocument(nullptr);
    delete m_syntaxHighlighter;
    m_syntaxHighlighter = nullptr;
  }
}

void LspCompletionPreviewDrawer::reloadChrome() {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  const int charW = (std::max)(7, QFontMetrics(uiF).averageCharWidth());
  setFixedWidth(std::clamp(charW * 48, 320, 480));
  QFont titleF = uiF;
  titleF.setBold(true);
  m_titleLabel->setFont(titleF);
  m_metaLabel->setFont(uiF);
  m_descLabel->setFont(uiF);

  const QString titleFg = legibleHexOn(pal.textHex, pal.canvasHex, pal);
  const QString metaFg = legibleHexOn(pal.accentHex, pal.canvasHex, pal);
  const QString descFg = legibleHexOn(pal.mutedTextHex, pal.canvasHex, pal);
  const QString bodyFg = legibleHexOn(pal.textHex, pal.headerHex, pal);
  m_titleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(titleFg));
  m_metaLabel->setStyleSheet(QStringLiteral("color: %1;").arg(metaFg));
  m_descLabel->setStyleSheet(QStringLiteral("color: %1;").arg(descFg));
  m_divider->setStyleSheet(
      QStringLiteral("background-color: %1; border: none;").arg(pal.borderHex));
  m_bodyView->setFont(m_showingSnippet ? codeF : uiF);
  m_bodyView->setStyleSheet(
      QStringLiteral("QTextEdit { background: %1; color: %2; border-radius: 5px; padding: 6px; }")
          .arg(pal.headerHex, bodyFg));
  if (m_syntaxHighlighter) m_syntaxHighlighter->refreshColors();
  if (m_hasContent) {
    if (m_showingSnippet) {
      setSnippetContent(m_lastItem);
    } else {
      setSymbolContent(m_lastItem, m_lastResolving);
    }
  }
  update();
}

void LspCompletionPreviewDrawer::setSnippetContent(
    const core::ClangdLspClient::LspCompletionItem& item) {
  m_hasContent = true;
  m_showingSnippet = true;
  m_lastItem = item;
  m_lastResolving = false;
  QString name = item.snippetName;
  QString lang = item.snippetLanguage;
  QString ver = item.snippetVersion;
  QString origin = item.snippetPackOrigin;
  QString desc = item.documentation.isEmpty() ? item.detailType : item.documentation;

  if (name.isEmpty() || lang.isEmpty() || origin.isEmpty()) {
    for (const auto& sn : core::editor::SnippetRegistry::allResolvedSnippets()) {
      if (sn.prefix == item.label) {
        if (name.isEmpty()) name = sn.label;
        if (lang.isEmpty()) lang = sn.language;
        if (ver.isEmpty()) ver = sn.version;
        if (desc.isEmpty()) desc = sn.description;
        if (origin.isEmpty()) {
          origin = (sn.origin == core::editor::SnippetOrigin::Workspace)
                       ? QStringLiteral("Workspace")
                   : (sn.origin == core::editor::SnippetOrigin::ImportedPack)
                       ? QStringLiteral("snippets-%1.toml").arg(sn.packSlug)
                       : QStringLiteral("Global");
        }
        break;
      }
    }
  }
  if (name.isEmpty()) name = item.label;
  if (ver.isEmpty()) ver = QStringLiteral("1.0.0");
  if (lang.isEmpty()) lang = QStringLiteral("CODE");
  if (origin.isEmpty()) origin = QStringLiteral("Global");

  m_titleLabel->setText(QStringLiteral("%1  [%2]").arg(name, item.label));
  m_metaLabel->setText(QStringLiteral("Snippet • %1 • v%2 • %3")
                           .arg(lang.toUpper(), ver, origin));
  m_descLabel->setText(desc);
  m_descLabel->setVisible(!desc.trimmed().isEmpty());
  const QString body = item.insertText.isEmpty() ? item.label : item.insertText;
  m_bodyView->setFont(core::managers::ThemeManager::codeFont());
  if (m_syntaxHighlighter) {
    if (m_syntaxHighlighter->document() != m_bodyView->document()) {
      m_syntaxHighlighter->setDocument(m_bodyView->document());
    }
    m_syntaxHighlighter->setLanguage(lang);
  }
  m_bodyView->setPlainText(formatExpandedSnippetPreview(body));
}

void LspCompletionPreviewDrawer::setSymbolContent(
    const core::ClangdLspClient::LspCompletionItem& item, bool resolving) {
  m_hasContent = true;
  m_showingSnippet = false;
  m_lastItem = item;
  m_lastResolving = resolving;
  m_titleLabel->setText(item.label);
  m_metaLabel->setText(QStringLiteral("%1  •  %2")
                           .arg(item.kindLabel.isEmpty() ? QStringLiteral("Symbol") : item.kindLabel,
                                item.detailType.isEmpty() ? QStringLiteral("auto") : item.detailType));
  m_descLabel->setVisible(false);

  const QString doc =
      !item.documentation.trimmed().isEmpty()
          ? item.documentation.trimmed()
          : (resolving ? QObject::tr("Resolving documentation...")
                       : QStringLiteral("Signature: %1 %2").arg(item.detailType, item.label));
  if (m_syntaxHighlighter && m_syntaxHighlighter->document() != nullptr) {
    m_syntaxHighlighter->setDocument(nullptr);
  }
  const auto pal = core::managers::ThemeManager::activePalette();
  const QFont uiF = core::managers::ThemeManager::uiFont();
  const QFont codeF = core::managers::ThemeManager::codeFont();
  m_bodyView->setFont(uiF);
  m_bodyView->setHtml(formatCompletionDocHtml(doc, pal, uiF, codeF));
}

QString LspCompletionPreviewDrawer::titleText() const { return m_titleLabel->text(); }
QString LspCompletionPreviewDrawer::metaText() const { return m_metaLabel->text(); }
QString LspCompletionPreviewDrawer::bodyText() const { return m_bodyView->toPlainText(); }
QString LspCompletionPreviewDrawer::bodyHtml() const { return m_bodyView->toHtml(); }

void LspCompletionPreviewDrawer::paintEvent(QPaintEvent*) {
  const auto pal = core::managers::ThemeManager::activePalette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath path;
  path.addRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);
  p.fillPath(path, QColor(pal.canvasHex));
  p.setPen(QPen(QColor(pal.accentHex), 1.0));
  p.drawPath(path);
}

}  // namespace gridlock::ui
