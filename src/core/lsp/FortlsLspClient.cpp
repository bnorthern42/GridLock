/**
 * @file FortlsLspClient.cpp
 * @brief Process lifecycle, discovery, document synchronization, and JSON-RPC 2.0 transport/dispatch for `fortls`.
 */

#include "FortlsLspClient.hpp"
#include "../managers/ConfigManager.hpp"
#include "../utils/ErrorLog.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace gridlock::core {

namespace detail {

QString fortlsLocalPathToUri(const QString& path) {
  return QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString();
}

}  // namespace detail

FortlsLspClient& FortlsLspClient::instance() {
  static FortlsLspClient s_instance;
  static const bool s_registered = []() {
    qAddPostRoutine([]() { FortlsLspClient::instance().shutdown(); });
    return true;
  }();
  (void)s_registered;
  return s_instance;
}

FortlsLspClient::FortlsLspClient(QObject* parent) : ILspClient(parent) {
  connect(this, &FortlsLspClient::hoverResultReceived, this, &ILspClient::lspHoverReady);
  connect(this, &FortlsLspClient::codeActionsReady, this, &ILspClient::lspCodeActionsReady);
  connect(this, &FortlsLspClient::codeActionResolved, this, &ILspClient::lspCodeActionResolved);
  connect(this, &FortlsLspClient::commandExecuted, this, &ILspClient::lspCommandExecuted);
  connect(this, &FortlsLspClient::workspaceEditApplied, this, &ILspClient::lspWorkspaceEditApplied);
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
  const QString rawRoot = !m_workspaceRoot.isEmpty()
                              ? m_workspaceRoot
                              : (!rootDir.isEmpty() ? rootDir : QDir::currentPath());
  const QString targetRoot = QDir::cleanPath(rawRoot);
  if (!ConfigManager::instance().isWorkspaceTrusted(targetRoot)) {
    if (!m_loggedUntrustedRoots.contains(targetRoot)) {
      m_loggedUntrustedRoots.insert(targetRoot);
      glLogWarn("lsp", QStringLiteral("Skipped fortls launch in untrusted workspace"),
                QStringLiteral("root=%1").arg(targetRoot));
    }
    return false;
  }
  m_loggedUntrustedRoots.remove(targetRoot);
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
          [self](int exitCode, QProcess::ExitStatus) {
            if (!self) return;
            self->m_handshakeSent = false;
            self->m_serverInitialized = false;
            self->m_serverCapabilities = QJsonObject{};
            glLogInfo("lsp", QStringLiteral("fortls server process exited"),
                      QStringLiteral("exitCode=%1 root=%2").arg(exitCode).arg(self->m_activeRootDir));
          });
  proc->start(exe, buildLaunchArguments(targetRoot));
  if (!proc->waitForStarted(1500)) {
    glLogError("lsp", QStringLiteral("Failed to start fortls server"), exe);
    delete proc;
    return false;
  }
  m_process = proc;
  glLogInfo("lsp", QStringLiteral("Started fortls server"),
            QStringLiteral("bin=%1 root=%2").arg(exe, targetRoot));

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
           {QStringLiteral("rootUri"), detail::fortlsLocalPathToUri(targetRoot)},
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
  m_serverCapabilities = QJsonObject{};
  m_initializeRequestId = -1;
  m_pendingOutboundFrames.clear();
  m_pendingCompletions.clear();
  m_pendingHovers.clear();
  m_pendingReferences.clear();
  m_pendingCodeActions.clear();
  m_pendingCodeResolves.clear();
  m_pendingCompletionResolves.clear();
  m_pendingExecuteCommands.clear();
  m_pendingInlayHints.clear();
  m_pendingSignatureHelps.clear();
  m_activeInlayReqIdByFile.clear();
  m_activeSigReqIdByFile.clear();
  m_completedResponses.clear();
  m_openDocumentVersions.clear();
}

void FortlsLspClient::shutdown() { stopServerProcess(); }

