/**
 * @file ZigZonParser.cpp
 * @brief Inert ZON (Zig Object Notation) tokenizer and parser for `build.zig.zon`.
 *        Performs ZERO subprocess execution.
 */

#include "ZigZonParser.hpp"

namespace gridlock::core {

namespace {

enum class ZonTokKind { Eof, LBrace, RBrace, Dot, Equal, Comma, String, Ident, AtString, Invalid };

struct ZonTok {
  ZonTokKind kind = ZonTokKind::Eof;
  QString text;
};

class ZonParser {
 public:
  explicit ZonParser(const QString& src) : m_src(src) {}

  ZigZonInfo parse(const QString& zonPath) {
    ZigZonInfo info;
    info.zonPath = zonPath;
    advance();
    if (!consume(ZonTokKind::Dot) || !consume(ZonTokKind::LBrace)) {
      info.parseError = QStringLiteral("Expected '.{' at top level of build.zig.zon");
      return info;
    }
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!consume(ZonTokKind::Dot)) {
        info.parseError = QStringLiteral("Expected '.field' identifier inside build.zig.zon");
        return info;
      }
      QString fieldName;
      if (!readFieldName(&fieldName)) {
        info.parseError = QStringLiteral("Invalid field name in build.zig.zon");
        return info;
      }
      if (!consume(ZonTokKind::Equal)) {
        info.parseError = QStringLiteral("Expected '=' after field '.%1'").arg(fieldName);
        return info;
      }
      if (fieldName == QLatin1String("name")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string or enum literal for '.name'");
          return info;
        }
        info.name = val;
      } else if (fieldName == QLatin1String("version")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string literal for '.version'");
          return info;
        }
        info.version = val;
      } else if (fieldName == QLatin1String("minimum_zig_version")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string literal for '.minimum_zig_version'");
          return info;
        }
        info.minimumZigVersion = val;
      } else if (fieldName == QLatin1String("dependencies")) {
        if (!parseDependencies(&info.dependencies)) {
          info.parseError = QStringLiteral("Malformed '.dependencies' block in build.zig.zon");
          return info;
        }
      } else {
        if (!skipValue(0)) {
          info.parseError = QStringLiteral("Malformed value for field '.%1'").arg(fieldName);
          return info;
        }
      }
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    if (!consume(ZonTokKind::RBrace)) {
      info.parseError = QStringLiteral("Unterminated top-level '.{' block in build.zig.zon");
      return info;
    }
    if (m_cur.kind != ZonTokKind::Eof) {
      info.parseError = QStringLiteral("Unexpected trailing tokens after closing '}' in build.zig.zon");
      return info;
    }
    info.parseOk = true;
    return info;
  }

 private:
  void skipWsAndComments() {
    while (m_pos < m_src.size()) {
      const QChar c = m_src.at(m_pos);
      if (c.isSpace()) {
        ++m_pos;
        continue;
      }
      if (c == QLatin1Char('/') && m_pos + 1 < m_src.size() && m_src.at(m_pos + 1) == QLatin1Char('/')) {
        m_pos += 2;
        while (m_pos < m_src.size() && m_src.at(m_pos) != QLatin1Char('\n')) ++m_pos;
        continue;
      }
      break;
    }
  }

  ZonTok nextToken() {
    skipWsAndComments();
    if (m_pos >= m_src.size()) return {ZonTokKind::Eof, {}};
    const QChar c = m_src.at(m_pos);
    if (c == QLatin1Char('{')) { ++m_pos; return {ZonTokKind::LBrace, QStringLiteral("{")}; }
    if (c == QLatin1Char('}')) { ++m_pos; return {ZonTokKind::RBrace, QStringLiteral("}")}; }
    if (c == QLatin1Char('.')) { ++m_pos; return {ZonTokKind::Dot, QStringLiteral(".")}; }
    if (c == QLatin1Char('=')) { ++m_pos; return {ZonTokKind::Equal, QStringLiteral("=")}; }
    if (c == QLatin1Char(',')) { ++m_pos; return {ZonTokKind::Comma, QStringLiteral(",")}; }
    if (c == QLatin1Char('@') && m_pos + 1 < m_src.size() && m_src.at(m_pos + 1) == QLatin1Char('"')) {
      ++m_pos;
      ZonTok s = readQuotedString();
      if (s.kind == ZonTokKind::String) s.kind = ZonTokKind::AtString;
      return s;
    }
    if (c == QLatin1Char('"')) return readQuotedString();
    if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-')) {
      const qsizetype start = m_pos;
      while (m_pos < m_src.size()) {
        const QChar ch = m_src.at(m_pos);
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
          ++m_pos;
        } else {
          break;
        }
      }
      return {ZonTokKind::Ident, m_src.mid(start, m_pos - start)};
    }
    ++m_pos;
    return {ZonTokKind::Invalid, QString(c)};
  }

  ZonTok readQuotedString() {
    if (m_pos >= m_src.size() || m_src.at(m_pos) != QLatin1Char('"')) return {ZonTokKind::Invalid, {}};
    ++m_pos;
    QString out;
    while (m_pos < m_src.size()) {
      const QChar ch = m_src.at(m_pos++);
      if (ch == QLatin1Char('"')) return {ZonTokKind::String, out};
      if (ch == QLatin1Char('\n')) return {ZonTokKind::Invalid, {}};
      if (ch == QLatin1Char('\\')) {
        if (m_pos >= m_src.size()) return {ZonTokKind::Invalid, {}};
        const QChar esc = m_src.at(m_pos++);
        if (esc == QLatin1Char('n')) out.append(QLatin1Char('\n'));
        else if (esc == QLatin1Char('t')) out.append(QLatin1Char('\t'));
        else if (esc == QLatin1Char('r')) out.append(QLatin1Char('\r'));
        else out.append(esc);
      } else {
        out.append(ch);
      }
    }
    return {ZonTokKind::Invalid, {}};
  }

  void advance() { m_cur = nextToken(); }

  bool consume(ZonTokKind k) {
    if (m_cur.kind != k) return false;
    advance();
    return true;
  }

  bool readFieldName(QString* out) {
    if (m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
      *out = m_cur.text;
      advance();
      return true;
    }
    return false;
  }

  bool readScalarOrEnumString(QString* out) {
    if (m_cur.kind == ZonTokKind::String) {
      *out = m_cur.text;
      advance();
      return true;
    }
    if (m_cur.kind == ZonTokKind::Dot) {
      advance();
      return readFieldName(out);
    }
    return false;
  }

  bool parseDependencies(QStringList* outDeps) {
    if (!consume(ZonTokKind::Dot) || !consume(ZonTokKind::LBrace)) return false;
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!consume(ZonTokKind::Dot)) return false;
      QString depName;
      if (!readFieldName(&depName)) return false;
      if (!consume(ZonTokKind::Equal)) return false;
      if (!skipValue(0)) return false;
      if (!depName.isEmpty() && !outDeps->contains(depName)) outDeps->append(depName);
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    return consume(ZonTokKind::RBrace);
  }

  bool skipValue(int depth) {
    if (depth > 32) return false;
    if (m_cur.kind == ZonTokKind::String || m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
      advance();
      return true;
    }
    if (m_cur.kind == ZonTokKind::Dot) {
      advance();
      if (m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
        advance();
        return true;
      }
      if (m_cur.kind == ZonTokKind::LBrace) {
        advance();
        while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
          if (m_cur.kind == ZonTokKind::Dot) {
            advance();
            QString ignored;
            if (m_cur.kind == ZonTokKind::LBrace) {
              if (!skipBraceBody(depth + 1)) return false;
            } else if (readFieldName(&ignored)) {
              if (m_cur.kind == ZonTokKind::Equal) {
                advance();
                if (!skipValue(depth + 1)) return false;
              }
            } else {
              return false;
            }
          } else {
            if (!skipValue(depth + 1)) return false;
          }
          if (m_cur.kind == ZonTokKind::Comma) advance();
        }
        return consume(ZonTokKind::RBrace);
      }
      return false;
    }
    return false;
  }

  bool skipBraceBody(int depth) {
    if (depth > 32 || !consume(ZonTokKind::LBrace)) return false;
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!skipValue(depth + 1)) return false;
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    return consume(ZonTokKind::RBrace);
  }

  QString m_src;
  qsizetype m_pos = 0;
  ZonTok m_cur;
};

}  // namespace

ZigZonInfo parseZigZonDocument(const QString& text, const QString& zonPath) {
  ZonParser parser(text);
  return parser.parse(zonPath);
}

}  // namespace gridlock::core
