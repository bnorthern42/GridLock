#include "SourcePathMapper.hpp"

#include <QDir>

namespace gridlock::core::utils {

namespace {

bool hasUnsafeMiControlChars(const QString& value) {
  for (qsizetype i = 0; i < value.size(); ++i) {
    const char16_t ch = value.at(i).unicode();
    if (ch == u'\n' || ch == u'\r' || ch == u'\0') {
      return true;
    }
  }
  return false;
}

QString escapeMiQuotedString(const QString& value) {
  QString out;
  out.reserve(value.size() + 8);
  for (qsizetype i = 0; i < value.size(); ++i) {
    const char16_t ch = value.at(i).unicode();
    if (ch == u'\\' || ch == u'"') {
      out.append(QLatin1Char('\\'));
    }
    out.append(QChar(ch));
  }
  return out;
}

}  // namespace

QString SourcePathMapper::normalizePrefix(const QString& prefix) {
  QString p = QDir::fromNativeSeparators(prefix.trimmed());
  while (p.size() > 1 && p.endsWith(QLatin1Char('/'))) {
    p.chop(1);
  }
  return p;
}

QString SourcePathMapper::remapPath(const QString& path,
                                    const std::vector<SourceSubstitution>& rules) {
  if (path.isEmpty() || rules.empty()) {
    return path;
  }

  const QString normPath = QDir::fromNativeSeparators(path);
  qsizetype bestLen = -1;
  QString bestTo;
  QString bestSuffix;

  for (const auto& [rawFrom, rawTo] : rules) {
    const QString from = normalizePrefix(rawFrom);
    const QString to = normalizePrefix(rawTo);
    if (from.isEmpty() || to.isEmpty()) {
      continue;
    }

    if (from == QStringLiteral("/")) {
      if (normPath.startsWith(QLatin1Char('/')) && from.size() > bestLen) {
        bestLen = from.size();
        bestTo = to;
        bestSuffix = normPath.mid(1);
      }
      continue;
    }

    if (normPath == from) {
      if (from.size() > bestLen) {
        bestLen = from.size();
        bestTo = to;
        bestSuffix.clear();
      }
    } else if (normPath.startsWith(from) && normPath.size() > from.size() &&
               normPath.at(from.size()) == QLatin1Char('/')) {
      if (from.size() > bestLen) {
        bestLen = from.size();
        bestTo = to;
        bestSuffix = normPath.mid(from.size() + 1);
      }
    }
  }

  if (bestLen < 0) {
    return path;
  }
  if (bestSuffix.isEmpty()) {
    return bestTo;
  }
  if (bestTo == QStringLiteral("/")) {
    return QLatin1Char('/') + bestSuffix;
  }
  return bestTo + QLatin1Char('/') + bestSuffix;
}

QString SourcePathMapper::formatGdbSubstitutePathMi(const QString& fromPrefix,
                                                    const QString& toPrefix) {
  const QString from = normalizePrefix(fromPrefix);
  const QString to = normalizePrefix(toPrefix);
  if (from.isEmpty() || to.isEmpty() || hasUnsafeMiControlChars(from) ||
      hasUnsafeMiControlChars(to)) {
    return {};
  }
  return QStringLiteral("-gdb-set substitute-path \"%1\" \"%2\"\n")
      .arg(escapeMiQuotedString(from), escapeMiQuotedString(to));
}

QStringList SourcePathMapper::buildGdbSubstitutePathCommands(
    const std::vector<SourceSubstitution>& rules) {
  QStringList cmds;
  cmds.reserve(static_cast<qsizetype>(rules.size()));
  for (const auto& [from, to] : rules) {
    const QString cmd = formatGdbSubstitutePathMi(from, to);
    if (!cmd.isEmpty()) {
      cmds.append(cmd);
    }
  }
  return cmds;
}

}  // namespace gridlock::core::utils
