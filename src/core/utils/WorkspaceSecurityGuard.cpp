/**
 * @file WorkspaceSecurityGuard.cpp
 * @brief Implementation of path-containment checks, POSIX shell quoting, bidi detection, and ANSI/OSC stripping.
 */

#include "WorkspaceSecurityGuard.hpp"

#include <QDir>
#include <QFileInfo>

namespace gridlock::core::utils {
namespace {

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

bool isPathWithinRoot(const QString& canonRoot, const QString& candidate) {
  if (canonRoot.isEmpty() || candidate.isEmpty()) return false;
  if (candidate == canonRoot) return true;
  if (canonRoot == QStringLiteral("/")) return candidate.startsWith(QLatin1Char('/'));
  return candidate.startsWith(canonRoot + QLatin1Char('/'));
}

}  // namespace

ContainedPathResult WorkspaceSecurityGuard::resolveContainedPath(const QString& rootDir,
                                                                 const QString& candidatePath) {
  ContainedPathResult res;
  if (rootDir.trimmed().isEmpty() || candidatePath.trimmed().isEmpty()) {
    res.errorMessage = QStringLiteral("Root directory and candidate path must be non-empty.");
    return res;
  }
  if (candidatePath.contains(QChar('\0'))) {
    res.errorMessage = QStringLiteral("Path contains embedded NUL character.");
    return res;
  }

  const QFileInfo rootInfo(rootDir);
  const QString canonRoot = rootInfo.canonicalFilePath();
  if (canonRoot.isEmpty() || !rootInfo.isDir()) {
    res.errorMessage = QStringLiteral("Workspace root directory does not exist or is not a directory.");
    return res;
  }

  // Normalize Windows-style backslashes so mixed-separator `..\\..` traversal is caught on POSIX too.
  QString normCand = candidatePath;
  normCand.replace(QLatin1Char('\\'), QLatin1Char('/'));

  const QString joined = QDir::isAbsolutePath(normCand)
                             ? QDir::cleanPath(normCand)
                             : QDir::cleanPath(QDir(canonRoot).filePath(normCand));

  const QFileInfo targetInfo(joined);
  QString resolved;
  if (targetInfo.exists()) {
    resolved = targetInfo.canonicalFilePath();
    if (resolved.isEmpty()) {
      res.errorMessage = QStringLiteral("Unable to canonicalize path (possible symlink loop).");
      return res;
    }
  } else if (targetInfo.isSymLink()) {
    res.errorMessage = QStringLiteral("Refused broken symbolic link outside verified root.");
    return res;
  } else {
    // Target does not exist yet: canonicalize deepest existing ancestor and re-append clean relative tail.
    QStringList tailParts;
    QString probe = joined;
    while (!probe.isEmpty() && !QFileInfo::exists(probe)) {
      const QFileInfo pi(probe);
      const QString name = pi.fileName();
      const QString parent = pi.path();
      if (name.isEmpty() || parent == probe) break;
      if (name == QStringLiteral("..")) {
        res.errorMessage = QStringLiteral("Path traversal outside workspace root rejected.");
        return res;
      }
      tailParts.prepend(name);
      probe = parent;
    }
    const QString canonAncestor = QFileInfo(probe).canonicalFilePath();
    if (canonAncestor.isEmpty()) {
      res.errorMessage = QStringLiteral("Target ancestor cannot be canonicalized.");
      return res;
    }
    resolved = tailParts.isEmpty() ? canonAncestor : QDir::cleanPath(QDir(canonAncestor).filePath(tailParts.join(QLatin1Char('/'))));
  }

  if (!isPathWithinRoot(canonRoot, resolved)) {
    res.errorMessage = QStringLiteral("Path '%1' escapes root boundary '%2'.").arg(candidatePath, canonRoot);
    return res;
  }

  res.valid = true;
  res.canonicalPath = resolved;
  return res;
}

QString WorkspaceSecurityGuard::shellQuotePosix(const QString& arg) {
  QString out;
  out.reserve(arg.size() + 4);
  out.append(QLatin1Char('\''));
  for (const QChar ch : arg) {
    if (ch == QLatin1Char('\'')) {
      out.append(QStringLiteral("'\\''"));
    } else {
      out.append(ch);
    }
  }
  out.append(QLatin1Char('\''));
  return out;
}

QVector<BidiControlMatch> WorkspaceSecurityGuard::detectBidiControls(QStringView text) {
  QVector<BidiControlMatch> matches;
  int line = 1;
  int col = 0;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (ch == QLatin1Char('\n')) {
      ++line;
      col = 0;
      continue;
    }
    const char32_t cp = ch.unicode();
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
    const QChar ch = raw.at(i);
    const ushort u = ch.unicode();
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
    out.append(ch);
  }
  return out;
}

}  // namespace gridlock::core::utils
