/**
 * @file SourceCodeFoldEngine.cpp
 * @brief Implementation of C/C++ and Fortran structural, preprocessor, and comment code-folding range detection.
 */

#include "SourceCodeFoldEngine.hpp"

#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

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

  // Compute exact hierarchical nesting depth from interval containment.
  QVector<int> activeEndStack;
  for (FoldRegion& r : out) {
    while (!activeEndStack.isEmpty() && activeEndStack.back() < r.startLine) {
      activeEndStack.removeLast();
    }
    r.depth = static_cast<int>(activeEndStack.size());
    activeEndStack.append(r.endLine);
  }
  return out;
}

FoldRegionKind classifyCppBraceHeader(const QStringList& lines, int startLineOneBased) {
  static const QRegularExpression nsRe(QStringLiteral(R"(\bnamespace\b)"));
  static const QRegularExpression typeRe(QStringLiteral(R"(\b(?:class|struct|enum|union)\b)"));
  static const QRegularExpression ctrlRe(
      QStringLiteral(R"(^\s*(?:if|else\s+if|else|for|while|do|switch|try|catch)\b)"));
  static const QRegularExpression fnRe(QStringLiteral(R"([A-Za-z_~][A-Za-z0-9_:~]*\s*\()"));

  const int idx = startLineOneBased - 1;
  if (idx < 0 || idx >= lines.size()) return FoldRegionKind::Block;
  QString probe = lines.at(idx).trimmed();
  if (probe == QStringLiteral("{") && idx > 0) {
    probe = lines.at(idx - 1).trimmed() + QLatin1Char(' ') + probe;
  }
  if (nsRe.match(probe).hasMatch()) return FoldRegionKind::Namespace;
  if (typeRe.match(probe).hasMatch()) return FoldRegionKind::ClassOrStruct;
  if (ctrlRe.match(probe).hasMatch()) return FoldRegionKind::ControlFlow;
  if (fnRe.match(probe).hasMatch()) return FoldRegionKind::Function;
  return FoldRegionKind::Block;
}

struct PpFrame {
  int openLine = 0;
  int branchLine = 0;
};

