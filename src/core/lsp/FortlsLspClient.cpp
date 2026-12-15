/**
 * @file FortlsLspClient.cpp
 * @brief JSON-RPC 2.0 LSP client for `fortls` (Fortran Language Server) with graceful offline fallback.
 */

#include "FortlsLspClient.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace gridlock::core {

namespace {

QString uriToLocalPath(const QString& uri) {
  const QUrl url(uri);
  if (url.isLocalFile()) return QDir::cleanPath(url.toLocalFile());
  return QDir::cleanPath(uri);
}

QString localPathToUri(const QString& path) {
  return QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString();
}

QString lspSymbolKindName(int kind) {
  switch (kind) {
    case 2: return QStringLiteral("Module");
    case 5: return QStringLiteral("Type");
    case 6: return QStringLiteral("Subroutine");
    case 12: return QStringLiteral("Function");
    case 13: return QStringLiteral("Variable");
    case 14: return QStringLiteral("Constant");
    case 23: return QStringLiteral("Type");
    default: return QStringLiteral("Symbol");
  }
}

QString lspCompletionKindName(int kind) {
  switch (kind) {
    case 2: return QStringLiteral("Subroutine");
    case 3: return QStringLiteral("Function");
    case 5: return QStringLiteral("Field");
    case 6: return QStringLiteral("Variable");
    case 7: return QStringLiteral("Type");
    case 9: return QStringLiteral("Module");
    case 14: return QStringLiteral("Keyword");
    default: return QStringLiteral("Symbol");
  }
}

QString extractIdentifierAt(const QString& line, int col) {
  if (line.isEmpty()) return {};
  const int pos = std::clamp(col, 0, static_cast<int>(line.size()) - 1);
  auto isIdent = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
  int start = pos;
  while (start > 0 && isIdent(line[start - 1])) --start;
  int end = pos;
  while (end < line.size() && isIdent(line[end])) ++end;
  if (end <= start) return {};
  return line.mid(start, end - start);
}

}  // namespace

FortlsLspClient& FortlsLspClient::instance() {
  static FortlsLspClient s_instance;
  static const bool s_registered = []() {
    qAddPostRoutine([]() { FortlsLspClient::instance().shutdown(); });
    return true;
  }();
  (void)s_registered;
  return s_instance;
}

FortlsLspClient::FortlsLspClient(QObject* parent) : QObject(parent) {
  if (QCoreApplication::instance()) {
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
            [this]() { stopServerProcess(); });
  }
}

FortlsLspClient::~FortlsLspClient() {
  if (QCoreApplication::instance()) {
    stopServerProcess();
  } else {
    m_process = nullptr;
  }
}

bool FortlsLspClient::isFortranFile(const QString& filePath) {
  const QString ext = QFileInfo(filePath.trimmed()).suffix().toLower();
  return ext == QLatin1String("f") || ext == QLatin1String("for") ||
         ext == QLatin1String("f77") || ext == QLatin1String("f90") ||
         ext == QLatin1String("f95") || ext == QLatin1String("f03") ||
         ext == QLatin1String("f08") || ext == QLatin1String("fpp") ||
         ext == QLatin1String("ftn");
}

