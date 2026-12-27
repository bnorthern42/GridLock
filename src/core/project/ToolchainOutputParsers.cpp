/**
 * @file ToolchainOutputParsers.cpp
 * @brief Output and JSON parsers for `rustup toolchain list`, `cargo metadata`,
 *        `cargo build --message-format=json*`, Odin `-json-errors` (with text fallback),
 *        and `zig build --list-steps`. Performs ZERO subprocess execution.
 */

#include "ToolchainProjectDetector.hpp"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace gridlock::core {

namespace {

QString resolveRelativePath(const QString& rawPath, const QString& baseDir) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed)) return QDir::cleanPath(trimmed);
  if (baseDir.trimmed().isEmpty()) return QDir::cleanPath(trimmed);
  return QDir::cleanPath(QDir(baseDir).filePath(trimmed));
}

DiagnosticSeverity mapRustLevel(const QString& level) {
  const QString low = level.trimmed().toLower();
  if (low == QLatin1String("warning")) return DiagnosticSeverity::Warning;
  if (low == QLatin1String("note") || low == QLatin1String("help")) return DiagnosticSeverity::Note;
  return DiagnosticSeverity::Error;
}

DiagnosticSeverity mapOdinType(const QString& typeStr) {
  const QString low = typeStr.trimmed().toLower();
  if (low.contains(QStringLiteral("warn"))) return DiagnosticSeverity::Warning;
  if (low.contains(QStringLiteral("note")) || low.contains(QStringLiteral("hint"))) return DiagnosticSeverity::Note;
  return DiagnosticSeverity::Error;
}

void appendOdinJsonErrorObj(const QJsonObject& obj,
                            const QString& baseDir,
                            QVector<CompilerDiagnostic>* out) {
  const QJsonObject pos = obj.value(QStringLiteral("pos")).toObject();
  const QString rawFile = pos.value(QStringLiteral("file")).toString();
  const int line = pos.value(QStringLiteral("line")).toInt(0);
  const int col = pos.value(QStringLiteral("column")).toInt(1);
  QStringList msgs;
  const QJsonValue msgsVal = obj.value(QStringLiteral("msgs"));
  if (msgsVal.isArray()) {
    for (const QJsonValue& mv : msgsVal.toArray()) {
      const QString s = mv.toString().trimmed();
      if (!s.isEmpty()) msgs.append(s);
    }
  } else if (msgsVal.isString() && !msgsVal.toString().trimmed().isEmpty()) {
    msgs.append(msgsVal.toString().trimmed());
  } else if (obj.contains(QStringLiteral("message"))) {
    const QString s = obj.value(QStringLiteral("message")).toString().trimmed();
    if (!s.isEmpty()) msgs.append(s);
  }
  if (rawFile.isEmpty() && msgs.isEmpty()) return;
  CompilerDiagnostic d;
  d.filePath = resolveRelativePath(rawFile, baseDir);
  d.line = (std::max)(1, line);
  d.column = (std::max)(1, col);
  d.severity = mapOdinType(obj.value(QStringLiteral("type")).toString(QStringLiteral("error")));
  d.message = msgs.isEmpty() ? QStringLiteral("Odin compiler error") : msgs.join(QStringLiteral(" | "));
  out->append(d);
}

}  // namespace

QVector<RustupToolchainInfo> ToolchainProjectDetector::parseRustupToolchainList(const QString& stdoutText) {
  QVector<RustupToolchainInfo> out;
  const QStringList lines = stdoutText.split(QLatin1Char('\n'));
  for (const QString& raw : lines) {
    const QString ln = raw.trimmed();
    if (ln.isEmpty() || ln.startsWith(QStringLiteral("no installed toolchains"), Qt::CaseInsensitive)) {
      continue;
    }
    RustupToolchainInfo tc;
    const int parenIdx = ln.indexOf(QLatin1Char('('));
    if (parenIdx > 0) {
      tc.name = ln.left(parenIdx).trimmed();
      const int closeIdx = ln.lastIndexOf(QLatin1Char(')'));
      const QString note = (closeIdx > parenIdx) ? ln.mid(parenIdx + 1, closeIdx - parenIdx - 1).trimmed()
                                                 : ln.mid(parenIdx + 1).trimmed();
      tc.activeReason = note;
      const QString low = note.toLower();
      tc.isDefault = low.contains(QStringLiteral("default"));
      tc.isActive = low.contains(QStringLiteral("active")) || low.contains(QStringLiteral("override")) || tc.isDefault;
      tc.isLinked = low.contains(QStringLiteral("linked"));
    } else {
      const QStringList parts = ln.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
      if (parts.isEmpty()) continue;
      tc.name = parts.first();
      if (parts.size() > 1) {
        const QString tail = parts.mid(1).join(QLatin1Char(' ')).toLower();
        tc.activeReason = parts.mid(1).join(QLatin1Char(' '));
        tc.isDefault = tail.contains(QStringLiteral("default"));
        tc.isActive = tail.contains(QStringLiteral("active")) || tail.contains(QStringLiteral("override")) || tc.isDefault;
        tc.isLinked = tail.contains(QStringLiteral("linked"));
      }
    }
    if (!tc.isLinked && !tc.name.contains(QLatin1Char('-'))) {
      tc.isLinked = true;
    }
    if (!tc.name.isEmpty()) out.append(tc);
  }
  return out;
}

