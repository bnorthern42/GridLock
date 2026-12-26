/**
 * @file WorkspaceSecurityGuard.cpp
 * @brief Implementation of POSIX shell quoting, bidi detection, and ANSI/OSC stripping.
 */

#include "WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core::utils {
namespace {

bool isSafePosixBareWord(const QString& token, bool allowEquals) {
  if (token.isEmpty()) return false;
  if (token.startsWith(QLatin1Char('~'))) return false;
  for (qsizetype i = 0; i < token.size(); ++i) {
    const char16_t ch = token.at(i).unicode();
    const bool ok = (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z') ||
                    (ch >= u'0' && ch <= u'9') || ch == u'_' || ch == u'.' || ch == u'/' ||
                    ch == u':' || ch == u'@' || ch == u'+' || ch == u'-' ||
                    (allowEquals && ch == u'=');
    if (!ok) return false;
  }
  return true;
}

bool containsControlChars(const QString& s) {
  for (qsizetype i = 0; i < s.size(); ++i) {
    const char16_t u = s.at(i).unicode();
    if (u < 0x20u || u == 0x7Fu) return true;
  }
  return false;
}

bool isStrictlyInsideDir(const QString& canonPath, const QString& canonRoot) {
  if (canonPath.isEmpty() || canonRoot.isEmpty()) return false;
  if (canonRoot == QLatin1String("/")) return canonPath.size() > 1 && canonPath.startsWith(QLatin1Char('/'));
  return canonPath.startsWith(canonRoot + QLatin1Char('/'));
}

bool isEqualOrInsideDir(const QString& canonPath, const QString& canonRoot) {
  return canonPath == canonRoot || isStrictlyInsideDir(canonPath, canonRoot);
}

QString bidiControlDescription(char32_t cp) {
  switch (cp) {
    case 0x202Au: return QStringLiteral("LRE (Left-to-Right Embedding)");
    case 0x202Bu: return QStringLiteral("RLE (Right-to-Left Embedding)");
    case 0x202Cu: return QStringLiteral("PDF (Pop Directional Formatting)");
    case 0x202Du: return QStringLiteral("LRO (Left-to-Right Override)");
    case 0x202Eu: return QStringLiteral("RLO (Right-to-Left Override)");
    case 0x2066u: return QStringLiteral("LRI (Left-to-Right Isolate)");
    case 0x2067u: return QStringLiteral("RLI (Right-to-Left Isolate)");
    case 0x2068u: return QStringLiteral("FSI (First Strong Isolate)");
    case 0x2069u: return QStringLiteral("PDI (Pop Directional Isolate)");
    default: return QStringLiteral("Bidirectional Control");
  }
}

bool isBidiOverrideOrIsolate(char32_t cp) noexcept {
  return (cp >= 0x202Au && cp <= 0x202Eu) || (cp >= 0x2066u && cp <= 0x2069u);
}

}  // namespace

QString WorkspaceSecurityGuard::shellQuotePosix(const QString& arg) {
  QString out;
  out.reserve(arg.size() + 4);
  out.append(QLatin1Char('\''));
  for (qsizetype i = 0; i < arg.size(); ++i) {
    const char16_t ch = arg.at(i).unicode();
    if (ch == u'\'') {
      out.append(QStringLiteral("'\\''"));
    } else {
      out.append(QChar(ch));
    }
  }
  out.append(QLatin1Char('\''));
  return out;
}

QString WorkspaceSecurityGuard::formatShellCommandPreview(const QString& program, const QStringList& args) {
  QStringList parts;
  parts.reserve(args.size() + 1);
  parts.append(isSafePosixBareWord(program, false) ? program : shellQuotePosix(program));
  for (const QString& a : args) {
    parts.append(isSafePosixBareWord(a, true) ? a : shellQuotePosix(a));
  }
  return parts.join(QLatin1Char(' '));
}

bool WorkspaceSecurityGuard::validatePathWithinWorkspace(const QString& candidatePath,
                                                         const QString& workspaceRoot,
                                                         QString* resolvedPathOut,
                                                         QString* errorOut,
                                                         bool allowDirectory) {
  const QString candTrim = candidatePath.trimmed();
  const QString rootTrim = workspaceRoot.trimmed();
  if (candTrim.isEmpty() || rootTrim.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Path or workspace root is empty.");
    return false;
  }
  if (containsControlChars(candTrim) || containsControlChars(rootTrim)) {
    if (errorOut) *errorOut = QStringLiteral("Path contains invalid control characters.");
    return false;
  }

  const QFileInfo rootFi(rootTrim);
  if (!rootFi.exists() || !rootFi.isDir()) {
    if (errorOut) *errorOut = QStringLiteral("Workspace root directory does not exist: %1").arg(rootTrim);
    return false;
  }
  const QString wsCanon = rootFi.canonicalFilePath();
  if (wsCanon.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Unable to canonicalize workspace root: %1").arg(rootTrim);
    return false;
  }

  const QString rawAbs = QDir::isAbsolutePath(candTrim) ? candTrim : QDir(wsCanon).filePath(candTrim);
  const QString cleanedAbs = QDir::cleanPath(rawAbs);
  const QFileInfo leafFi(cleanedAbs);

  // Reject symlinks whose target escapes workspaceRoot (including dangling symlinks).
  if (leafFi.isSymLink()) {
    const QString symTarget = leafFi.symLinkTarget();
    const QString targetCanon = leafFi.canonicalFilePath();
    if (targetCanon.isEmpty()) {
      const QString resolvedTarget = QDir::cleanPath(
          QDir::isAbsolutePath(symTarget) ? symTarget : QDir(leafFi.absolutePath()).filePath(symTarget));
      if (!isStrictlyInsideDir(resolvedTarget, wsCanon)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Refused path '%1': symlink target escapes workspace '%2'.")
                          .arg(candTrim, wsCanon);
        }
        return false;
      }
    } else if (!isStrictlyInsideDir(targetCanon, wsCanon)) {
      if (errorOut) {
        *errorOut = QStringLiteral("Refused path '%1': symlink resolves outside workspace '%2'.")
                        .arg(candTrim, wsCanon);
      }
      return false;
    }
  }