QString FortlsLspClient::resolveFortlsExecutable(const QString& configuredPath) {
  const QString candidate = configuredPath.trimmed().isEmpty()
                                ? QStringLiteral("fortls")
                                : configuredPath.trimmed();
  if (candidate.contains(QLatin1Char('/'))) {
    const QFileInfo fi(candidate);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  QString resolved = QStandardPaths::findExecutable(candidate);
  if (resolved.isEmpty()) {
    const QStringList extraDirs = {
        QDir::homePath() + QStringLiteral("/.local/bin"),
        QStringLiteral("/usr/local/bin"),
        QStringLiteral("/usr/bin"),
    };
    resolved = QStandardPaths::findExecutable(candidate, extraDirs);
  }
  return resolved;
}

QString FortlsLspClient::discoverFortlsConfigFile(const QString& startDir) {
  if (startDir.trimmed().isEmpty()) return {};
  QDir dir(QFileInfo(startDir).isDir() ? startDir : QFileInfo(startDir).absolutePath());
  for (int depth = 0; depth < 8; ++depth) {
    for (const QString& name : {QStringLiteral(".fortls.json"), QStringLiteral(".fortls")}) {
      const QString cand = dir.filePath(name);
      if (QFileInfo::exists(cand) && QFileInfo(cand).isFile()) {
        return QFileInfo(cand).absoluteFilePath();
      }
    }
    if (!dir.cdUp()) break;
  }
  return {};
}

QStringList FortlsLspClient::buildLaunchArguments(const QString& workspaceRoot,
                                                  const QString& explicitConfigPath) {
  QStringList args = {QStringLiteral("--notify_init")};
  const QString cfg = !explicitConfigPath.trimmed().isEmpty()
                          ? explicitConfigPath.trimmed()
                          : discoverFortlsConfigFile(workspaceRoot);
  if (!cfg.isEmpty()) {
    args << QStringLiteral("--config") << cfg;
  }
  return args;
}

QByteArray FortlsLspClient::encodeLspMessage(const QJsonObject& payload) {
  return JsonRpcFramer::encode(payload);
}

QVector<FortlsLspClient::LspDiagnostic> FortlsLspClient::parsePublishDiagnostics(
    const QJsonObject& params,
    QString* outFilePath) {
  QVector<LspDiagnostic> out;
  const QString path = uriToLocalPath(params.value(QStringLiteral("uri")).toString());
  if (outFilePath) *outFilePath = path;
  const QJsonArray arr = params.value(QStringLiteral("diagnostics")).toArray();
  out.reserve(arr.size());
  for (const QJsonValue& v : arr) {
    const QJsonObject obj = v.toObject();
    const QJsonObject range = obj.value(QStringLiteral("range")).toObject();
    const QJsonObject start = range.value(QStringLiteral("start")).toObject();
    const QJsonObject end = range.value(QStringLiteral("end")).toObject();
    LspDiagnostic d;
    d.line = start.value(QStringLiteral("line")).toInt(0) + 1;
    d.column = start.value(QStringLiteral("character")).toInt(0);
    d.endColumn = end.value(QStringLiteral("character")).toInt(d.column + 1);
    d.severity = obj.value(QStringLiteral("severity")).toInt(1);
    d.message = obj.value(QStringLiteral("message")).toString().trimmed();
    if (!d.message.isEmpty()) out.append(std::move(d));
  }
  return out;
}

QVector<FortlsDocumentSymbol> FortlsLspClient::parseDocumentSymbols(const QJsonValue& resultVal) {
  QVector<FortlsDocumentSymbol> out;
  if (!resultVal.isArray()) return out;
  auto visit = [&](auto&& self, const QJsonArray& arr, const QString& scope) -> void {
    for (const QJsonValue& v : arr) {
      const QJsonObject obj = v.toObject();
      FortlsDocumentSymbol sym;
      sym.name = obj.value(QStringLiteral("name")).toString().trimmed();
      sym.kind = lspSymbolKindName(obj.value(QStringLiteral("kind")).toInt(0));
      sym.detail = obj.value(QStringLiteral("detail")).toString().trimmed();
      if (sym.detail.isEmpty() && !scope.isEmpty()) sym.detail = scope;
      if (obj.contains(QStringLiteral("selectionRange"))) {
        const QJsonObject st = obj.value(QStringLiteral("selectionRange")).toObject()
                                   .value(QStringLiteral("start")).toObject();
        sym.line = st.value(QStringLiteral("line")).toInt(0) + 1;
        sym.column = st.value(QStringLiteral("character")).toInt(0);
      } else if (obj.contains(QStringLiteral("location"))) {
        const QJsonObject st = obj.value(QStringLiteral("location")).toObject()
                                   .value(QStringLiteral("range")).toObject()
                                   .value(QStringLiteral("start")).toObject();
        sym.line = st.value(QStringLiteral("line")).toInt(0) + 1;
        sym.column = st.value(QStringLiteral("character")).toInt(0);
      }
      if (!sym.name.isEmpty()) out.append(sym);
      if (obj.contains(QStringLiteral("children")) && obj.value(QStringLiteral("children")).isArray()) {
        self(self, obj.value(QStringLiteral("children")).toArray(), sym.name);
      }
    }
  };
  visit(visit, resultVal.toArray(), QString());
  return out;
}

QVector<FortlsLspClient::LspCompletionItem> FortlsLspClient::parseCompletionItems(
    const QJsonValue& resultVal) {
  QVector<LspCompletionItem> out;
  QJsonArray items;
  if (resultVal.isArray()) {
    items = resultVal.toArray();
  } else if (resultVal.isObject()) {
    items = resultVal.toObject().value(QStringLiteral("items")).toArray();
  }
  out.reserve(items.size());
  for (const QJsonValue& v : items) {
    const QJsonObject obj = v.toObject();
    LspCompletionItem item;
    item.label = obj.value(QStringLiteral("label")).toString().trimmed();
    item.insertText = obj.value(QStringLiteral("insertText")).toString().trimmed();
    if (item.insertText.isEmpty()) item.insertText = item.label;
    item.kindLabel = lspCompletionKindName(obj.value(QStringLiteral("kind")).toInt(0));
    item.detailType = obj.value(QStringLiteral("detail")).toString().trimmed();
    if (!item.label.isEmpty()) out.append(std::move(item));
  }
  return out;
}

QString FortlsLspClient::parseHoverMarkdown(const QJsonValue& resultVal) {
  if (!resultVal.isObject()) return {};
  const QJsonValue contents = resultVal.toObject().value(QStringLiteral("contents"));
  if (contents.isString()) return contents.toString().trimmed();
  if (contents.isObject()) return contents.toObject().value(QStringLiteral("value")).toString().trimmed();
  if (contents.isArray()) {
    QStringList parts;
    for (const QJsonValue& elem : contents.toArray()) {
      if (elem.isString()) parts << elem.toString().trimmed();
      else if (elem.isObject()) parts << elem.toObject().value(QStringLiteral("value")).toString().trimmed();
    }
    parts.removeAll(QString());
    return parts.join(QStringLiteral("\n\n"));
  }
  return {};
}

FortlsLspClient::LspLocation FortlsLspClient::parseDefinitionLocation(const QJsonValue& resultVal) {
  QJsonObject locObj;
  if (resultVal.isObject()) {
    locObj = resultVal.toObject();
  } else if (resultVal.isArray() && !resultVal.toArray().isEmpty()) {
    locObj = resultVal.toArray().first().toObject();
  }
  LspLocation loc;
  const QString uri = locObj.contains(QStringLiteral("targetUri"))
                          ? locObj.value(QStringLiteral("targetUri")).toString()
                          : locObj.value(QStringLiteral("uri")).toString();
  if (uri.isEmpty()) return loc;
  const QJsonObject range = locObj.contains(QStringLiteral("targetSelectionRange"))
                                ? locObj.value(QStringLiteral("targetSelectionRange")).toObject()
                                : locObj.value(QStringLiteral("range")).toObject();
  const QJsonObject start = range.value(QStringLiteral("start")).toObject();
  const QJsonObject end = range.value(QStringLiteral("end")).toObject();
  loc.filePath = uriToLocalPath(uri);
  loc.line = start.value(QStringLiteral("line")).toInt(0) + 1;
  loc.column = start.value(QStringLiteral("character")).toInt(0);
  loc.endColumn = end.value(QStringLiteral("character")).toInt(loc.column + 1);
  return loc;
}

QVector<FortlsDocumentSymbol> FortlsLspClient::extractLocalFortranSymbols(const QString& sourceText) {
  QVector<FortlsDocumentSymbol> out;
  static const QRegularExpression kDeclRe(
      QStringLiteral(R"(^\s*(?:(?:pure|elemental|recursive|impure)\s+)*(?:(?:real|integer|logical|complex|character|double\s+precision|type\s*\([^)]*\))(?:\s*\([^)]*\))?\s+)?(program|module|subroutine|function|type)\s*(?:,\s*[^:]+::\s*|\s+)([a-zA-Z_][a-zA-Z0-9_]*))"),
      QRegularExpression::CaseInsensitiveOption);
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  for (int i = 0; i < lines.size(); ++i) {
    const QString trimmed = lines[i].trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('!')) ||
        trimmed.startsWith(QStringLiteral("end "), Qt::CaseInsensitive) ||
        trimmed.compare(QStringLiteral("end"), Qt::CaseInsensitive) == 0 ||
        trimmed.startsWith(QStringLiteral("module procedure"), Qt::CaseInsensitive)) {
      continue;
    }
    if (const auto m = kDeclRe.match(lines[i]); m.hasMatch()) {
      const QString kw = m.captured(1).toLower();
      FortlsDocumentSymbol sym;
      sym.name = m.captured(2);
      sym.line = i + 1;
      sym.column = static_cast<int>(m.capturedStart(2));
      if (kw == QLatin1String("module")) sym.kind = QStringLiteral("Module");
      else if (kw == QLatin1String("program")) sym.kind = QStringLiteral("Program");
      else if (kw == QLatin1String("subroutine")) sym.kind = QStringLiteral("Subroutine");
      else if (kw == QLatin1String("function")) sym.kind = QStringLiteral("Function");
      else sym.kind = QStringLiteral("Type");
      sym.detail = trimmed.left(80);
      out.append(std::move(sym));
    }
  }
  return out;
}