CargoMetadataResult ToolchainProjectDetector::parseCargoMetadataJson(const QString& jsonText) {
  CargoMetadataResult res;
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(jsonText.toUtf8(), &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) {
    res.errorMessage = err.error != QJsonParseError::NoError ? err.errorString()
                                                             : QStringLiteral("Invalid cargo metadata JSON");
    return res;
  }
  const QJsonObject root = doc.object();
  res.workspaceRoot = QDir::cleanPath(root.value(QStringLiteral("workspace_root")).toString());
  res.targetDirectory = QDir::cleanPath(root.value(QStringLiteral("target_directory")).toString());
  const QJsonArray pkgs = root.value(QStringLiteral("packages")).toArray();
  for (const QJsonValue& pv : pkgs) {
    const QJsonObject po = pv.toObject();
    const QString pkgName = po.value(QStringLiteral("name")).toString().trimmed();
    if (!pkgName.isEmpty() && !res.packages.contains(pkgName)) res.packages.append(pkgName);
    const QJsonArray tgts = po.value(QStringLiteral("targets")).toArray();
    for (const QJsonValue& tv : tgts) {
      const QJsonObject to = tv.toObject();
      CargoTargetInfo t;
      t.packageName = pkgName;
      t.name = to.value(QStringLiteral("name")).toString().trimmed();
      t.srcPath = QDir::cleanPath(to.value(QStringLiteral("src_path")).toString());
      const QJsonArray kinds = to.value(QStringLiteral("kind")).toArray();
      if (!kinds.isEmpty()) t.kind = kinds.first().toString().trimmed();
      if (!t.name.isEmpty()) res.targets.append(t);
    }
  }
  res.ok = true;
  return res;
}

bool ToolchainProjectDetector::parseCargoBuildJsonLine(const QString& line,
                                                    CargoBuildArtifact* artifactOut,
                                                    QVector<CompilerDiagnostic>* diagsOut,
                                                    const QString& baseDir) {
  const QString trimmed = line.trimmed();
  if (!trimmed.startsWith(QLatin1Char('{')) || !trimmed.endsWith(QLatin1Char('}'))) return false;
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
  const QJsonObject root = doc.object();
  const QString reason = root.value(QStringLiteral("reason")).toString();
  if (reason.isEmpty()) return false;

  if (reason == QLatin1String("compiler-artifact")) {
    if (artifactOut) {
      CargoBuildArtifact art;
      const QJsonObject tgt = root.value(QStringLiteral("target")).toObject();
      art.targetName = tgt.value(QStringLiteral("name")).toString();
      for (const QJsonValue& kv : tgt.value(QStringLiteral("kind")).toArray()) {
        art.targetKinds.append(kv.toString());
      }
      art.executablePath = root.value(QStringLiteral("executable")).toString().trimmed();
      art.isTest = root.value(QStringLiteral("profile")).toObject().value(QStringLiteral("test")).toBool(false);
      art.fresh = root.value(QStringLiteral("fresh")).toBool(false);
      art.packageName = root.value(QStringLiteral("package_id")).toString();
      *artifactOut = art;
    }
    return true;
  }

  if (reason == QLatin1String("compiler-message")) {
    if (diagsOut) {
      const QJsonObject msg = root.value(QStringLiteral("message")).toObject();
      const QString level = msg.value(QStringLiteral("level")).toString();
      const QString text = msg.value(QStringLiteral("message")).toString().trimmed();
      const QJsonArray spans = msg.value(QStringLiteral("spans")).toArray();
      const DiagnosticSeverity sev = mapRustLevel(level);
      bool addedSpan = false;
      for (const QJsonValue& sv : spans) {
        const QJsonObject so = sv.toObject();
        if (!so.value(QStringLiteral("is_primary")).toBool(false)) continue;
        CompilerDiagnostic d;
        d.filePath = resolveRelativePath(so.value(QStringLiteral("file_name")).toString(), baseDir);
        d.line = (std::max)(1, so.value(QStringLiteral("line_start")).toInt(1));
        d.column = (std::max)(1, so.value(QStringLiteral("column_start")).toInt(1));
        d.severity = sev;
        const QString label = so.value(QStringLiteral("label")).toString().trimmed();
        d.message = (!label.isEmpty() && label != text) ? QStringLiteral("%1 (%2)").arg(text, label) : text;
        diagsOut->append(d);
        addedSpan = true;
      }
      if (!addedSpan && !spans.isEmpty()) {
        const QJsonObject so = spans.first().toObject();
        CompilerDiagnostic d;
        d.filePath = resolveRelativePath(so.value(QStringLiteral("file_name")).toString(), baseDir);
        d.line = (std::max)(1, so.value(QStringLiteral("line_start")).toInt(1));
        d.column = (std::max)(1, so.value(QStringLiteral("column_start")).toInt(1));
        d.severity = sev;
        d.message = text;
        diagsOut->append(d);
        addedSpan = true;
      }
      if (!addedSpan && !text.isEmpty() && sev != DiagnosticSeverity::Note) {
        CompilerDiagnostic d;
        d.line = 1;
        d.column = 1;
        d.severity = sev;
        d.message = text;
        diagsOut->append(d);
      }
    }
    return true;
  }
  return reason == QLatin1String("build-finished") || reason == QLatin1String("build-script-executed");
}