void FortlsLspClient::sendJsonRpcMessage(const QJsonObject& payload) {
  if (m_captureOutboundForTest) m_capturedOutboundForTest.append(payload);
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
  const bool wasAlreadySynced = m_openDocumentVersions.contains(clean) &&
                                m_openDocumentTexts.contains(clean) &&
                                m_openDocumentTexts.value(clean) == sourceText;
  m_openDocumentTexts.insert(clean, sourceText);
  if (!ensureServerInitialized(QFileInfo(clean).absolutePath())) return;

  const QString uri = detail::fortlsLocalPathToUri(clean);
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
    if (wasAlreadySynced) return;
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
  const bool hadDiags = m_cachedDiagnostics.remove(clean) > 0;
  if (hadDiags) {
    emit diagnosticsPublished(clean, {});
  }
  if (!m_openDocumentVersions.contains(clean)) return;
  m_openDocumentVersions.remove(clean);
  sendJsonRpcMessage(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("textDocument/didClose")},
      {QStringLiteral("params"),
       QJsonObject{{QStringLiteral("textDocument"),
                    QJsonObject{{QStringLiteral("uri"), detail::fortlsLocalPathToUri(clean)}}}}},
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
           {QStringLiteral("references"), QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("documentSymbol"),
            QJsonObject{{QStringLiteral("hierarchicalDocumentSymbolSupport"), true}}},
           {QStringLiteral("codeAction"), lsp_code_action::buildClientCapabilityJson()},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildTextDocumentCapabilityJson()},
           {QStringLiteral("signatureHelp"), lsp_signature_help::buildClientCapabilityJson()},
       }},
      {QStringLiteral("workspace"),
       QJsonObject{
           {QStringLiteral("applyEdit"), true},
           {QStringLiteral("executeCommand"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("workspaceEdit"),
            QJsonObject{{QStringLiteral("documentChanges"), true},
                        {QStringLiteral("failureHandling"), QStringLiteral("abort")}}},
           {QStringLiteral("inlayHint"), lsp_inlay_hint::buildWorkspaceCapabilityJson()},
       }},
  };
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
  if (handleWorkspaceServerRequest(method, msg)) return;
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
    m_serverCapabilities =
        msg.value(QStringLiteral("result")).toObject().value(QStringLiteral("capabilities")).toObject();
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

  if (m_pendingReferences.contains(id)) {
    const QString refFile = m_pendingReferences.take(id);
    QVector<LspLocation> locs;
    QString errMsg;
    if (msg.contains(QStringLiteral("error")) && msg.value(QStringLiteral("error")).isObject()) {
      errMsg = msg.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
    } else if (msg.value(QStringLiteral("result")).isArray()) {
      for (const QJsonValue& v : msg.value(QStringLiteral("result")).toArray()) {
        if (!v.isObject()) continue;
        const LspLocation loc = parseDefinitionLocation(v);
        if (!loc.filePath.isEmpty() && loc.line > 0) locs.append(loc);
      }
    }
    emit lspReferencesReady(id, refFile, locs, errMsg);
    return;
  }

  if (m_pendingCodeActions.contains(id)) {
    const PendingCodeAction pending = m_pendingCodeActions.take(id);
    QVector<LspCodeActionItem> actions;
    if (!msg.contains(QStringLiteral("error"))) {
      actions = lsp_code_action::parseCodeActionsResult(msg.value(QStringLiteral("result")));
    } else {
      glLogError("lsp", QStringLiteral("Fortls textDocument/codeAction error"),
                 QStringLiteral("id=%1 file=%2").arg(id).arg(pending.filePath));
    }
    if (!pending.onlyKinds.isEmpty()) {
      actions.erase(std::remove_if(actions.begin(), actions.end(), [&](const LspCodeActionItem& it) {
        for (const QString& ok : pending.onlyKinds) {
          if (!ok.isEmpty() && (it.kind == ok || it.kind.startsWith(ok + QLatin1Char('.')))) return false;
        }
        return true;
      }), actions.end());
    }
    if (actions.isEmpty() && (pending.onlyKinds.isEmpty() || pending.onlyKinds.contains(QStringLiteral("quickfix")))) {
      actions = lsp_code_action::synthesizeLocalQuickFixes(
          pending.filePath, pending.sourceText, pending.range, pending.diagnostics);
    }
    emit codeActionsReady(pending.seq, pending.filePath, actions, pending.globalPos);
    return;
  }

  if (m_pendingCodeResolves.contains(id)) {
    const LspCodeActionItem baseItem = m_pendingCodeResolves.take(id);
    if (msg.contains(QStringLiteral("error"))) {
      glLogError("lsp", QStringLiteral("Fortls codeAction/resolve error"),
                 QStringLiteral("id=%1 title='%2'").arg(id).arg(baseItem.title));
    }
    const LspCodeActionItem resolved =
        msg.contains(QStringLiteral("error"))
            ? baseItem
            : lsp_code_action::mergeResolvedCodeAction(baseItem, msg.value(QStringLiteral("result")));
    emit codeActionResolved(id, resolved);
    return;
  }

  if (m_pendingCompletionResolves.remove(id)) {
    if (!msg.contains(QStringLiteral("error"))) {
      const QJsonObject resObj = msg.value(QStringLiteral("result")).toObject();
      QString doc;
      const QJsonValue dv = resObj.value(QStringLiteral("documentation"));
      if (dv.isString()) doc = dv.toString().trimmed();
      else if (dv.isObject()) doc = dv.toObject().value(QStringLiteral("value")).toString().trimmed();
      const QString det = resObj.value(QStringLiteral("detail")).toString().trimmed();
      emit completionItemResolved(id, doc, det);
    }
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

  if (m_pendingSignatureHelps.contains(id)) {
    const PendingSignatureHelp pending = m_pendingSignatureHelps.take(id);
    if (m_activeSigReqIdByFile.value(pending.filePath, -1) == id) {
      m_activeSigReqIdByFile.remove(pending.filePath);
    }
    if (pending.generation == m_latestSigGenByFile.value(pending.filePath, 0) &&
        !msg.contains(QStringLiteral("error"))) {
      emit signatureHelpReady(
          pending.generation, pending.filePath,
          lsp_signature_help::parseSignatureHelpResult(msg.value(QStringLiteral("result"))));
    }
    return;
  }

  if (handleExecuteCommandResponse(id, msg)) return;

  m_completedResponses.insert(id, msg);
}

QJsonObject FortlsLspClient::waitForResponse(int requestId, std::chrono::milliseconds timeout) {
  QElapsedTimer timer;
  timer.start();
  const qint64 limitMs = (std::max)(qint64{1}, static_cast<qint64>(timeout.count()));
  while (timer.elapsed() < limitMs) {
    if (m_completedResponses.contains(requestId)) {
      const QJsonObject finalResp = m_completedResponses.take(requestId);
  if (finalResp.isEmpty()) {
    glLogWarn("lsp", QStringLiteral("Fortls waitForResponse timed out"),
              QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(limitMs));
  }
  return finalResp;
    }
    if (!m_process || m_process->state() != QProcess::Running) break;
    if (m_process->waitForReadyRead(25)) {
      onProcessReadyRead();
    }
  }
  const QJsonObject finalResp = m_completedResponses.take(requestId);
  if (finalResp.isEmpty()) {
    glLogWarn("lsp", QStringLiteral("Fortls waitForResponse timed out"),
              QStringLiteral("requestId=%1 timeoutMs=%2").arg(requestId).arg(limitMs));
  }
  return finalResp;
}

}  // namespace gridlock::core
