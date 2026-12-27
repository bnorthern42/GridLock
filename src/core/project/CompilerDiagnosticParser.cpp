/**
 * @file CompilerDiagnosticParser.cpp
 * @brief Streaming parser for GCC, Clang, GNU as, GFortran, Intel ifx, NVIDIA nvfortran, CMake, and linker diagnostics.
 */

#include "BuildProfileManager.hpp"
#include "ToolchainProjectDetector.hpp"
#include "../plugins/PluginLanguagePackStores.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <utility>

namespace gridlock::core {

namespace {

bool isBenignBuildLine(const QString& line) {
  static const QRegularExpression kNinjaProgress(QStringLiteral("^\\[\\s*\\d+\\s*/\\s*\\d+\\s*\\]\\s+"));
  static const QRegularExpression kMakePercent(QStringLiteral("^\\[\\s*\\d+%\\]\\s+"));
  return kNinjaProgress.match(line).hasMatch() || kMakePercent.match(line).hasMatch() ||
         line.startsWith(QStringLiteral("ninja: Entering directory")) ||
         line.startsWith(QStringLiteral("ninja: no work to do")) ||
         line.startsWith(QStringLiteral("Scanning dependencies")) ||
         line.startsWith(QStringLiteral("make[")) ||
         line.startsWith(QStringLiteral("-- "));
}

}  // namespace

CompilerDiagnosticParser::CompilerDiagnosticParser(QString baseDirectory)
    : m_baseDirectory(std::move(baseDirectory)) {}

void CompilerDiagnosticParser::setBaseDirectory(const QString& baseDirectory) {
  m_baseDirectory = baseDirectory;
}

void CompilerDiagnosticParser::clear() {
  m_directoryStack.clear();
  m_pendingRemainder.clear();
  m_diagnostics.clear();
  m_seenDiagnostics.clear();
  m_builtExecutables.clear();
  m_inJsonBlock = false;
  m_jsonBraceDepth = 0;
  m_jsonBuffer.clear();
  m_hasPendingRustDiag = false;
  m_pendingRustMessage.clear();
  m_hasPendingFortranLoc = false;
  m_hasPendingCmakeLoc = false;
}

void CompilerDiagnosticParser::feedChunk(const QString& chunk) {
  if (chunk.isEmpty()) return;
  m_pendingRemainder.append(chunk);
  int nl = -1;
  while ((nl = m_pendingRemainder.indexOf(QLatin1Char('\n'))) >= 0) {
    QString line = m_pendingRemainder.left(nl);
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    m_pendingRemainder.remove(0, nl + 1);
    feedLine(line);
  }
}

void CompilerDiagnosticParser::flush() {
  if (!m_pendingRemainder.isEmpty()) {
    QString line = std::move(m_pendingRemainder);
    m_pendingRemainder.clear();
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    feedLine(line);
  }
  if (m_inJsonBlock && !m_jsonBuffer.trimmed().isEmpty()) {
    const auto odinDiags = ToolchainProjectDetector::parseOdinDiagnostics(m_jsonBuffer, m_baseDirectory);
    for (const auto& d : odinDiags) appendDiagnostic(d);
    m_inJsonBlock = false;
    m_jsonBraceDepth = 0;
    m_jsonBuffer.clear();
  }
  m_hasPendingRustDiag = false;
  m_pendingRustMessage.clear();
  m_hasPendingFortranLoc = false;
  m_hasPendingCmakeLoc = false;
}

QString CompilerDiagnosticParser::resolveDiagnosticPath(const QString& rawPath) const {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed)) {
    return QDir::cleanPath(trimmed);
  }
  if (!m_directoryStack.isEmpty()) {
    const QString stackCand = QDir::cleanPath(QDir(m_directoryStack.last()).filePath(trimmed));
    if (QFileInfo::exists(stackCand) || m_baseDirectory.isEmpty() ||
        !QFileInfo::exists(QDir(m_baseDirectory).filePath(trimmed))) {
      return stackCand;
    }
  }
  if (m_baseDirectory.isEmpty()) {
    return QDir::cleanPath(trimmed);
  }
  const QString cand = QDir(m_baseDirectory).filePath(trimmed);
  if (QFileInfo::exists(cand)) return QDir::cleanPath(cand);
  return QDir::cleanPath(trimmed);
}

