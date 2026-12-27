/**
 * @file ExecutionTargetSecurity.cpp
 * @brief Validation and argv-only tokenization helpers for Container, LXD/LXC, and Remote targets.
 */

#include "ExecutionTargetSecurity.hpp"

#include <QRegularExpression>

namespace gridlock::core::execution {
namespace {

bool containsControlChars(const QString& s) {
  for (const QChar c : s) {
    const ushort u = c.unicode();
    if (u < 0x20u || u == 0x7Fu) return true;
  }
  return false;
}

bool containsShellMetaChars(const QString& s) {
  static const QString kMeta = QStringLiteral(";|&`$<>()\n\r");
  for (const QChar c : s) {
    if (kMeta.contains(c)) return true;
  }
  return false;
}

}  // namespace

bool validateSafeToken(const QString& value,
                       const QString& fieldName,
                       bool allowColonSlashDot,
                       QString* outError) {
  const QString v = value.trimmed();
  if (v.isEmpty()) {
    if (outError) *outError = QStringLiteral("%1 cannot be empty.").arg(fieldName);
    return false;
  }
  if (v.startsWith(QLatin1Char('-'))) {
    if (outError) {
      *outError = QStringLiteral("%1 must not start with '-' (option injection rejected).").arg(fieldName);
    }
    return false;
  }
  if (containsControlChars(v) || containsShellMetaChars(v)) {
    if (outError) {
      *outError = QStringLiteral("%1 contains invalid control or shell metacharacters.").arg(fieldName);
    }
    return false;
  }
  for (const QChar c : v) {
    if (c.isSpace()) {
      if (outError) *outError = QStringLiteral("%1 must not contain whitespace.").arg(fieldName);
      return false;
    }
  }
  static const QRegularExpression kStrictRx(QStringLiteral("^[A-Za-z0-9._@-]+$"));
  static const QRegularExpression kImageRx(QStringLiteral("^[A-Za-z0-9._/:@+-]+$"));
  const QRegularExpression& rx = allowColonSlashDot ? kImageRx : kStrictRx;
  if (!rx.match(v).hasMatch()) {
    if (outError) *outError = QStringLiteral("%1 contains unsupported characters: '%2'.").arg(fieldName, v);
    return false;
  }
  return true;
}

bool validateSafePathArg(const QString& value,
                         const QString& fieldName,
                         bool rejectLeadingDash,
                         QString* outError) {
  const QString v = value.trimmed();
  if (v.isEmpty()) {
    if (outError) *outError = QStringLiteral("%1 cannot be empty.").arg(fieldName);
    return false;
  }
  if (rejectLeadingDash && v.startsWith(QLatin1Char('-'))) {
    if (outError) {
      *outError = QStringLiteral("%1 must not start with '-'.").arg(fieldName);
    }
    return false;
  }
  if (containsControlChars(v) || containsShellMetaChars(v)) {
    if (outError) {
      *outError = QStringLiteral("%1 contains forbidden control or shell metacharacters.").arg(fieldName);
    }
    return false;
  }
  return true;
}

bool validatePortMapping(const QString& mapping, QString* outError) {
  const QString v = mapping.trimmed();
  if (v.isEmpty()) return true;
  if (v.startsWith(QLatin1Char('-')) || containsControlChars(v) || containsShellMetaChars(v)) {
    if (outError) *outError = QStringLiteral("Invalid port mapping: '%1'.").arg(v);
    return false;
  }
  static const QRegularExpression kPortRx(
      QStringLiteral("^([0-9A-Za-z.:\\[\\]]+:)?[0-9]{1,5}(:[0-9]{1,5})?(/(tcp|udp))?$"));
  if (!kPortRx.match(v).hasMatch()) {
    if (outError) *outError = QStringLiteral("Invalid port mapping syntax: '%1'.").arg(v);
    return false;
  }
  return true;
}

bool validateUserSpec(const QString& spec, QString* outError) {
  const QString v = spec.trimmed();
  if (v.isEmpty()) return true;
  if (v.startsWith(QLatin1Char('-'))) {
    if (outError) *outError = QStringLiteral("User/UID specification must not start with '-'.");
    return false;
  }
  static const QRegularExpression kUserRx(QStringLiteral("^[A-Za-z0-9._-]+(:[A-Za-z0-9._-]+)?$"));
  if (!kUserRx.match(v).hasMatch()) {
    if (outError) *outError = QStringLiteral("Invalid user/UID specification: '%1'.").arg(v);
    return false;
  }
  return true;
}

bool parseSafeArgvTokens(const QString& raw,
                         QStringList* outTokens,
                         bool rejectShellMetachars,
                         QString* outError) {
  if (!outTokens) return false;
  outTokens->clear();
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return true;
  if (containsControlChars(trimmed)) {
    if (outError) *outError = QStringLiteral("Arguments contain forbidden control characters.");
    return false;
  }

  QString current;
  bool inSingle = false;
  bool inDouble = false;
  bool hasToken = false;

  for (int i = 0; i < trimmed.size(); ++i) {
    const QChar c = trimmed.at(i);
    if (!inSingle && !inDouble) {
      if (c.isSpace()) {
        if (hasToken) {
          outTokens->append(current);
          current.clear();
          hasToken = false;
        }
        continue;
      }
      if (rejectShellMetachars && containsShellMetaChars(QString(c))) {
        if (outError) {
          *outError = QStringLiteral("Shell metacharacter '%1' is not permitted in argv arguments.").arg(c);
        }
        outTokens->clear();
        return false;
      }
      if (c == QLatin1Char('\'')) {
        inSingle = true;
        hasToken = true;
        continue;
      }
      if (c == QLatin1Char('"')) {
        inDouble = true;
        hasToken = true;
        continue;
      }
      if (c == QLatin1Char('\\') && i + 1 < trimmed.size()) {
        current.append(trimmed.at(++i));
        hasToken = true;
        continue;
      }
      current.append(c);
      hasToken = true;
    } else if (inSingle) {
      if (c == QLatin1Char('\'')) {
        inSingle = false;
      } else {
        current.append(c);
      }
    } else {
      if (c == QLatin1Char('"')) {
        inDouble = false;
      } else if (c == QLatin1Char('\\') && i + 1 < trimmed.size()) {
        current.append(trimmed.at(++i));
      } else {
        if (rejectShellMetachars && (c == QLatin1Char('`') || c == QLatin1Char('$'))) {
          if (outError) {
            *outError = QStringLiteral("Shell expansion character '%1' is not permitted.").arg(c);
          }
          outTokens->clear();
          return false;
        }
        current.append(c);
      }
    }
  }

  if (inSingle || inDouble) {
    if (outError) *outError = QStringLiteral("Unbalanced quotes in arguments.");
    outTokens->clear();
    return false;
  }
  if (hasToken) outTokens->append(current);
  return true;
}

bool isForbiddenCredentialKey(const QString& key) {
  const QString k = key.trimmed().toLower();
  return k.contains(QStringLiteral("password")) ||
         k.contains(QStringLiteral("passphrase")) ||
         k.contains(QStringLiteral("private_key")) ||
         k.contains(QStringLiteral("secret"));
}

}  // namespace gridlock::core::execution
