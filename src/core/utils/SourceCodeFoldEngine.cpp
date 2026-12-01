/**
 * @file SourceCodeFoldEngine.cpp
 * @brief Implementation of C/C++ and Fortran structural code-folding range detection.
 */

#include "SourceCodeFoldEngine.hpp"

#include <algorithm>

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>

namespace gridlock::core::utils {
namespace {

QVector<FoldRegion> finalizeRegions(QVector<FoldRegion> raw) {
  // Keep only multi-line spans and deduplicate identical start lines (keeping widest span).
  QHash<int, FoldRegion> byStart;
  byStart.reserve(raw.size());
  for (const FoldRegion& r : raw) {
    if (r.startLine <= 0 || r.endLine <= r.startLine) continue;
    const auto it = byStart.constFind(r.startLine);
    if (it == byStart.constEnd() || r.endLine > it->endLine) {
      byStart.insert(r.startLine, r);
    }
  }
  QVector<FoldRegion> out;
  out.reserve(byStart.size());
  for (auto it = byStart.constBegin(); it != byStart.constEnd(); ++it) {
    out.append(it.value());
  }
  std::sort(out.begin(), out.end(), [](const FoldRegion& a, const FoldRegion& b) {
    if (a.startLine != b.startLine) return a.startLine < b.startLine;
    return a.endLine > b.endLine;
  });
  return out;
}

QVector<FoldRegion> parseCppFoldRegions(const QStringList& lines) {
  QVector<FoldRegion> out;
  QVector<int> braceStack;
  QVector<int> regionStack;

  bool inBlockComment = false;
  bool inRawString = false;
  QString rawDelim;

  static const QRegularExpression regionOpenRe(
      QStringLiteral("^\\s*#\\s*(?:pragma\\s+)?region\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression regionCloseRe(
      QStringLiteral("^\\s*#\\s*(?:pragma\\s+)?endregion\\b"),
      QRegularExpression::CaseInsensitiveOption);

  for (int idx = 0; idx < lines.size(); ++idx) {
    const int lineNum = idx + 1;
    const QString& line = lines.at(idx);
    const int len = line.size();

    if (!inBlockComment && !inRawString) {
      if (regionOpenRe.match(line).hasMatch()) {
        regionStack.append(lineNum);
        continue;
      }
      if (regionCloseRe.match(line).hasMatch()) {
        if (!regionStack.isEmpty()) {
          const int startLn = regionStack.takeLast();
          if (lineNum > startLn) {
            out.append(FoldRegion{startLn, lineNum, static_cast<int>(regionStack.size())});
          }
        }
        continue;
      }
    }

    bool inString = false;
    bool inChar = false;
    for (int i = 0; i < len; ++i) {
      const QChar c = line.at(i);

      if (inRawString) {
        if (c == QLatin1Char(')')) {
          const QString closeSeq = QLatin1Char(')') + rawDelim + QLatin1Char('"');
          if (i + closeSeq.size() <= len &&
              QStringView(line).mid(i, closeSeq.size()) == closeSeq) {
            inRawString = false;
            rawDelim.clear();
            i += closeSeq.size() - 1;
          }
        }
        continue;
      }

      if (inBlockComment) {
        if (c == QLatin1Char('*') && i + 1 < len && line.at(i + 1) == QLatin1Char('/')) {
          inBlockComment = false;
          ++i;
        }
        continue;
      }

      if (inString) {
        if (c == QLatin1Char('\\')) {
          ++i;
        } else if (c == QLatin1Char('"')) {
          inString = false;
        }
        continue;
      }

      if (inChar) {
        if (c == QLatin1Char('\\')) {
          ++i;
        } else if (c == QLatin1Char('\'')) {
          inChar = false;
        }
        continue;
      }

      if (c == QLatin1Char('/') && i + 1 < len) {
        if (line.at(i + 1) == QLatin1Char('/')) break;
        if (line.at(i + 1) == QLatin1Char('*')) {
          inBlockComment = true;
          ++i;
          continue;
        }
      }

      // Detect C++11 raw string literal prefix: R"delim(
      if (c == QLatin1Char('R') && i + 1 < len && line.at(i + 1) == QLatin1Char('"')) {
        const bool prevIdent = (i > 0) && (line.at(i - 1).isLetterOrNumber() || line.at(i - 1) == QLatin1Char('_'));
        if (!prevIdent) {
          const int openParen = line.indexOf(QLatin1Char('('), i + 2);
          if (openParen >= i + 2 && openParen - (i + 2) <= 16) {
            const QString cand = line.mid(i + 2, openParen - (i + 2));
            bool validDelim = true;
            for (const QChar dc : cand) {
              if (dc.isSpace() || dc == QLatin1Char('\\') || dc == QLatin1Char('(') || dc == QLatin1Char(')')) {
                validDelim = false;
                break;
              }
            }
            if (validDelim) {
              inRawString = true;
              rawDelim = cand;
              i = openParen;
              continue;
            }
          }
        }
      }

      if (c == QLatin1Char('"')) {
        inString = true;
        continue;
      }
      if (c == QLatin1Char('\'')) {
        inChar = true;
        continue;
      }

      if (c == QLatin1Char('{')) {
        braceStack.append(lineNum);
      } else if (c == QLatin1Char('}')) {
        if (!braceStack.isEmpty()) {
          const int startLn = braceStack.takeLast();
          if (lineNum > startLn) {
            out.append(FoldRegion{startLn, lineNum, static_cast<int>(braceStack.size())});
          }
        }
      }
    }
  }

  return finalizeRegions(std::move(out));
}

QString stripFortranCommentsAndStrings(const QString& line) {
  QString out;
  out.reserve(line.size());
  QChar quoteChar;
  for (int i = 0; i < line.size(); ++i) {
    const QChar c = line.at(i);
    if (!quoteChar.isNull()) {
      if (c == quoteChar) {
        if (i + 1 < line.size() && line.at(i + 1) == quoteChar) {
          ++i;
        } else {
          quoteChar = QChar();
        }
      }
      out.append(QLatin1Char(' '));
      continue;
    }
    if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
      quoteChar = c;
      out.append(QLatin1Char(' '));
      continue;
    }
    if (c == QLatin1Char('!')) break;
    out.append(c);
  }
  return out;
}

enum class FortranBlockKind { Any, Program, Module, Subroutine, Function, Do, If, Select };

struct FortranOpenFrame {
  int line = 0;
  FortranBlockKind kind = FortranBlockKind::Any;
};

QVector<FoldRegion> parseFortranFoldRegions(const QStringList& lines) {
  static const QRegularExpression labelPrefixRe(QStringLiteral("^\\s*(?:[0-9]+\\s+)?(?:[A-Za-z_][A-Za-z0-9_]*\\s*:\\s*)?"));
  static const QRegularExpression endRe(
      QStringLiteral("^end(?:\\s*(program|module|subroutine|function|do|if|select))?\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression progRe(QStringLiteral("^program\\b"), QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression modRe(QStringLiteral("^module\\s+(?!procedure\\b)[A-Za-z_]"),
                                        QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression subFnRe(
      QStringLiteral("^(?:(?:pure|elemental|recursive|impure|integer|real|double\\s+precision|logical|character|complex|type\\s*\\([^)]*\\))\\s+)*(subroutine|function)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression doRe(QStringLiteral("^do\\b"), QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression ifThenRe(QStringLiteral("^if\\s*\\(.*\\)\\s*then\\b"),
                                           QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression selectRe(QStringLiteral("^select\\s+case\\b"),
                                           QRegularExpression::CaseInsensitiveOption);

  QVector<FoldRegion> out;
  QVector<FortranOpenFrame> stack;

  auto popMatching = [&](FortranBlockKind expected, int endLine) {
    if (stack.isEmpty()) return;
    int matchIdx = stack.size() - 1;
    if (expected != FortranBlockKind::Any) {
      for (int i = stack.size() - 1; i >= 0; --i) {
        if (stack.at(i).kind == expected) {
          matchIdx = i;
          break;
        }
      }
    }
    const FortranOpenFrame frame = stack.at(matchIdx);
    stack.remove(matchIdx);
    if (endLine > frame.line) {
      out.append(FoldRegion{frame.line, endLine, static_cast<int>(stack.size())});
    }
  };

  for (int idx = 0; idx < lines.size(); ++idx) {
    const int lineNum = idx + 1;
    QString clean = stripFortranCommentsAndStrings(lines.at(idx)).trimmed();
    if (clean.isEmpty()) continue;
    clean.remove(labelPrefixRe);
    clean = clean.trimmed();
    if (clean.isEmpty()) continue;

    if (const auto em = endRe.match(clean); em.hasMatch()) {
      const QString kw = em.captured(1).toLower();
      FortranBlockKind kind = FortranBlockKind::Any;
      if (kw == QStringLiteral("program")) kind = FortranBlockKind::Program;
      else if (kw == QStringLiteral("module")) kind = FortranBlockKind::Module;
      else if (kw == QStringLiteral("subroutine")) kind = FortranBlockKind::Subroutine;
      else if (kw == QStringLiteral("function")) kind = FortranBlockKind::Function;
      else if (kw == QStringLiteral("do")) kind = FortranBlockKind::Do;
      else if (kw == QStringLiteral("if")) kind = FortranBlockKind::If;
      else if (kw == QStringLiteral("select")) kind = FortranBlockKind::Select;
      popMatching(kind, lineNum);
      continue;
    }

    if (progRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Program});
    } else if (modRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Module});
    } else if (const auto sm = subFnRe.match(clean); sm.hasMatch()) {
      const bool isSub = sm.captured(1).compare(QStringLiteral("subroutine"), Qt::CaseInsensitive) == 0;
      stack.append({lineNum, isSub ? FortranBlockKind::Subroutine : FortranBlockKind::Function});
    } else if (doRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Do});
    } else if (ifThenRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::If});
    } else if (selectRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Select});
    }
  }

  return finalizeRegions(std::move(out));
}

}  // namespace