void CompilerDiagnosticParser::appendDiagnostic(const CompilerDiagnostic& diag) {
  if (static_cast<size_t>(m_diagnostics.size()) >= plugins::kMaxTotalParsedDiagnostics) {
    return;
  }
  const QString key = QStringLiteral("%1\x1F%2\x1F%3\x1F%4\x1F%5\x1F%6")
                          .arg(diag.filePath)
                          .arg(diag.line)
                          .arg(diag.column)
                          .arg(static_cast<int>(diag.severity))
                          .arg(diag.code)
                          .arg(diag.message);
  if (m_seenDiagnostics.contains(key)) return;
  m_seenDiagnostics.insert(key);
  m_diagnostics.append(diag);
}

void CompilerDiagnosticParser::feedLine(const QString& rawLine) {
  static const QRegularExpression kAnsiEscape(QStringLiteral("\x1B\\[[0-9;?]*[ -/]*[@-~]"));
  QString cleaned = rawLine;
  if (cleaned.contains(QLatin1Char('\x1B'))) {
    cleaned.remove(kAnsiEscape);
  }
  const QString line = cleaned.trimmed();
  if (line.isEmpty()) return;

  // Track GNU Make `-w` (`--print-directory`) directory enter/leave stack before filtering benign make lines.
  static const QRegularExpression kMakeEnterRe(
      QStringLiteral("^(?:[^\\s:]+/)?g?make(?:\\[\\d+\\])?:\\s+Entering directory\\s+[`'](.+)'\\s*$"));
  if (const auto enterMatch = kMakeEnterRe.match(line); enterMatch.hasMatch()) {
    const QString entered = QDir::cleanPath(enterMatch.captured(1).trimmed());
    if (!entered.isEmpty()) m_directoryStack.append(entered);
    return;
  }
  static const QRegularExpression kMakeLeaveRe(
      QStringLiteral("^(?:[^\\s:]+/)?g?make(?:\\[\\d+\\])?:\\s+Leaving directory\\s+[`'](.+)'\\s*$"));
  if (const auto leaveMatch = kMakeLeaveRe.match(line); leaveMatch.hasMatch()) {
    const QString left = QDir::cleanPath(leaveMatch.captured(1).trimmed());
    if (!m_directoryStack.isEmpty()) {
      if (m_directoryStack.last() == left) {
        m_directoryStack.removeLast();
      } else if (const int idx = m_directoryStack.lastIndexOf(left); idx >= 0) {
        m_directoryStack.removeAt(idx);
      } else {
        m_directoryStack.removeLast();
      }
    }
    return;
  }

  if (isBenignBuildLine(line)) return;

  // 0a. Multi-line JSON block accumulation (e.g. Odin `-json-errors` pretty-printed stderr).
  auto updateBraceDelta = [](const QString& s) -> int {
    int delta = 0;
    bool inStr = false;
    bool escaped = false;
    for (const QChar ch : s) {
      if (inStr) {
        if (escaped) {
          escaped = false;
        } else if (ch == QLatin1Char('\\')) {
          escaped = true;
        } else if (ch == QLatin1Char('"')) {
          inStr = false;
        }
        continue;
      }
      if (ch == QLatin1Char('"')) inStr = true;
      else if (ch == QLatin1Char('{')) ++delta;
      else if (ch == QLatin1Char('}')) --delta;
    }
    return delta;
  };
  if (m_inJsonBlock) {
    m_jsonBuffer.append(line);
    m_jsonBuffer.append(QLatin1Char('\n'));
    m_jsonBraceDepth += updateBraceDelta(line);
    if (m_jsonBraceDepth <= 0 || m_jsonBuffer.size() > 1024 * 1024) {
      const QString payload = std::move(m_jsonBuffer);
      m_inJsonBlock = false;
      m_jsonBraceDepth = 0;
      m_jsonBuffer.clear();
      const auto odinDiags = ToolchainProjectDetector::parseOdinDiagnostics(payload, m_baseDirectory);
      for (const auto& d : odinDiags) appendDiagnostic(d);
    }
    return;
  }

  // 0a. Plugin-registered ABI v2.2 diagnostic parsers (only when no multi-line built-in block is active).
  if (!m_inJsonBlock && !m_hasPendingRustDiag && !m_hasPendingCmakeLoc && !m_hasPendingFortranLoc) {
    QVector<plugins::PluginParsedDiagnostic> pluginDiags;
    const QString activeDir = !m_directoryStack.isEmpty() ? m_directoryStack.last() : m_baseDirectory;
    if (plugins::PluginDiagnosticParserStore::instance().parseLine(line, activeDir, pluginDiags)) {
      for (const auto& pd : pluginDiags) {
        CompilerDiagnostic d;
        d.filePath = pd.filePath;
        d.line = pd.line;
        d.column = pd.column;
        switch (pd.severity) {
          case plugins::PluginDiagSeverity::Warning:
            d.severity = DiagnosticSeverity::Warning;
            break;
          case plugins::PluginDiagSeverity::Note:
          case plugins::PluginDiagSeverity::Info:
            d.severity = DiagnosticSeverity::Note;
            break;
          case plugins::PluginDiagSeverity::Error:
          default:
            d.severity = DiagnosticSeverity::Error;
            break;
        }
        d.code = pd.code;
        d.message = pd.message;
        appendDiagnostic(d);
      }
      return;
    }
  }

  // 0b. Single-line Cargo JSON (`--message-format=json*`) or Odin JSON error object.
  if (line.startsWith(QLatin1Char('{'))) {
    if (line.endsWith(QLatin1Char('}'))) {
      CargoBuildArtifact art;
      QVector<CompilerDiagnostic> cargoDiags;
      if (ToolchainProjectDetector::parseCargoBuildJsonLine(line, &art, &cargoDiags, m_baseDirectory)) {
        if (!art.executablePath.isEmpty() && !m_builtExecutables.contains(art.executablePath)) {
          m_builtExecutables.append(art.executablePath);
        }
        for (const auto& d : cargoDiags) appendDiagnostic(d);
        return;
      }
      const auto odinDiags = ToolchainProjectDetector::parseOdinDiagnostics(line, m_baseDirectory);
      if (!odinDiags.isEmpty()) {
        for (const auto& d : odinDiags) appendDiagnostic(d);
        return;
      }
    } else {
      const int delta = updateBraceDelta(line);
      if (delta > 0) {
        m_inJsonBlock = true;
        m_jsonBraceDepth = delta;
        m_jsonBuffer = line + QLatin1Char('\n');
        return;
      }
    }
  }

  // 0c. Plain-text Rustc diagnostics: `error[E0425]: ...` followed by `--> src/main.rs:12:5`.
  if (m_hasPendingRustDiag) {
    static const QRegularExpression kRustArrowRe(QStringLiteral("^-->\\s+(.+?):(\\d+):(\\d+)\\s*$"));
    if (const auto rm = kRustArrowRe.match(line); rm.hasMatch()) {
      m_hasPendingRustDiag = false;
      CompilerDiagnostic d;
      d.filePath = resolveDiagnosticPath(rm.captured(1));
      d.line = rm.captured(2).toInt();
      d.column = rm.captured(3).toInt();
      d.severity = m_pendingRustSeverity;
      d.message = m_pendingRustMessage;
      m_pendingRustMessage.clear();
      appendDiagnostic(d);
      return;
    }
    if (!line.startsWith(QLatin1Char('|')) && !line.startsWith(QLatin1Char('='))) {
      m_hasPendingRustDiag = false;
      m_pendingRustMessage.clear();
    }
  }
  static const QRegularExpression kRustHeaderRe(
      QStringLiteral("^(error|warning)(?:\\[[^\\]]+\\])?:\\s+(.+)$"));
  if (const auto rh = kRustHeaderRe.match(line); rh.hasMatch()) {
    const QString msg = rh.captured(2).trimmed();
    if (!msg.startsWith(QStringLiteral("aborting due to")) &&
        !msg.startsWith(QStringLiteral("could not compile"))) {
      m_hasPendingRustDiag = true;
      m_pendingRustSeverity =
          (rh.captured(1) == QLatin1String("warning")) ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
      m_pendingRustMessage = msg;
      return;
    }
  }

  // 0d. Odin plain-text diagnostics fallback: `file.odin(line:col) [Syntax ]Error: message`.
  static const QRegularExpression kOdinPlainRe(
      QStringLiteral("^(.+?)\\((\\d+):(\\d+)\\)\\s*(?:Syntax\\s+)?(Error|Warning|Note|Hint):\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  if (const auto om = kOdinPlainRe.match(line); om.hasMatch()) {
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(om.captured(1));
    d.line = om.captured(2).toInt();
    d.column = om.captured(3).toInt();
    const QString sev = om.captured(4).toLower();
    if (sev == QLatin1String("warning")) d.severity = DiagnosticSeverity::Warning;
    else if (sev == QLatin1String("note") || sev == QLatin1String("hint")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = om.captured(5).trimmed();
    appendDiagnostic(d);
    return;
  }

  // 1. Complete pending CMake Error/Warning block if active.
  if (m_hasPendingCmakeLoc) {
    m_hasPendingCmakeLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(m_pendingCmakeFile);
    d.line = m_pendingCmakeLine;
    d.column = 1;
    d.severity = m_pendingCmakeSeverity;
    d.message = line;
    appendDiagnostic(d);
    return;
  }

  // 2. Complete pending GFortran location block on Error:/Warning:/Fatal Error: line.
  if (m_hasPendingFortranLoc) {
    static const QRegularExpression kFortranMsg(QStringLiteral("^(Error|Warning|Fatal Error):\\s*(.+)$"));
    if (const auto fm = kFortranMsg.match(line); fm.hasMatch()) {
      m_hasPendingFortranLoc = false;
      CompilerDiagnostic d;
      d.filePath = resolveDiagnosticPath(m_pendingFortranFile);
      d.line = m_pendingFortranLine;
      d.column = m_pendingFortranCol;
      d.severity = (fm.captured(1) == QStringLiteral("Warning")) ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
      d.message = fm.captured(2).trimmed();
      appendDiagnostic(d);
      return;
    }
    static const QRegularExpression kFortranRuler(QStringLiteral("^(?:\\d+\\s*)?\\|"));
    if (!kFortranRuler.match(line).hasMatch()) {
      m_hasPendingFortranLoc = false;
    }
  }

  // 3. GCC / Clang / GNU as / Meson standard diagnostic: [as: ]file:line[:col]: (error|warning|fatal error|note): message
  if (line.endsWith(QStringLiteral(": Assembler messages:"))) return;
  static const QRegularExpression kGccClang(
      QStringLiteral("^(?:(?:[^\\s:]+-)?as:\\s+)?(.+?):(\\d+):(?:(\\d+):)?\\s*(fatal error|error|warning|note):\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  if (const auto m = kGccClang.match(line); m.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(m.captured(1));
    d.line = m.captured(2).toInt();
    d.column = m.captured(3).isEmpty() ? 1 : m.captured(3).toInt();
    const QString sev = m.captured(4).toLower();
    if (sev == QStringLiteral("warning")) d.severity = DiagnosticSeverity::Warning;
    else if (sev == QStringLiteral("note")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = m.captured(5).trimmed();
    appendDiagnostic(d);
    return;
  }

  // 4. GFortran location header: file:line:col:
  static const QRegularExpression kFortranLoc(QStringLiteral("^(.+?):(\\d+):(\\d+):$"));
  if (const auto fl = kFortranLoc.match(line); fl.hasMatch()) {
    m_hasPendingFortranLoc = true;
    m_pendingFortranFile = fl.captured(1);
    m_pendingFortranLine = fl.captured(2).toInt();
    m_pendingFortranCol = fl.captured(3).toInt();
    return;
  }

  // 4b. Intel ifx / ifort diagnostics: file.f90(42): error #6404: ...
  static const QRegularExpression kIfxDiag(
      QStringLiteral("^(.+?)\\((\\d+)\\):\\s*(catastrophic error|error|warning|remark)\\s*(?:#\\d+)?:\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  if (const auto im = kIfxDiag.match(line); im.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(im.captured(1));
    d.line = im.captured(2).toInt();
    d.column = 1;
    const QString sev = im.captured(3).toLower();
    if (sev == QLatin1String("warning")) d.severity = DiagnosticSeverity::Warning;
    else if (sev == QLatin1String("remark")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = im.captured(4).trimmed();
    appendDiagnostic(d);
    return;
  }

  // 4c. NVIDIA nvfortran diagnostics: NVFORTRAN-S-0038-Message (file.f90: 42)
  static const QRegularExpression kNvfortranDiag(
      QStringLiteral("^NVFORTRAN-([SFWIE])-(\\d+)-(.+?)\\s*\\(([^:()]+):\\s*(\\d+)\\)\\s*$"));
  if (const auto nm = kNvfortranDiag.match(line); nm.hasMatch()) {
    m_hasPendingFortranLoc = false;
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(nm.captured(4));
    d.line = nm.captured(5).toInt();
    d.column = 1;
    const QString sevCode = nm.captured(1);
    if (sevCode == QLatin1String("W")) d.severity = DiagnosticSeverity::Warning;
    else if (sevCode == QLatin1String("I")) d.severity = DiagnosticSeverity::Note;
    else d.severity = DiagnosticSeverity::Error;
    d.message = QStringLiteral("[%1] %2").arg(nm.captured(2), nm.captured(3).trimmed());
    appendDiagnostic(d);
    return;
  }

  // 5. CMake Error / Warning: CMake Error at path:line ...:
  static const QRegularExpression kCmakeDiag(
      QStringLiteral("^CMake\\s+(Error|Warning)\\s+at\\s+(.+?):(\\d+)(?:\\s+\\([^)]*\\))?:\\s*(.*)$"));
  if (const auto cm = kCmakeDiag.match(line); cm.hasMatch()) {
    const DiagnosticSeverity sev =
        (cm.captured(1) == QStringLiteral("Warning")) ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
    const QString inlineMsg = cm.captured(4).trimmed();
    if (!inlineMsg.isEmpty()) {
      CompilerDiagnostic d;
      d.filePath = resolveDiagnosticPath(cm.captured(2));
      d.line = cm.captured(3).toInt();
      d.column = 1;
      d.severity = sev;
      d.message = inlineMsg;
      appendDiagnostic(d);
    } else {
      m_hasPendingCmakeLoc = true;
      m_pendingCmakeFile = cm.captured(2);
      m_pendingCmakeLine = cm.captured(3).toInt();
      m_pendingCmakeSeverity = sev;
    }
    return;
  }

  // 6. Linker undefined reference / multiple definition / missing library diagnostics.
  static const QRegularExpression kLinkerDiag(QStringLiteral(
      "^(?:(?:[^\\s:]+/)?(?:ld(?:\\.lld|\\.gold)?|lld|collect2):\\s+(?:error:\\s+)?)?"
      "(.+?):(\\d+):\\s*(undefined reference to .+|multiple definition of .+|cannot find -l\\S+.*)$"));
  if (const auto lm = kLinkerDiag.match(line); lm.hasMatch()) {
    CompilerDiagnostic d;
    d.filePath = resolveDiagnosticPath(lm.captured(1));
    d.line = lm.captured(2).toInt();
    d.column = 1;
    d.severity = DiagnosticSeverity::Error;
    d.message = lm.captured(3).trimmed();
    appendDiagnostic(d);
    return;
  }

  static const QRegularExpression kLdBare(QStringLiteral(
      "^(?:[^\\s:]+/)?(?:ld(?:\\.lld|\\.gold)?|lld|collect2):\\s+(?:error:\\s+)?"
      "(undefined reference to .+|multiple definition of .+|cannot find -l\\S+.*)$"));
  if (const auto lb = kLdBare.match(line); lb.hasMatch()) {
    CompilerDiagnostic d;
    d.line = 1;
    d.column = 1;
    d.severity = DiagnosticSeverity::Error;
    d.message = lb.captured(1).trimmed();
    appendDiagnostic(d);
  }
}

QVector<CompilerDiagnostic> CompilerDiagnosticParser::parseOutput(const QString& text, const QString& baseDirectory) {
  CompilerDiagnosticParser parser(baseDirectory);
  parser.feedChunk(text);
  parser.flush();
  return parser.diagnostics();
}

}  // namespace gridlock::core