FortlsLspClient::LspLocation FortlsLspClient::findLocalFortranDefinition(const QString& filePath,
                                                                         const QString& sourceText,
                                                                         int zeroBasedLine,
                                                                         int zeroBasedCol) {
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  if (zeroBasedLine < 0 || zeroBasedLine >= lines.size()) return {};
  const QString ident = extractIdentifierAt(lines[zeroBasedLine], zeroBasedCol);
  if (ident.isEmpty()) return {};
  const auto syms = extractLocalFortranSymbols(sourceText);
  for (const auto& s : syms) {
    if (s.name.compare(ident, Qt::CaseInsensitive) == 0) {
      return LspLocation{filePath, s.line, s.column, s.column + static_cast<int>(s.name.size())};
    }
  }
  return {};
}

QVector<FortlsLspClient::LspCompletionItem> FortlsLspClient::buildLocalFortranCompletions(
    const QString& sourceText,
    int zeroBasedLine,
    int zeroBasedCol) {
  QVector<LspCompletionItem> out;
  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  QString prefix;
  if (zeroBasedLine >= 0 && zeroBasedLine < lines.size()) {
    const QString& ln = lines[zeroBasedLine];
    int start = std::clamp(zeroBasedCol, 0, static_cast<int>(ln.size()));
    while (start > 0 && (ln[start - 1].isLetterOrNumber() || ln[start - 1] == QLatin1Char('_'))) {
      --start;
    }
    prefix = ln.mid(start, std::clamp(zeroBasedCol, 0, static_cast<int>(ln.size())) - start);
  }
  auto matchesPrefix = [&](const QString& label) {
    return prefix.isEmpty() || label.startsWith(prefix, Qt::CaseInsensitive);
  };
  for (const auto& sym : extractLocalFortranSymbols(sourceText)) {
    if (matchesPrefix(sym.name)) {
      out.append(LspCompletionItem{sym.name, sym.name, sym.kind, sym.detail});
    }
  }
  static const QStringList kKeywords = {
      QStringLiteral("allocatable"), QStringLiteral("allocate"),   QStringLiteral("deallocate"),
      QStringLiteral("dimension"),   QStringLiteral("intent(in)"), QStringLiteral("intent(out)"),
      QStringLiteral("intent(inout)"), QStringLiteral("implicit none"), QStringLiteral("module"),
      QStringLiteral("subroutine"),  QStringLiteral("function"),   QStringLiteral("lbound"),
      QStringLiteral("ubound"),      QStringLiteral("shape"),      QStringLiteral("size"),
      QStringLiteral("use"),         QStringLiteral("real(8)"),    QStringLiteral("integer(4)")};
  for (const QString& kw : kKeywords) {
    if (matchesPrefix(kw)) {
      out.append(LspCompletionItem{kw, kw, QStringLiteral("Keyword"), QStringLiteral("Fortran")});
    }
  }
  return out;
}