  if (leafFi.exists()) {
    if (leafFi.isDir() && !allowDirectory) {
      if (errorOut) *errorOut = QStringLiteral("Refused path '%1': target is a directory.").arg(candTrim);
      return false;
    }
    const QString leafCanon = leafFi.canonicalFilePath();
    if (!isStrictlyInsideDir(leafCanon, wsCanon)) {
      if (errorOut) {
        *errorOut = QStringLiteral("Refused path '%1': resolves outside workspace '%2'.")
                        .arg(candTrim, wsCanon);
      }
      return false;
    }
    if (resolvedPathOut) *resolvedPathOut = leafCanon;
    return true;
  }

  // Non-existing leaf: walk upward to the deepest existing ancestor and verify containment.
  QStringList pendingComponents;
  QString probe = cleanedAbs;
  while (true) {
    const QFileInfo pfi(probe);
    if (pfi.exists()) {
      if (!pfi.isDir()) {
        if (errorOut) {
          *errorOut = QStringLiteral("Refused path '%1': ancestor '%2' is not a directory.")
                          .arg(candTrim, probe);
        }
        return false;
      }
      const QString ancestorCanon = pfi.canonicalFilePath();
      if (!isEqualOrInsideDir(ancestorCanon, wsCanon)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Refused path '%1': parent resolves outside workspace '%2'.")
                          .arg(candTrim, wsCanon);
        }
        return false;
      }
      QString rebuilt = ancestorCanon;
      for (const QString& comp : pendingComponents) {
        if (comp.isEmpty() || comp == QLatin1String(".") || comp == QLatin1String("..")) {
          if (errorOut) *errorOut = QStringLiteral("Refused path '%1': invalid traversal component.").arg(candTrim);
          return false;
        }
        rebuilt = QDir(rebuilt).filePath(comp);
      }
      rebuilt = QDir::cleanPath(rebuilt);
      if (!isStrictlyInsideDir(rebuilt, wsCanon)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Refused path '%1': escapes workspace '%2'.").arg(candTrim, wsCanon);
        }
        return false;
      }
      if (resolvedPathOut) *resolvedPathOut = rebuilt;
      return true;
    }
    const QString name = pfi.fileName();
    const QString parent = QDir::cleanPath(pfi.absolutePath());
    if (name.isEmpty() || parent.isEmpty() || parent == probe) {
      if (errorOut) *errorOut = QStringLiteral("Refused path '%1': no existing ancestor inside workspace.").arg(candTrim);
      return false;
    }
    pendingComponents.prepend(name);
    probe = parent;
  }
}

QVector<BidiControlMatch> WorkspaceSecurityGuard::detectBidiControls(QStringView text) {
  QVector<BidiControlMatch> matches;
  int line = 1;
  int col = 0;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const char16_t ch = text.at(i).unicode();
    if (ch == u'\n') {
      ++line;
      col = 0;
      continue;
    }
    const char32_t cp = ch;
    if (isBidiOverrideOrIsolate(cp)) {
      BidiControlMatch m;
      m.line = line;
      m.column = col;
      m.codePoint = cp;
      m.codePointHex = QStringLiteral("U+%1").arg(static_cast<uint>(cp), 4, 16, QLatin1Char('0')).toUpper();
      m.description = bidiControlDescription(cp);
      matches.append(std::move(m));
    }
    ++col;
  }
  return matches;
}

QString WorkspaceSecurityGuard::sanitizeProcessOutput(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  const qsizetype n = raw.size();
  for (qsizetype i = 0; i < n; ++i) {
    const char16_t u = raw.at(i).unicode();
    if (u == 0x1Bu) {
      // Handle ESC sequences: CSI (ESC [), OSC (ESC ]), DCS (ESC P), APC (ESC _), PM (ESC ^), SOS (ESC X).
      if (i + 1 >= n) break;
      const ushort next = raw.at(i + 1).unicode();
      if (next == '[') {
        i += 2;
        while (i < n) {
          const ushort c = raw.at(i).unicode();
          if (c >= 0x40u && c <= 0x7Eu) break;
          ++i;
        }
        continue;
      }
      if (next == ']' || next == 'P' || next == '_' || next == '^' || next == 'X') {
        i += 2;
        while (i < n) {
          const ushort c = raw.at(i).unicode();
          if (c == 0x07u) break;  // BEL terminator
          if (c == 0x1Bu && i + 1 < n && raw.at(i + 1).unicode() == '\\') {
            ++i;  // ST terminator (ESC \)
            break;
          }
          ++i;
        }
        continue;
      }
      // Single-character ESC sequence (e.g. ESC c, ESC M).
      ++i;
      continue;
    }
    if (u < 0x20u && u != '\t' && u != '\n' && u != '\r') {
      continue;
    }
    if (u == 0x7Fu) continue;
    out.append(raw.at(i));
  }
  return out;
}

}  // namespace gridlock::core::utils