CargoJsonParseResult ToolchainProjectDetector::parseCargoBuildJsonOutput(const QString& text, const QString& baseDir) {
  CargoJsonParseResult out;
  const QStringList lines = text.split(QLatin1Char('\n'));
  for (const QString& ln : lines) {
    CargoBuildArtifact art;
    if (parseCargoBuildJsonLine(ln, &art, &out.diagnostics, baseDir)) {
      if (!art.targetName.isEmpty() || !art.executablePath.isEmpty()) {
        out.artifacts.append(art);
        if (!art.executablePath.isEmpty()) out.lastExecutablePath = art.executablePath;
      }
    }
  }
  return out;
}

QVector<CompilerDiagnostic> ToolchainProjectDetector::parseOdinDiagnostics(const QString& stderrText,
                                                                        const QString& baseDir) {
  QVector<CompilerDiagnostic> out;
  const QString trimmed = stderrText.trimmed();
  if (trimmed.isEmpty()) return out;

  // 1. Parse whole stderr as Odin `-json-errors` JSON object (`{ "error_count": N, "errors": [...] }`).
  {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject root = doc.object();
      if (root.value(QStringLiteral("errors")).isArray()) {
        for (const QJsonValue& ev : root.value(QStringLiteral("errors")).toArray()) {
          if (ev.isObject()) appendOdinJsonErrorObj(ev.toObject(), baseDir, &out);
        }
        return out;
      }
      if (root.contains(QStringLiteral("pos"))) {
        appendOdinJsonErrorObj(root, baseDir, &out);
        return out;
      }
    }
  }

  // 2. Fallback to line-delimited JSON or standard Odin `file(line:col) Error: msg` lines.
  static const QRegularExpression kOdinTextRe(
      QStringLiteral("^(.+?)\\((\\d+):(\\d+)\\)\\s*(?:Syntax\\s+)?(Error|Warning|Note|Hint):\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  for (const QString& rawLine : stderrText.split(QLatin1Char('\n'))) {
    const QString ln = rawLine.trimmed();
    if (ln.isEmpty()) continue;
    if (ln.startsWith(QLatin1Char('{')) && ln.endsWith(QLatin1Char('}'))) {
      QJsonParseError err{};
      const QJsonDocument doc = QJsonDocument::fromJson(ln.toUtf8(), &err);
      if (err.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.value(QStringLiteral("errors")).isArray()) {
          for (const QJsonValue& ev : obj.value(QStringLiteral("errors")).toArray()) {
            if (ev.isObject()) appendOdinJsonErrorObj(ev.toObject(), baseDir, &out);
          }
          continue;
        }
        if (obj.contains(QStringLiteral("pos"))) {
          appendOdinJsonErrorObj(obj, baseDir, &out);
          continue;
        }
      }
    }
    if (const auto m = kOdinTextRe.match(ln); m.hasMatch()) {
      CompilerDiagnostic d;
      d.filePath = resolveRelativePath(m.captured(1), baseDir);
      d.line = m.captured(2).toInt();
      d.column = m.captured(3).toInt();
      d.severity = mapOdinType(m.captured(4));
      d.message = m.captured(5).trimmed();
      out.append(d);
    }
  }
  return out;
}

QVector<ZigBuildStepInfo> ToolchainProjectDetector::parseZigListSteps(const QString& stdoutText) {
  static const QRegularExpression kAnsiRe(QStringLiteral("\x1B\\[[0-9;?]*[ -/]*[@-~]"));
  static const QRegularExpression kStepRe(
      QStringLiteral("^\\s{2,}([A-Za-z0-9_.:-]+)(?:\\s+\\(default\\))?(?:\\s{2,}(.+))?$"));
  QVector<ZigBuildStepInfo> out;
  QSet<QString> seen;
  for (QString raw : stdoutText.split(QLatin1Char('\n'))) {
    if (raw.contains(QLatin1Char('\x1B'))) raw.remove(kAnsiRe);
    if (raw.contains(QLatin1Char('\r'))) raw = raw.section(QLatin1Char('\r'), -1);
    const auto m = kStepRe.match(raw);
    if (!m.hasMatch()) continue;
    const QString name = m.captured(1).trimmed();
    if (name.isEmpty() || seen.contains(name)) continue;
    seen.insert(name);
    ZigBuildStepInfo step;
    step.name = name;
    step.isDefault = raw.contains(QStringLiteral("(default)"));
    step.description = m.captured(2).trimmed();
    out.append(step);
  }
  return out;
}

}  // namespace gridlock::core