FoldLanguage SourceCodeFoldEngine::detectLanguage(const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QStringLiteral("f90") || ext == QStringLiteral("f95") ||
      ext == QStringLiteral("f03") || ext == QStringLiteral("f08") ||
      ext == QStringLiteral("f") || ext == QStringLiteral("for") ||
      ext == QStringLiteral("ftn")) {
    return FoldLanguage::Fortran;
  }
  if (ext == QStringLiteral("c") || ext == QStringLiteral("cc") ||
      ext == QStringLiteral("cpp") || ext == QStringLiteral("cxx") ||
      ext == QStringLiteral("c++") || ext == QStringLiteral("h") ||
      ext == QStringLiteral("hh") || ext == QStringLiteral("hpp") ||
      ext == QStringLiteral("hxx") || ext == QStringLiteral("cu") ||
      ext == QStringLiteral("cuh") || ext == QStringLiteral("hip")) {
    return FoldLanguage::Cpp;
  }
  return FoldLanguage::PlainText;
}

QVector<FoldRegion> SourceCodeFoldEngine::computeFoldRegions(const QString& text,
                                                             FoldLanguage language) {
  if (text.isEmpty() || language == FoldLanguage::PlainText) return {};
  return computeFoldRegions(text.split(QLatin1Char('\n')), language);
}

QVector<FoldRegion> SourceCodeFoldEngine::computeFoldRegions(const QStringList& lines,
                                                             FoldLanguage language) {
  if (lines.isEmpty() || language == FoldLanguage::PlainText) return {};
  if (language == FoldLanguage::Fortran) {
    return parseFortranFoldRegions(lines);
  }
  return parseCppFoldRegions(lines);
}

}  // namespace gridlock::core::utils