void FortlsLspClient::setWorkspaceRoot(const QString& rootDir) {
  const QString clean = rootDir.trimmed().isEmpty() ? QString() : QDir::cleanPath(rootDir.trimmed());
  if (m_workspaceRoot == clean) return;
  m_workspaceRoot = clean;
  if (m_process && m_activeRootDir != m_workspaceRoot) {
    stopServerProcess();
  }
}

void FortlsLspClient::setFortlsExecutableOverride(const QString& executablePath) {
  m_executableOverride = executablePath.trimmed();
}

bool FortlsLspClient::isRunning() const {
  return m_process && m_process->state() == QProcess::Running && m_serverInitialized;
}

bool FortlsLspClient::ensureServerInitialized(const QString& rootDir) {
  const QString targetRoot = !m_workspaceRoot.isEmpty()
                                 ? m_workspaceRoot
                                 : (!rootDir.isEmpty() ? rootDir : QDir::currentPath());
  if (m_process && m_process->state() == QProcess::Running && m_activeRootDir == targetRoot) {
    return true;
  }
  const QString exe = resolveFortlsExecutable(m_executableOverride);
  if (exe.isEmpty()) return false;

  stopServerProcess();
  m_activeRootDir = targetRoot;

  auto* proc = new QProcess(this);
  proc->setWorkingDirectory(targetRoot);
  const QPointer<FortlsLspClient> self(this);
  connect(proc, &QProcess::readyReadStandardOutput, this, [self]() {
    if (self) self->onProcessReadyRead();
  });
  connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [self](int, QProcess::ExitStatus) {
            if (!self) return;
            self->m_handshakeSent = false;
            self->m_serverInitialized = false;
          });
  proc->start(exe, buildLaunchArguments(targetRoot));
  if (!proc->waitForStarted(1500)) {
    delete proc;
    return false;
  }
  m_process = proc;

  const int initId = m_nextRequestId++;
  m_initializeRequestId = initId;
  m_handshakeSent = true;
  const QJsonObject initReq{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), initId},
      {QStringLiteral("method"), QStringLiteral("initialize")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("processId"), static_cast<qint64>(QCoreApplication::applicationPid())},
           {QStringLiteral("rootUri"), localPathToUri(targetRoot)},
           {QStringLiteral("capabilities"), buildInitializeCapabilitiesJson()},
       }},
  };
  m_process->write(encodeLspMessage(initReq));
  return true;
}

