#include "ClangdConfigGenerator.hpp"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>

namespace gridlock::core {

QString generateCalmClangdYaml(const ClangdCalmConfigOptions& opts) {
  const int v = opts.clangdMajorVersion;
  const bool allowFastCheckFilter = (v == 0 || v >= 15);
  const bool allowBlockAndDefaultArgs = (v == 0 || v >= 16);
  const bool allowTypeNameLimitAndMissingInc = (v == 0 || v >= 17);

  QString yaml;
  yaml.reserve(256);

  if (allowTypeNameLimitAndMissingInc || allowBlockAndDefaultArgs) {
    yaml += QStringLiteral("InlayHints:\n");
    if (allowTypeNameLimitAndMissingInc) {
      const int clampedLimit = std::clamp(opts.inlayTypeNameLimit, 0, 128);
      yaml += QStringLiteral("  TypeNameLimit: %1\n").arg(clampedLimit);
    }
    if (allowBlockAndDefaultArgs) {
      yaml += QStringLiteral("  BlockEnd: %1\n")
                  .arg(opts.inlayBlockEnd ? QStringLiteral("Yes") : QStringLiteral("No"));
      yaml += QStringLiteral("  DefaultArguments: %1\n")
                  .arg(opts.inlayDefaultArguments ? QStringLiteral("Yes") : QStringLiteral("No"));
    }
  }

  if (allowTypeNameLimitAndMissingInc || allowFastCheckFilter) {
    yaml += QStringLiteral("Diagnostics:\n");
    if (allowTypeNameLimitAndMissingInc) {
      yaml += QStringLiteral("  MissingIncludes: None\n");
    }
    if (allowFastCheckFilter) {
      yaml += QStringLiteral("  ClangTidy:\n");
      yaml += QStringLiteral("    FastCheckFilter: Strict\n");
    }
  }

  return yaml;
}

bool writeManagedClangdConfig(const QString& configPath,
                              const ClangdCalmConfigOptions& opts) {
  if (configPath.trimmed().isEmpty()) return false;
  const QFileInfo fi(configPath);
  QDir().mkpath(fi.absolutePath());
  QSaveFile out(configPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    return false;
  }
  const QByteArray bytes = generateCalmClangdYaml(opts).toUtf8();
  if (out.write(bytes) != bytes.size()) {
    out.cancelWriting();
    return false;
  }
  return out.commit();
}

int detectClangdMajorVersion(const QString& clangdBin) {
  if (clangdBin.trimmed().isEmpty()) return 0;
  static QMutex s_mu;
  static QHash<QString, int> s_cache;
  {
    QMutexLocker lk(&s_mu);
    auto it = s_cache.constFind(clangdBin);
    if (it != s_cache.constEnd()) return it.value();
  }

  int major = 0;
  QProcess proc;
  proc.start(clangdBin, {QStringLiteral("--version")});
  if (proc.waitForFinished(1500)) {
    const QString out = QString::fromUtf8(proc.readAllStandardOutput());
    static const QRegularExpression re(QStringLiteral(R"(clangd\s+version\s+(\d+))"));
    const auto m = re.match(out);
    if (m.hasMatch()) {
      major = m.captured(1).toInt();
    }
  } else {
    proc.kill();
    (void)proc.waitForFinished(500);
  }

  QMutexLocker lk(&s_mu);
  s_cache.insert(clangdBin, major);
  return major;
}

bool isInsideCommentOrString(const QString& text, int cursorOffset) {
  const int n = static_cast<int>(text.size());
  const int target = std::clamp(cursorOffset, 0, n);

  enum class State { Code, LineComment, BlockComment, DoubleString, SingleChar };
  State state = State::Code;

  for (int i = 0; i < target; ++i) {
    const QChar c = text.at(i);
    const QChar next = (i + 1 < n) ? text.at(i + 1) : QChar();

    switch (state) {
      case State::Code:
        if (c == QLatin1Char('/') && next == QLatin1Char('/')) {
          state = State::LineComment;
          ++i;
        } else if (c == QLatin1Char('/') && next == QLatin1Char('*')) {
          state = State::BlockComment;
          ++i;
        } else if (c == QLatin1Char('"')) {
          state = State::DoubleString;
        } else if (c == QLatin1Char('\'')) {
          state = State::SingleChar;
        }
        break;

      case State::LineComment:
        if (c == QLatin1Char('\n')) {
          state = State::Code;
        }
        break;

      case State::BlockComment:
        if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
          state = State::Code;
          ++i;
        }
        break;

      case State::DoubleString:
        if (c == QLatin1Char('\\')) {
          if (i + 1 < target) {
            ++i;
          }
        } else if (c == QLatin1Char('"')) {
          state = State::Code;
        }
        break;

      case State::SingleChar:
        if (c == QLatin1Char('\\')) {
          if (i + 1 < target) {
            ++i;
          }
        } else if (c == QLatin1Char('\'')) {
          state = State::Code;
        }
        break;
    }
  }

  return state != State::Code;
}

}  // namespace gridlock::core