QVector<FoldRegion> parseCppFoldRegions(const QStringList& lines) {
  QVector<FoldRegion> out;
  QVector<int> braceStack;
  QVector<int> regionStack;
  QVector<PpFrame> ppStack;

  bool inBlockComment = false;
  int blockCommentStartLine = 0;
  int lineCommentRunStart = 0;
  int lineCommentRunEnd = 0;
  bool inRawString = false;
  QString rawDelim;

  auto flushLineCommentRun = [&]() {
    if (lineCommentRunStart > 0 && lineCommentRunEnd > lineCommentRunStart) {
      out.append(FoldRegion{lineCommentRunStart, lineCommentRunEnd, 0, FoldRegionKind::Comment});
    }
    lineCommentRunStart = 0;
    lineCommentRunEnd = 0;
  };

  static const QRegularExpression regionOpenRe(
      QStringLiteral("^\\s*#\\s*(?:pragma\\s+)?region\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression regionCloseRe(
      QStringLiteral("^\\s*#\\s*(?:pragma\\s+)?endregion\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression ppIfRe(
      QStringLiteral("^\\s*#\\s*(?:if|ifdef|ifndef)\\b"));
  static const QRegularExpression ppBranchRe(
      QStringLiteral("^\\s*#\\s*(?:elif|elifdef|elifndef|else)\\b"));
  static const QRegularExpression ppEndifRe(
      QStringLiteral("^\\s*#\\s*endif\\b"));
  static const QRegularExpression pureLineCommentRe(
      QStringLiteral("^\\s*//"));

  for (int idx = 0; idx < lines.size(); ++idx) {
    const int lineNum = idx + 1;
    const QString& line = lines.at(idx);
    const int len = line.size();

    if (!inBlockComment && !inRawString) {
      if (pureLineCommentRe.match(line).hasMatch()) {
        if (lineCommentRunStart == 0) lineCommentRunStart = lineNum;
        lineCommentRunEnd = lineNum;
        continue;
      }
      flushLineCommentRun();

      if (regionOpenRe.match(line).hasMatch()) {
        regionStack.append(lineNum);
        continue;
      }
      if (regionCloseRe.match(line).hasMatch()) {
        if (!regionStack.isEmpty()) {
          const int startLn = regionStack.takeLast();
          if (lineNum > startLn) {
            out.append(FoldRegion{startLn, lineNum, 0, FoldRegionKind::Region});
          }
        }
        continue;
      }
      if (ppIfRe.match(line).hasMatch()) {
        ppStack.append(PpFrame{lineNum, lineNum});
        continue;
      }
      if (ppBranchRe.match(line).hasMatch()) {
        if (!ppStack.isEmpty()) {
          PpFrame& top = ppStack.back();
          if (top.branchLine != top.openLine && lineNum - 1 > top.branchLine) {
            out.append(FoldRegion{top.branchLine, lineNum - 1, 0, FoldRegionKind::Preprocessor});
          }
          top.branchLine = lineNum;
        }
        continue;
      }
      if (ppEndifRe.match(line).hasMatch()) {
        if (!ppStack.isEmpty()) {
          const PpFrame frame = ppStack.takeLast();
          if (lineNum > frame.openLine) {
            out.append(FoldRegion{frame.openLine, lineNum, 0, FoldRegionKind::Preprocessor});
          }
          if (frame.branchLine != frame.openLine && lineNum > frame.branchLine) {
            out.append(FoldRegion{frame.branchLine, lineNum, 0, FoldRegionKind::Preprocessor});
          }
        }
        continue;
      }
    }

    bool inString = false;
    bool inChar = false;
    for (int i = 0; i < len; ++i) {
      const char16_t c = line.at(i).unicode();

      if (inRawString) {
        if (c == u')') {
          const QString closeSeq = QLatin1Char(')') + rawDelim + QLatin1Char('"');
          if (i + closeSeq.size() <= len &&
              QStringView(line).mid(i, closeSeq.size()) == closeSeq) {
            inRawString = false;
            rawDelim.clear();
            i += static_cast<int>(closeSeq.size()) - 1;
          }
        }
        continue;
      }

      if (inBlockComment) {
        if (c == u'*' && i + 1 < len && line.at(i + 1) == QLatin1Char('/')) {
          inBlockComment = false;
          if (blockCommentStartLine > 0 && lineNum > blockCommentStartLine) {
            out.append(FoldRegion{blockCommentStartLine, lineNum, 0, FoldRegionKind::Comment});
          }
          blockCommentStartLine = 0;
          ++i;
        }
        continue;
      }

      if (inString) {
        if (c == u'\\') {
          ++i;
        } else if (c == u'"') {
          inString = false;
        }
        continue;
      }

      if (inChar) {
        if (c == u'\\') {
          ++i;
        } else if (c == u'\'') {
          inChar = false;
        }
        continue;
      }

      if (c == u'/' && i + 1 < len) {
        if (line.at(i + 1) == QLatin1Char('/')) break;
        if (line.at(i + 1) == QLatin1Char('*')) {
          inBlockComment = true;
          blockCommentStartLine = lineNum;
          ++i;
          continue;
        }
      }

      // Detect C++11 raw string literal prefix: R"delim(
      if (c == u'R' && i + 1 < len && line.at(i + 1) == QLatin1Char('"')) {
        const bool prevIdent =
            (i > 0) && (line.at(i - 1).isLetterOrNumber() || line.at(i - 1) == QLatin1Char('_'));
        if (!prevIdent) {
          const int openParen = static_cast<int>(line.indexOf(QLatin1Char('('), i + 2));
          if (openParen >= i + 2 && openParen - (i + 2) <= 16) {
            const QString cand = line.mid(i + 2, openParen - (i + 2));
            bool validDelim = true;
            for (qsizetype j = 0; j < cand.size(); ++j) {
              const char16_t dc = cand.at(j).unicode();
              if (QChar::isSpace(dc) || dc == u'\\' || dc == u'(' || dc == u')') {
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

      if (c == u'"') {
        inString = true;
        continue;
      }
      if (c == u'\'') {
        inChar = true;
        continue;
      }

      if (c == u'{') {
        braceStack.append(lineNum);
      } else if (c == u'}') {
        if (!braceStack.isEmpty()) {
          const int startLn = braceStack.takeLast();
          if (lineNum > startLn) {
            out.append(FoldRegion{startLn, lineNum, 0, classifyCppBraceHeader(lines, startLn)});
          }
        }
      }
    }
  }
  flushLineCommentRun();
  return finalizeRegions(std::move(out));
}

QString stripFortranCommentsAndStrings(const QString& line) {
  QString out;
  out.reserve(line.size());
  char16_t quoteChar = u'\0';
  for (int i = 0; i < line.size(); ++i) {
    const char16_t c = line.at(i).unicode();
    if (quoteChar != u'\0') {
      if (c == quoteChar) {
        if (i + 1 < line.size() && line.at(i + 1).unicode() == quoteChar) {
          ++i;
        } else {
          quoteChar = u'\0';
        }
      }
      out.append(QLatin1Char(' '));
      continue;
    }
    if (c == u'\'' || c == u'"') {
      quoteChar = c;
      out.append(QLatin1Char(' '));
      continue;
    }
    if (c == u'!') break;
    out.append(QChar(c));
  }
  return out;
}

enum class FortranBlockKind : uint8_t {
  Any,
  Program,
  Module,
  Subroutine,
  Function,
  Type,
  Interface,
  Do,
  If,
  Select,
};

struct FortranOpenFrame {
  int line = 0;
  FortranBlockKind kind = FortranBlockKind::Any;
};

FoldRegionKind toFoldRegionKind(FortranBlockKind k) noexcept {
  switch (k) {
    case FortranBlockKind::Module:
    case FortranBlockKind::Program:
      return FoldRegionKind::Namespace;
    case FortranBlockKind::Subroutine:
    case FortranBlockKind::Function:
    case FortranBlockKind::Interface:
      return FoldRegionKind::Function;
    case FortranBlockKind::Type:
      return FoldRegionKind::ClassOrStruct;
    case FortranBlockKind::Do:
    case FortranBlockKind::If:
    case FortranBlockKind::Select:
      return FoldRegionKind::ControlFlow;
    case FortranBlockKind::Any:
      return FoldRegionKind::Block;
  }
  return FoldRegionKind::Block;
}

QVector<FoldRegion> parseFortranFoldRegions(const QStringList& lines) {
  static const QRegularExpression labelPrefixRe(
      QStringLiteral("^\\s*(?:[0-9]+\\s+)?(?:[A-Za-z_][A-Za-z0-9_]*\\s*:(?!:)\\s*)?"));
  static const QRegularExpression endRe(
      QStringLiteral("^end(?:\\s*(program|module|subroutine|function|type|interface|do|if|select))?\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression progRe(QStringLiteral("^program\\b"),
                                         QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression modRe(QStringLiteral("^module\\s+(?!procedure\\b)[A-Za-z_]"),
                                        QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression subFnRe(
      QStringLiteral("^(?:(?:pure|elemental|recursive|impure|integer|real|double\\s+precision|logical|character|complex|type\\s*\\([^)]*\\))\\s+)*(subroutine|function)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression typeDefRe(
      QStringLiteral("^type\\b(?!\\s*\\()"), QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression ifaceRe(
      QStringLiteral("^(?:abstract\\s+)?interface\\b"), QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression doRe(QStringLiteral("^do\\b"),
                                       QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression ifThenRe(QStringLiteral("^if\\s*\\(.*\\)\\s*then\\b"),
                                           QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression selectRe(QStringLiteral("^select\\s+(?:case|type|rank)\\b"),
                                           QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression ppIfRe(QStringLiteral("^\\s*#\\s*(?:if|ifdef|ifndef)\\b"));
  static const QRegularExpression ppBranchRe(QStringLiteral("^\\s*#\\s*(?:elif|else)\\b"));
  static const QRegularExpression ppEndifRe(QStringLiteral("^\\s*#\\s*endif\\b"));
  static const QRegularExpression pureCommentRe(QStringLiteral("^\\s*!"));

  QVector<FoldRegion> out;
  QVector<FortranOpenFrame> stack;
  QVector<PpFrame> ppStack;
  int commentRunStart = 0;
  int commentRunEnd = 0;

  auto flushCommentRun = [&]() {
    if (commentRunStart > 0 && commentRunEnd > commentRunStart) {
      out.append(FoldRegion{commentRunStart, commentRunEnd, 0, FoldRegionKind::Comment});
    }
    commentRunStart = 0;
    commentRunEnd = 0;
  };

  auto popMatching = [&](FortranBlockKind expected, int endLine) {
    if (stack.isEmpty()) return;
    int matchIdx = -1;
    if (expected == FortranBlockKind::Any) {
      matchIdx = static_cast<int>(stack.size()) - 1;
    } else {
      for (int i = static_cast<int>(stack.size()) - 1; i >= 0; --i) {
        if (stack.at(i).kind == expected) {
          matchIdx = i;
          break;
        }
      }
    }
    if (matchIdx < 0) return;
    const FortranOpenFrame frame = stack.at(matchIdx);
    stack.remove(matchIdx);
    if (endLine > frame.line) {
      out.append(FoldRegion{frame.line, endLine, 0, toFoldRegionKind(frame.kind)});
    }
  };

  for (int idx = 0; idx < lines.size(); ++idx) {
    const int lineNum = idx + 1;
    const QString& rawLine = lines.at(idx);

    if (pureCommentRe.match(rawLine).hasMatch()) {
      if (commentRunStart == 0) commentRunStart = lineNum;
      commentRunEnd = lineNum;
      continue;
    }
    flushCommentRun();

    if (ppIfRe.match(rawLine).hasMatch()) {
      ppStack.append(PpFrame{lineNum, lineNum});
      continue;
    }
    if (ppBranchRe.match(rawLine).hasMatch()) {
      if (!ppStack.isEmpty()) {
        PpFrame& top = ppStack.back();
        if (top.branchLine != top.openLine && lineNum - 1 > top.branchLine) {
          out.append(FoldRegion{top.branchLine, lineNum - 1, 0, FoldRegionKind::Preprocessor});
        }
        top.branchLine = lineNum;
      }
      continue;
    }
    if (ppEndifRe.match(rawLine).hasMatch()) {
      if (!ppStack.isEmpty()) {
        const PpFrame frame = ppStack.takeLast();
        if (lineNum > frame.openLine) {
          out.append(FoldRegion{frame.openLine, lineNum, 0, FoldRegionKind::Preprocessor});
        }
        if (frame.branchLine != frame.openLine && lineNum > frame.branchLine) {
          out.append(FoldRegion{frame.branchLine, lineNum, 0, FoldRegionKind::Preprocessor});
        }
      }
      continue;
    }

    QString clean = stripFortranCommentsAndStrings(rawLine).trimmed();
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
      else if (kw == QStringLiteral("type")) kind = FortranBlockKind::Type;
      else if (kw == QStringLiteral("interface")) kind = FortranBlockKind::Interface;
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
    } else if (typeDefRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Type});
    } else if (ifaceRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Interface});
    } else if (doRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Do});
    } else if (ifThenRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::If});
    } else if (selectRe.match(clean).hasMatch()) {
      stack.append({lineNum, FortranBlockKind::Select});
    }
  }
  flushCommentRun();
  return finalizeRegions(std::move(out));
}

}  // namespace

FoldLanguage SourceCodeFoldEngine::detectLanguage(const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QStringLiteral("f90") || ext == QStringLiteral("f95") ||
      ext == QStringLiteral("f03") || ext == QStringLiteral("f08") ||
      ext == QStringLiteral("f") || ext == QStringLiteral("for") ||
      ext == QStringLiteral("ftn") || ext == QStringLiteral("fpp")) {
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

QVector<FoldRegion> SourceCodeFoldEngine::parseLspFoldingRangesJson(const QJsonValue& result) {
  if (!result.isArray()) return {};
  const QJsonArray arr = result.toArray();
  QVector<FoldRegion> raw;
  raw.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    if (!v.isObject()) continue;
    const QJsonObject o = v.toObject();
    if (!o.contains(QStringLiteral("startLine")) || !o.contains(QStringLiteral("endLine"))) {
      continue;
    }
    const int start1 = o.value(QStringLiteral("startLine")).toInt(-1) + 1;
    const int end1 = o.value(QStringLiteral("endLine")).toInt(-1) + 1;
    if (start1 <= 0 || end1 <= start1) continue;
    const QString kindStr = o.value(QStringLiteral("kind")).toString().toLower();
    FoldRegionKind kind = FoldRegionKind::Block;
    if (kindStr == QStringLiteral("comment")) kind = FoldRegionKind::Comment;
    else if (kindStr == QStringLiteral("region")) kind = FoldRegionKind::Region;
    else if (kindStr == QStringLiteral("imports")) kind = FoldRegionKind::Imports;
    raw.append(FoldRegion{start1, end1, 0, kind});
  }
  return finalizeRegions(std::move(raw));
}

QVector<FoldRegion> SourceCodeFoldEngine::mergeLspFoldingRanges(
    QVector<FoldRegion> primary,
    const QVector<FoldRegion>& lspFallback) {
  if (lspFallback.isEmpty()) return primary;
  QHash<int, bool> existingStarts;
  existingStarts.reserve(primary.size());
  for (const FoldRegion& r : primary) existingStarts.insert(r.startLine, true);
  for (const FoldRegion& lr : lspFallback) {
    if (lr.startLine > 0 && lr.endLine > lr.startLine && !existingStarts.contains(lr.startLine)) {
      primary.append(lr);
      existingStarts.insert(lr.startLine, true);
    }
  }
  return finalizeRegions(std::move(primary));
}

}  // namespace gridlock::core::utils