void FortlsLspClient::stopServerProcess() {
  if (m_process) {
    m_process->disconnect(this);
    if (m_process->state() != QProcess::NotRunning) {
      if (m_process->isWritable()) m_process->closeWriteChannel();
      m_process->kill();
      m_process->waitForFinished(800);
    }
    delete m_process;
    m_process = nullptr;
  }
  m_framer.clear();
  m_handshakeSent = false;
  m_serverInitialized = false;
  m_initializeRequestId = -1;
  m_pendingOutboundFrames.clear();
  m_pendingCompletions.clear();
  m_pendingHovers.clear();
  m_pendingCodeActions.clear();
  m_pendingCodeResolves.clear();
  m_pendingInlayHints.clear();
  m_activeInlayReqIdByFile.clear();
  m_completedResponses.clear();
  m_openDocumentVersions.clear();
}

void FortlsLspClient::shutdown() { stopServerProcess(); }

void FortlsLspClient::sendJsonRpcMessage(const QJsonObject& payload) {
  const QByteArray frame = encodeLspMessage(payload);
  if (!m_process || m_process->state() != QProcess::Running) return;
  if (!m_serverInitialized) {
    m_pendingOutboundFrames.append(frame);
    return;
  }
  m_process->write(frame);
}

void FortlsLspClient::flushPendingOutboundFrames() {
  if (!m_process || m_process->state() != QProcess::Running || !m_serverInitialized) return;
  for (const QByteArray& frame : std::as_const(m_pendingOutboundFrames)) {
    m_process->write(frame);
  }
  m_pendingOutboundFrames.clear();
}

void FortlsLspClient::syncDocument(const QString& filePath, const QString& sourceText) {
  if (!isFortranFile(filePath)) return;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  m_openDocumentTexts.insert(clean, sourceText);
  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return;

  const QString uri = localPathToUri(clean);
  if (!m_openDocumentVersions.contains(clean)) {
    m_openDocumentVersions.insert(clean, 1);
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("textDocument/didOpen")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), uri},
                                  {QStringLiteral("languageId"), QStringLiteral("fortran")},
                                  {QStringLiteral("version"), 1},
                                  {QStringLiteral("text"), sourceText}}}}},
    });
  } else {
    const int ver = m_openDocumentVersions.value(clean, 1) + 1;
    m_openDocumentVersions.insert(clean, ver);
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("textDocument/didChange")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), uri}, {QStringLiteral("version"), ver}}},
                     {QStringLiteral("contentChanges"),
                      QJsonArray{QJsonObject{{QStringLiteral("text"), sourceText}}}}}},
    });
  }
}

void FortlsLspClient::closeDocument(const QString& filePath) {
  if (!isFortranFile(filePath)) return;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  m_openDocumentTexts.remove(clean);
  m_cachedDiagnostics.remove(clean);
  if (!m_openDocumentVersions.contains(clean)) return;
  m_openDocumentVersions.remove(clean);
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"),
                    QJsonObject{{QStringLiteral("uri"), localPathToUri(clean)}}}}},
  });
}

QVector<FortlsLspClient::LspDiagnostic> FortlsLspClient::cachedDiagnosticsForFile(
    const QString& filePath) const {
  return m_cachedDiagnostics.value(QDir::cleanPath(QFileInfo(filePath).absoluteFilePath()));
}

int FortlsLspClient::documentVersion(const QString& filePath) const {
  if (!isFortranFile(filePath)) return 0;
  return m_openDocumentVersions.value(QDir::cleanPath(QFileInfo(filePath).absoluteFilePath()), 0);
}

QJsonObject FortlsLspClient::buildInitializeCapabilitiesJson() {
  return QJsonObject{
      {QStringLiteral("textDocument"),
       QJsonObject{
           {QStringLiteral("completion"),
            QJsonObject{{QStringLiteral("completionItem"),
                         QJsonObject{{QStringLiteral("snippetSupport"), false}}}}},
           {QStringLiteral("hover"),
            QJsonObject{{QStringLiteral("contentFormat"),
                         QJsonArray{QStringLiteral("markdown"), QStringLiteral("plaintext")}}}},
           {QStringLiteral("publishDiagnostics"),
            QJsonObject{{QStringLiteral("relatedInformation"), true}}},
           {QStringLiteral("definition"), QJsonObject{{QStringLiteral("linkSupport"), true}}},
           {QStringLiteral("documentSymbol"),
            QJsonObject{{QStringLiteral("hierarchicalDocumentSymbolSupport"), true}}},
           {QStringLiteral("codeAction"), lsp_code_action::buildClientCapabilityJson()},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildTextDocumentCapabilityJson()},
       }},
      {QStringLiteral("workspace"),
       QJsonObject{
           {QStringLiteral("workspaceEdit"),
            QJsonObject{{QStringLiteral("documentChanges"), true},
                        {QStringLiteral("failureHandling"), QStringLiteral("abort")}}},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildWorkspaceCapabilityJson()},
       }},
  };
}

QVector<LspCodeActionItem> FortlsLspClient::requestCodeActions(
    const QString& filePath,
    const QString& sourceText,
    const LspRange& range,
    const QVector<LspDiagnostic>& diagnostics,
    std::chrono::milliseconds timeout) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(clean);

  if (timeout.count() > 0 && ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(
        lsp_code_action::buildCodeActionRequestJson(reqId, clean, range, effectiveDiags));
    const QJsonObject resp = waitForResponse(reqId, timeout);
    if (resp.contains(QStringLiteral("result"))) {
      auto items = lsp_code_action::parseCodeActionsResult(resp.value(QStringLiteral("result")));
      if (!items.isEmpty()) return items;
    }
  }
  return lsp_code_action::synthesizeLocalQuickFixes(clean, sourceText, range, effectiveDiags);
}

quint64 FortlsLspClient::requestCodeActionsAsync(const QString& filePath,
                                                 const QString& sourceText,
                                                 const LspRange& range,
                                                 const QVector<LspDiagnostic>& diagnostics,
                                                 const QPoint& globalPos) {
  if (!isFortranFile(filePath)) return 0;
  const quint64 seq = m_nextCodeActionSeq++;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  const QVector<LspDiagnostic> effectiveDiags =
      !diagnostics.isEmpty() ? diagnostics : cachedDiagnosticsForFile(clean);

  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    const auto fallback =
        lsp_code_action::synthesizeLocalQuickFixes(clean, sourceText, range, effectiveDiags);
    emit codeActionsReady(seq, clean, fallback, globalPos);
    return seq;
  }

  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingCodeActions.insert(reqId, PendingCodeAction{
                                         .filePath = clean,
                                         .sourceText = sourceText,
                                         .diagnostics = effectiveDiags,
                                         .seq = seq,
                                         .range = range,
                                         .globalPos = globalPos,
                                     });
  sendJsonRpcMessage(
      lsp_code_action::buildCodeActionRequestJson(reqId, clean, range, effectiveDiags));
  return seq;
}

LspCodeActionItem FortlsLspClient::resolveCodeAction(const LspCodeActionItem& item,
                                                     std::chrono::milliseconds timeout) {
  if (!item.needsResolve || item.hasEdit || timeout.count() <= 0 || !isRunning()) return item;
  const int reqId = m_nextRequestId++;
  sendJsonRpcMessage(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  const QJsonObject resp = waitForResponse(reqId, timeout);
  if (!resp.contains(QStringLiteral("result"))) return item;
  return lsp_code_action::mergeResolvedCodeAction(item, resp.value(QStringLiteral("result")));
}

int FortlsLspClient::resolveCodeActionAsync(const LspCodeActionItem& item) {
  if (!item.needsResolve || item.hasEdit || !isRunning()) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingCodeResolves.insert(reqId, item);
  sendJsonRpcMessage(lsp_code_action::buildCodeActionResolveRequestJson(reqId, item));
  return reqId;
}

bool FortlsLspClient::cancelInlayHintsForFile(const QString& filePath) {
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return false;
  m_latestInlayGenByFile.insert(clean, m_nextInlayHintGen++);
  const int prevId = m_activeInlayReqIdByFile.take(clean);
  if (prevId > 0) {
    m_pendingInlayHints.remove(prevId);
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("$/cancelRequest")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("id"), prevId}}},
    });
    return true;
  }
  return false;
}

quint64 FortlsLspClient::requestInlayHintsAsync(const QString& filePath,
                                                const QString& sourceText,
                                                const LspRange& visibleRange) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = lsp_code_action::normalizeUriOrPath(filePath);
  if (clean.isEmpty()) return 0;

  (void)cancelInlayHintsForFile(clean);
  const quint64 gen = m_nextInlayHintGen++;
  m_latestInlayGenByFile.insert(clean, gen);

  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return 0;
  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_activeInlayReqIdByFile.insert(clean, reqId);
  m_pendingInlayHints.insert(reqId, PendingInlayHint{
                                        .filePath = clean,
                                        .generation = gen,
                                        .range = visibleRange,
                                    });
  sendJsonRpcMessage(lsp_inlay_hint::buildInlayHintRequestJson(reqId, clean, visibleRange));
  return gen;
}

quint64 FortlsLspClient::requestDocumentCompletionAsync(const QString& filePath,
                                                        const QString& sourceText,
                                                        int zeroBasedLine,
                                                        int zeroBasedCol,
                                                        const QString& triggerChar) {
  if (!isFortranFile(filePath)) return 0;
  const quint64 seq = m_nextCompletionSeq++;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    const auto fallback = buildLocalFortranCompletions(sourceText, zeroBasedLine, zeroBasedCol);
    emit completionReady(seq, fallback);
    return seq;
  }
  syncDocument(clean, sourceText);
  const int reqId = m_nextRequestId++;
  m_pendingCompletions.insert(reqId, seq);
  QJsonObject params{
      {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), localPathToUri(clean)}}},
      {QStringLiteral("position"),
       QJsonObject{{QStringLiteral("line"), zeroBasedLine},
                   {QStringLiteral("character"), zeroBasedCol}}},
  };
  if (!triggerChar.isEmpty()) {
    params.insert(QStringLiteral("context"),
                  QJsonObject{{QStringLiteral("triggerKind"), 2},
                              {QStringLiteral("triggerCharacter"), triggerChar}});
  }
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), reqId},
      {QStringLiteral("method"), QStringLiteral("textDocument/completion")},
      {QStringLiteral("params"), params},
  });
  return seq;
}

int FortlsLspClient::requestHoverAsync(const QString& filePath,
                                       int zeroBasedLine,
                                       int zeroBasedCol,
                                       const QPoint& globalPos) {
  if (!isFortranFile(filePath)) return 0;
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return 0;
  const int reqId = m_nextRequestId++;
  m_pendingHovers.insert(reqId, PendingHover{clean, globalPos});
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), reqId},
      {QStringLiteral("method"), QStringLiteral("textDocument/hover")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), localPathToUri(clean)}}},
                   {QStringLiteral("position"),
                    QJsonObject{{QStringLiteral("line"), zeroBasedLine},
                                {QStringLiteral("character"), zeroBasedCol}}}}},
  });
  return reqId;
}

FortlsLspClient::LspLocation FortlsLspClient::findDefinition(const QString& filePath,
                                                             const QString& sourceText,
                                                             int zeroBasedLine,
                                                             int zeroBasedCol) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/definition")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), localPathToUri(clean)}}},
                     {QStringLiteral("position"),
                      QJsonObject{{QStringLiteral("line"), zeroBasedLine},
                                  {QStringLiteral("character"), zeroBasedCol}}}}},
    });
    const QJsonObject resp = waitForResponse(reqId, std::chrono::milliseconds(450));
    if (resp.contains(QStringLiteral("result"))) {
      const LspLocation loc = parseDefinitionLocation(resp.value(QStringLiteral("result")));
      if (!loc.filePath.isEmpty() && loc.line > 0) return loc;
    }
  }
  return findLocalFortranDefinition(clean, sourceText, zeroBasedLine, zeroBasedCol);
}

QVector<FortlsDocumentSymbol> FortlsLspClient::requestDocumentSymbols(const QString& filePath,
                                                                      const QString& sourceText) {
  if (!isFortranFile(filePath)) return {};
  const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
  if (ensureServerInitialized(QFileInfo(clean).absolutePath())) {
    syncDocument(clean, sourceText);
    const int reqId = m_nextRequestId++;
    sendJsonRpcMessage(QJsonObject{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), reqId},
        {QStringLiteral("method"), QStringLiteral("textDocument/documentSymbol")},
        {QStringLiteral("params"),
         QJsonObject{{QStringLiteral("textDocument"),
                      QJsonObject{{QStringLiteral("uri"), localPathToUri(clean)}}}}},
    });
    const QJsonObject resp = waitForResponse(reqId, std::chrono::milliseconds(450));
    if (resp.contains(QStringLiteral("result"))) {
      const auto syms = parseDocumentSymbols(resp.value(QStringLiteral("result")));
      if (!syms.isEmpty()) {
        emit documentSymbolsReady(clean, syms);
        return syms;
      }
    }
  }
  const auto localSyms = extractLocalFortranSymbols(sourceText);
  emit documentSymbolsReady(clean, localSyms);
  return localSyms;
}

void FortlsLspClient::feedRawServerOutputForTest(const QByteArray& rawBytes) {
  const auto res = m_framer.feed(rawBytes);
  for (const QByteArray& payload : res.payloads) {
    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    if (doc.isObject()) handleIncomingMessage(doc.object());
  }
}

void FortlsLspClient::onProcessReadyRead() {
  if (!m_process) return;
  const auto res = m_framer.feed(m_process->readAllStandardOutput());
  for (const QByteArray& payload : res.payloads) {
    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    if (doc.isObject()) handleIncomingMessage(doc.object());
  }
}

void FortlsLspClient::handleIncomingMessage(const QJsonObject& msg) {
  const QString method = msg.value(QStringLiteral("method")).toString();
  if (method == QLatin1String("workspace/inlayHint/refresh")) {
    if (msg.contains(QStringLiteral("id"))) {
      sendJsonRpcMessage(lsp_inlay_hint::buildRefreshAckResponseJson(msg.value(QStringLiteral("id"))));
    }
    emit inlayHintRefreshRequested();
    return;
  }
  if (method == QLatin1String("textDocument/publishDiagnostics")) {
    QString path;
    const auto diags = parsePublishDiagnostics(msg.value(QStringLiteral("params")).toObject(), &path);
    if (!path.isEmpty()) {
      m_cachedDiagnostics.insert(path, diags);
      emit diagnosticsPublished(path, diags);
    }
    return;
  }

  if (!msg.contains(QStringLiteral("id"))) return;
  const int id = msg.value(QStringLiteral("id")).toInt(-1);
  if (id < 0) return;

  if (id == m_initializeRequestId && !m_serverInitialized) {
    m_serverInitialized = true;
    const QJsonObject initializedNotif{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("initialized")},
        {QStringLiteral("params"), QJsonObject{}},
    };
    if (m_process && m_process->state() == QProcess::Running) {
      m_process->write(encodeLspMessage(initializedNotif));
      flushPendingOutboundFrames();
    }
    return;
  }

  if (m_pendingCompletions.contains(id)) {
    const quint64 seq = m_pendingCompletions.take(id);
    emit completionReady(seq, parseCompletionItems(msg.value(QStringLiteral("result"))));
    return;
  }

  if (m_pendingHovers.contains(id)) {
    const PendingHover h = m_pendingHovers.take(id);
    emit hoverResultReceived(id, h.filePath, parseHoverMarkdown(msg.value(QStringLiteral("result"))), h.globalPos);
    return;
  }

  if (m_pendingCodeActions.contains(id)) {
    const PendingCodeAction pending = m_pendingCodeActions.take(id);
    QVector<LspCodeActionItem> actions;
    if (!msg.contains(QStringLiteral("error"))) {
      actions = lsp_code_action::parseCodeActionsResult(msg.value(QStringLiteral("result")));
    }
    if (actions.isEmpty()) {
      actions = lsp_code_action::synthesizeLocalQuickFixes(
          pending.filePath, pending.sourceText, pending.range, pending.diagnostics);
    }
    emit codeActionsReady(pending.seq, pending.filePath, actions, pending.globalPos);
    return;
  }

  if (m_pendingCodeResolves.contains(id)) {
    const LspCodeActionItem baseItem = m_pendingCodeResolves.take(id);
    const LspCodeActionItem resolved =
        msg.contains(QStringLiteral("error"))
            ? baseItem
            : lsp_code_action::mergeResolvedCodeAction(baseItem, msg.value(QStringLiteral("result")));
    emit codeActionResolved(id, resolved);
    return;
  }

  if (m_pendingInlayHints.contains(id)) {
    const PendingInlayHint pending = m_pendingInlayHints.take(id);
    if (m_activeInlayReqIdByFile.value(pending.filePath, -1) == id) {
      m_activeInlayReqIdByFile.remove(pending.filePath);
    }
    if (pending.generation == m_latestInlayGenByFile.value(pending.filePath, 0) &&
        !msg.contains(QStringLiteral("error"))) {
      emit inlayHintsReady(pending.generation, pending.filePath, pending.range,
                           lsp_inlay_hint::parseInlayHintsResult(msg.value(QStringLiteral("result"))));
    }
    return;
  }

  m_completedResponses.insert(id, msg);
}

QJsonObject FortlsLspClient::waitForResponse(int requestId, std::chrono::milliseconds timeout) {
  QElapsedTimer timer;
  timer.start();
  const qint64 limitMs = (std::max)(qint64{1}, static_cast<qint64>(timeout.count()));
  while (timer.elapsed() < limitMs) {
    if (m_completedResponses.contains(requestId)) {
      return m_completedResponses.take(requestId);
    }
    if (!m_process || m_process->state() != QProcess::Running) break;
    if (m_process->waitForReadyRead(25)) {
      onProcessReadyRead();
    }
  }
  return m_completedResponses.take(requestId);
}

}  // namespace gridlock::core
