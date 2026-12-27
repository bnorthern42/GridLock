/**
 * @file PolyglotLspClient.cpp
 * @brief Server profile routing, trust gating, process lifecycle, JSON-RPC framing,
 *        and response/notification dispatch for `PolyglotLspClient` (`rust-analyzer`, `zls`, `ols`).
 */

#include "PolyglotLspClient.hpp"
#include "ClangdLspTextHelpers.hpp"

#include "../managers/ConfigManager.hpp"
#include "../project/ToolchainProjectDetector.hpp"
#include "../utils/ErrorLog.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace gridlock::core {

namespace polyglot_lsp {

PolyglotServerProfile profileForKind(PolyglotLspKind kind) {
  switch (kind) {
    case PolyglotLspKind::RustAnalyzer: {
      PolyglotServerProfile p;
      p.kind = PolyglotLspKind::RustAnalyzer;
      p.serverName = QStringLiteral("rust-analyzer");
      p.languageId = QStringLiteral("rust");
      p.extensions = {QStringLiteral("rs")};
      p.rootMarkers = {QStringLiteral("Cargo.toml"), QStringLiteral("rust-project.json"),
                       QStringLiteral("rust-toolchain.toml"), QStringLiteral(".git")};
      p.requiresTrust = true;
      return p;
    }
    case PolyglotLspKind::Zls: {
      PolyglotServerProfile p;
      p.kind = PolyglotLspKind::Zls;
      p.serverName = QStringLiteral("zls");
      p.languageId = QStringLiteral("zig");
      p.extensions = {QStringLiteral("zig"), QStringLiteral("zon")};
      p.rootMarkers = {QStringLiteral("build.zig"), QStringLiteral("build.zig.zon"),
                       QStringLiteral(".git")};
      p.requiresTrust = true;
      return p;
    }
    case PolyglotLspKind::Ols: {
      PolyglotServerProfile p;
      p.kind = PolyglotLspKind::Ols;
      p.serverName = QStringLiteral("ols");
      p.languageId = QStringLiteral("odin");
      p.extensions = {QStringLiteral("odin")};
      p.rootMarkers = {QStringLiteral("ols.json"), QStringLiteral(".git")};
      p.requiresTrust = true;
      return p;
    }
    case PolyglotLspKind::None:
      break;
  }
  return {};
}

PolyglotLspKind serverKindForFile(const QString& filePath) {
  const QString ext = QFileInfo(filePath.trimmed()).suffix().toLower();
  if (ext == QLatin1String("rs")) return PolyglotLspKind::RustAnalyzer;
  if (ext == QLatin1String("zig") || ext == QLatin1String("zon")) return PolyglotLspKind::Zls;
  if (ext == QLatin1String("odin")) return PolyglotLspKind::Ols;
  return PolyglotLspKind::None;
}

bool isSupportedFile(const QString& filePath) {
  return serverKindForFile(filePath) != PolyglotLspKind::None;
}

QString languageIdForFile(const QString& filePath) {
  const PolyglotLspKind kind = serverKindForFile(filePath);
  if (kind == PolyglotLspKind::None) return {};
  return profileForKind(kind).languageId;
}

QString discoverWorkspaceRoot(PolyglotLspKind kind,
                              const QString& filePath,
                              const QString& fallbackWorkspaceRoot) {
  const PolyglotServerProfile prof = profileForKind(kind);
  const QString trimmedFile = filePath.trimmed();
  if (!trimmedFile.isEmpty() && !prof.rootMarkers.isEmpty()) {
    const QFileInfo fi(trimmedFile);
    QDir dir(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
    for (int depth = 0; depth < 12; ++depth) {
      for (const QString& marker : prof.rootMarkers) {
        if (QFileInfo::exists(dir.filePath(marker))) {
          return QDir::cleanPath(dir.absolutePath());
        }
      }
      if (!dir.cdUp()) break;
    }
  }
  if (!fallbackWorkspaceRoot.trimmed().isEmpty()) {
    return QDir::cleanPath(fallbackWorkspaceRoot.trimmed());
  }
  if (!trimmedFile.isEmpty()) {
    const QFileInfo fi(trimmedFile);
    return QDir::cleanPath(fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
  }
  return QDir::currentPath();
}

QString resolveExecutable(PolyglotLspKind kind, const QString& configuredOverride) {
  const PolyglotServerProfile prof = profileForKind(kind);
  if (prof.serverName.isEmpty()) return {};

  QString candidate = configuredOverride.trimmed();
  if (candidate.isEmpty()) {
    const auto& cfg = ConfigManager::instance();
    if (kind == PolyglotLspKind::RustAnalyzer) candidate = cfg.globalRustAnalyzerPath().trimmed();
    else if (kind == PolyglotLspKind::Zls) candidate = cfg.globalZlsPath().trimmed();
    else if (kind == PolyglotLspKind::Ols) candidate = cfg.globalOlsPath().trimmed();
  }
  if (candidate.isEmpty()) candidate = prof.serverName;

  if (candidate.contains(QLatin1Char('/'))) {
    const QFileInfo fi(candidate);
    return (fi.exists() && fi.isFile() && fi.isExecutable()) ? fi.absoluteFilePath() : QString();
  }
  QString resolved = QStandardPaths::findExecutable(candidate);
  if (resolved.isEmpty()) {
    const QStringList extraDirs = {
        QDir::homePath() + QStringLiteral("/.cargo/bin"),
        QDir::homePath() + QStringLiteral("/.local/bin"),
        QStringLiteral("/usr/local/bin"),
        QStringLiteral("/usr/bin"),
    };
    resolved = QStandardPaths::findExecutable(candidate, extraDirs);
  }
  return resolved;
}

bool canSpawnForWorkspace(PolyglotLspKind kind,
                          const QString& workspaceRoot,
                          QString* outReason,
                          bool* outUseSafeMode) {
  if (outUseSafeMode) *outUseSafeMode = false;
  if (kind == PolyglotLspKind::None) {
    if (outReason) *outReason = QStringLiteral("No polyglot language server applies to this file.");
    return false;
  }
  const PolyglotServerProfile prof = profileForKind(kind);
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) {
    if (outReason) {
      *outReason = QStringLiteral("Workspace root is empty; refusing to spawn '%1'.").arg(prof.serverName);
    }
    return false;
  }

  auto& cfg = ConfigManager::instance();
  if (cfg.isWorkspaceTrusted(root)) {
    return true;
  }

  if (kind == PolyglotLspKind::RustAnalyzer && cfg.rustAnalyzerSafeMode()) {
    if (outUseSafeMode) *outUseSafeMode = true;
    return true;
  }

  if (outReason) {
    *outReason = QStringLiteral(
        "Workspace '%1' is untrusted; trust this workspace before starting '%2'.")
        .arg(root, prof.serverName);
  }
  return false;
}

QJsonObject buildInitializationOptions(PolyglotLspKind kind,
                                       const QString& workspaceRoot,
                                       bool safeMode) {
  if (kind == PolyglotLspKind::RustAnalyzer) {
    if (safeMode) {
      return QJsonObject{
          {QStringLiteral("cargo"),
           QJsonObject{{QStringLiteral("buildScripts"),
                        QJsonObject{{QStringLiteral("enable"), false}}}}},
          {QStringLiteral("procMacro"), QJsonObject{{QStringLiteral("enable"), false}}},
          {QStringLiteral("checkOnSave"), false},
      };
    }
    return QJsonObject{};
  }
  if (kind == PolyglotLspKind::Zls) {
    QJsonObject opts;
    if (!workspaceRoot.trimmed().isEmpty()) {
      const auto wsCfg = ToolchainProjectDetector::loadWorkspaceSettings(workspaceRoot);
      if (!wsCfg.zigPath.trimmed().isEmpty()) {
        opts.insert(QStringLiteral("zig_exe_path"), wsCfg.zigPath.trimmed());
      }
    }
    opts.insert(QStringLiteral("enable_autofix"), true);
    return opts;
  }
  if (kind == PolyglotLspKind::Ols) {
    return QJsonObject{
        {QStringLiteral("enable_code_action_invert_if"), true},
        {QStringLiteral("enable_document_symbols"), true},
        {QStringLiteral("enable_hover"), true},
        {QStringLiteral("enable_snippets"), false},
    };
  }
  return {};
}

QJsonObject buildInitializeCapabilitiesJson() {
  return QJsonObject{
      {QStringLiteral("general"),
       QJsonObject{{QStringLiteral("positionEncodings"), QJsonArray{QStringLiteral("utf-16")}}}},
      {QStringLiteral("workspace"),
       QJsonObject{
           {QStringLiteral("applyEdit"), true},
           {QStringLiteral("executeCommand"), QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("workspaceEdit"),
            QJsonObject{
                {QStringLiteral("documentChanges"), true},
                {QStringLiteral("resourceOperations"),
                 QJsonArray{QStringLiteral("create"), QStringLiteral("rename"),
                            QStringLiteral("delete")}},
                {QStringLiteral("failureHandling"), QStringLiteral("transactional")},
            }},
       }},
      {QStringLiteral("textDocument"),
       QJsonObject{
           {QStringLiteral("synchronization"),
            QJsonObject{{QStringLiteral("didSave"), true},
                        {QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("hover"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false},
                        {QStringLiteral("contentFormat"),
                         QJsonArray{QStringLiteral("markdown"), QStringLiteral("plaintext")}}}},
           {QStringLiteral("codeAction"), lsp_code_action::buildClientCapabilityJson()},
           {QStringLiteral("rename"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false},
                        {QStringLiteral("prepareSupport"), true}}},
           {QStringLiteral("references"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("formatting"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("rangeFormatting"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false}}},
           {QStringLiteral("documentSymbol"),
            QJsonObject{{QStringLiteral("dynamicRegistration"), false},
                        {QStringLiteral("hierarchicalDocumentSymbolSupport"), true}}},
       }},
  };
}

}  // namespace polyglot_lsp

PolyglotLspClient& PolyglotLspClient::instance() {
  static PolyglotLspClient s_instance;
  static const bool s_registered = []() {
    qAddPostRoutine([]() { PolyglotLspClient::instance().shutdownAll(); });
    return true;
  }();
  (void)s_registered;
  return s_instance;
}

PolyglotLspClient::PolyglotLspClient(QObject* parent) : ILspClient(parent) {
  registerServerProfile(QStringLiteral("rust-analyzer"),
                        polyglot_lsp::profileForKind(PolyglotLspKind::RustAnalyzer));
  registerServerProfile(QStringLiteral("zls"), polyglot_lsp::profileForKind(PolyglotLspKind::Zls));
  registerServerProfile(QStringLiteral("ols"), polyglot_lsp::profileForKind(PolyglotLspKind::Ols));

  connect(this, &PolyglotLspClient::codeActionsReady, this, &ILspClient::lspCodeActionsReady);
  connect(this, &PolyglotLspClient::codeActionResolved, this, &ILspClient::lspCodeActionResolved);
  connect(this, &PolyglotLspClient::commandExecuted, this, &ILspClient::lspCommandExecuted);
  connect(this, &PolyglotLspClient::workspaceEditApplied, this, &ILspClient::lspWorkspaceEditApplied);
  connect(this, &PolyglotLspClient::prepareRenameReady, this, &ILspClient::lspPrepareRenameReady);
  connect(this, &PolyglotLspClient::renameReady, this, &ILspClient::lspRenameReady);
  connect(this, &PolyglotLspClient::referencesReady, this, &ILspClient::lspReferencesReady);
  connect(this, &PolyglotLspClient::formattingReady, this, &ILspClient::lspFormattingReady);

  if (QCoreApplication::instance()) {
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
            [this]() { shutdownAll(); });
  }
}

PolyglotLspClient::~PolyglotLspClient() {
  if (QCoreApplication::instance()) {
    shutdownAll();
  } else {
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
      it.value().process = nullptr;
    }
  }
}

PolyglotLspKind PolyglotLspClient::serverKindForFile(const QString& filePath) {
  return polyglot_lsp::serverKindForFile(filePath);
}

QString PolyglotLspClient::serverIdForKind(PolyglotLspKind kind) {
  return polyglot_lsp::profileForKind(kind).serverName;
}

bool PolyglotLspClient::isSupportedFile(const QString& filePath) {
  return polyglot_lsp::isSupportedFile(filePath);
}

QString PolyglotLspClient::languageIdForFile(const QString& filePath) {
  return polyglot_lsp::languageIdForFile(filePath);
}

QJsonObject PolyglotLspClient::buildInitializeCapabilitiesJson() {
  return polyglot_lsp::buildInitializeCapabilitiesJson();
}

void PolyglotLspClient::registerServerProfile(const QString& serverId,
                                              const PolyglotServerProfile& profile) {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return;
  PolyglotServerProfile stored = profile;
  if (stored.serverName.trimmed().isEmpty()) stored.serverName = id;
  for (QString& ext : stored.extensions) {
    ext = ext.trimmed().toLower();
    while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
  }
  m_profiles.insert(id, stored);
  auto& sess = m_sessions[id];
  sess.serverId = id;
  sess.kind = stored.kind;
}

bool PolyglotLspClient::unregisterServerProfile(const QString& serverId) {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return false;
  bool removed = false;
  if (auto it = m_sessions.find(id); it != m_sessions.end()) {
    stopSession(it.value());
    m_sessions.erase(it);
    removed = true;
  }
  if (m_profiles.remove(id) > 0) removed = true;
  return removed;
}

std::optional<PolyglotServerProfile> PolyglotLspClient::serverProfile(const QString& serverId) const {
  const QString id = serverId.trimmed();
  if (id.isEmpty() || !m_profiles.contains(id)) return std::nullopt;
  return m_profiles.value(id);
}

bool PolyglotLspClient::canSpawnServerForWorkspace(const QString& serverId,
                                                   const QString& workspaceRoot,
                                                   QString* outReason) const {
  const auto profOpt = serverProfile(serverId);
  if (!profOpt.has_value()) {
    if (outReason) *outReason = QStringLiteral("Unknown LSP server profile '%1'.").arg(serverId);
    return false;
  }
  if (profOpt->kind != PolyglotLspKind::None) {
    return polyglot_lsp::canSpawnForWorkspace(profOpt->kind, workspaceRoot, outReason);
  }
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) {
    if (outReason) {
      *outReason = QStringLiteral("Workspace root is empty; refusing to spawn '%1'.").arg(profOpt->serverName);
    }
    return false;
  }
  if (profOpt->requiresTrust && !ConfigManager::instance().isWorkspaceTrusted(root)) {
    if (outReason) {
      *outReason = QStringLiteral("Workspace '%1' is untrusted; trust this workspace before starting '%2'.")
                       .arg(root, profOpt->serverName);
    }
    return false;
  }
  return true;
}

QStringList PolyglotLspClient::registeredServerIds() const {
  QStringList ids = m_sessions.keys();
  ids.sort();
  return ids;
}

bool PolyglotLspClient::hasServerSession(const QString& serverId) const {
  return m_sessions.contains(serverId.trimmed());
}

QString PolyglotLspClient::serverIdForFile(const QString& filePath) const {
  const QString ext = QFileInfo(filePath.trimmed()).suffix().toLower();
  if (ext.isEmpty()) return {};
  for (auto it = m_profiles.constBegin(); it != m_profiles.constEnd(); ++it) {
    if (it.value().extensions.contains(ext)) {
      return it.key();
    }
  }
  return {};
}

bool PolyglotLspClient::supportsFile(const QString& filePath) const {
  return !serverIdForFile(filePath).isEmpty();
}

QString PolyglotLspClient::fileLanguageId(const QString& filePath) const {
  const QString id = serverIdForFile(filePath);
  return id.isEmpty() ? QString() : m_profiles.value(id).languageId;
}

bool PolyglotLspClient::isRunning() const {
  for (auto it = m_sessions.constBegin(); it != m_sessions.constEnd(); ++it) {
    const ServerSession& s = it.value();
    if (s.testSendFn && s.serverInitialized) return true;
    if (s.process != nullptr && s.process->state() == QProcess::Running && s.serverInitialized) {
      return true;
    }
  }
  return false;
}

bool PolyglotLspClient::isRunningForFile(const QString& filePath) const {
  const ServerSession* s = sessionForId(serverIdForFile(filePath));
  if (!s) return false;
  if (s->testSendFn) return s->serverInitialized;
  return s->process != nullptr && s->process->state() == QProcess::Running && s->serverInitialized;
}

QJsonObject PolyglotLspClient::serverCapabilitiesForFile(const QString& filePath) const {
  const ServerSession* s = sessionForId(serverIdForFile(filePath));
  return s ? s->serverCapabilities : QJsonObject{};
}

QString PolyglotLspClient::activeWorkspaceRootForFile(const QString& filePath) const {
  const ServerSession* s = sessionForId(serverIdForFile(filePath));
  return s ? s->activeRootDir : QString();
}

PolyglotLspClient::ServerSession* PolyglotLspClient::sessionForId(const QString& serverId) {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return nullptr;
  auto it = m_sessions.find(id);
  return (it != m_sessions.end()) ? &it.value() : nullptr;
}

const PolyglotLspClient::ServerSession* PolyglotLspClient::sessionForId(
    const QString& serverId) const {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return nullptr;
  auto it = m_sessions.constFind(id);
  return (it != m_sessions.constEnd()) ? &it.value() : nullptr;
}

PolyglotLspClient::ServerSession* PolyglotLspClient::sessionFor(PolyglotLspKind kind) {
  return sessionForId(serverIdForKind(kind));
}

const PolyglotLspClient::ServerSession* PolyglotLspClient::sessionFor(PolyglotLspKind kind) const {
  return sessionForId(serverIdForKind(kind));
}

void PolyglotLspClient::setWorkspaceRoot(const QString& rootDir) {
  const QString clean =
      rootDir.trimmed().isEmpty() ? QString() : QDir::cleanPath(rootDir.trimmed());
  if (m_workspaceRoot == clean) return;
  m_workspaceRoot = clean;
  for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
    ServerSession& s = it.value();
    s.unavailableLogged = false;
    if ((s.process != nullptr || s.testSendFn) && s.activeRootDir != m_workspaceRoot) {
      stopSession(s);
    }
  }
}

void PolyglotLspClient::setExecutableOverride(PolyglotLspKind kind, const QString& exePath) {
  if (auto* s = sessionFor(kind)) {
    s->executableOverride = exePath.trimmed();
    s->unavailableLogged = false;
  }
}

bool PolyglotLspClient::isRunning(PolyglotLspKind kind) const {
  const auto* s = sessionFor(kind);
  if (!s) return false;
  if (s->testSendFn) return s->serverInitialized;
  return s->process != nullptr && s->process->state() == QProcess::Running && s->serverInitialized;
}

bool PolyglotLspClient::isInitialized(PolyglotLspKind kind) const {
  const auto* s = sessionFor(kind);
  return s != nullptr && s->serverInitialized;
}

bool PolyglotLspClient::isInitializedForFile(const QString& filePath) const {
  const ServerSession* s = sessionForId(serverIdForFile(filePath));
  return s != nullptr && s->serverInitialized;
}

QJsonObject PolyglotLspClient::serverCapabilities(PolyglotLspKind kind) const {
  const auto* s = sessionFor(kind);
  return s ? s->serverCapabilities : QJsonObject{};
}

QString PolyglotLspClient::activeWorkspaceRoot(PolyglotLspKind kind) const {
  const auto* s = sessionFor(kind);
  return s ? s->activeRootDir : QString();
}

void PolyglotLspClient::setTestTransport(PolyglotLspKind kind,
                                         const QString& workspaceRoot,
                                         TestSendFn sendFn) {
  auto* s = sessionFor(kind);
  if (!s) return;
  stopSession(*s);
  s->testSendFn = std::move(sendFn);
  s->activeRootDir = QDir::cleanPath(workspaceRoot);
}

void PolyglotLspClient::feedRawServerOutputForTest(PolyglotLspKind kind, const QByteArray& bytes) {
  auto* s = sessionFor(kind);
  if (!s || bytes.isEmpty()) return;
  const auto framed = s->framer.feed(bytes);
  for (const QByteArray& body : framed.payloads) {
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) dispatchIncomingMessage(*s, doc.object());
  }
}

void PolyglotLspClient::clearTestTransports() {
  for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
    it.value().testSendFn = {};
    stopSession(it.value());
  }
}

bool PolyglotLspClient::ensureServerInitialized(PolyglotLspKind kind, const QString& rootDir) {
  auto* s = sessionFor(kind);
  if (!s) return false;

  const QString targetRoot = !rootDir.trimmed().isEmpty()
                                 ? QDir::cleanPath(rootDir.trimmed())
                                 : (!m_workspaceRoot.isEmpty() ? m_workspaceRoot : QDir::currentPath());

  if (s->testSendFn) {
    if (s->handshakeSent && s->activeRootDir == targetRoot) return true;
    QString trustReason;
    bool useSafeMode = false;
    if (!polyglot_lsp::canSpawnForWorkspace(kind, targetRoot, &trustReason, &useSafeMode)) {
      emit statusMessage(trustReason);
      return false;
    }
    s->activeRootDir = targetRoot;
    const int initId = m_nextRequestId++;
    s->initializeRequestId = initId;
    s->handshakeSent = true;
    QJsonObject params{
        {QStringLiteral("processId"), static_cast<qint64>(QCoreApplication::applicationPid())},
        {QStringLiteral("rootUri"), lsp_code_action::toFileUri(targetRoot)},
        {QStringLiteral("capabilities"), buildInitializeCapabilitiesJson()},
    };
    const QJsonObject initOpts =
        polyglot_lsp::buildInitializationOptions(kind, targetRoot, useSafeMode);
    if (!initOpts.isEmpty()) params.insert(QStringLiteral("initializationOptions"), initOpts);
    sendFrame(*s,
              QJsonObject{
                  {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                  {QStringLiteral("id"), initId},
                  {QStringLiteral("method"), QStringLiteral("initialize")},
                  {QStringLiteral("params"), params},
              },
              true);
    return true;
  }

  if (s->process && s->process->state() == QProcess::Running && s->activeRootDir == targetRoot) {
    return true;
  }

  QString trustReason;
  bool useSafeMode = false;
  if (!polyglot_lsp::canSpawnForWorkspace(kind, targetRoot, &trustReason, &useSafeMode)) {
    if (!s->unavailableLogged) {
      s->unavailableLogged = true;
      glLogInfo("lsp", QStringLiteral("Polyglot LSP spawn blocked by workspace trust"), trustReason);
      emit statusMessage(trustReason);
    }
    return false;
  }

  const QString exe = polyglot_lsp::resolveExecutable(kind, s->executableOverride);
  if (exe.isEmpty()) {
    if (!s->unavailableLogged) {
      s->unavailableLogged = true;
      const QString name = polyglot_lsp::profileForKind(kind).serverName;
      glLogInfo("lsp", QStringLiteral("Polyglot LSP executable not found; using built-in AST fallback"),
                name);
    }
    return false;
  }

  stopSession(*s);
  s->activeRootDir = targetRoot;

  auto* proc = new QProcess(this);
  proc->setWorkingDirectory(targetRoot);
  const QPointer<PolyglotLspClient> self(this);
  const QString sessId = s->serverId;
  connect(proc, &QProcess::readyReadStandardOutput, this, [self, sessId]() {
    if (self) self->onProcessReadyRead(sessId);
  });
  connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [self, kind, sessId](int exitCode, QProcess::ExitStatus) {
            if (!self) return;
            if (auto* sess = self->sessionForId(sessId)) {
              sess->handshakeSent = false;
              sess->serverInitialized = false;
              sess->serverCapabilities = QJsonObject{};
              emit self->serverInitializedChanged(kind, false);
              glLogInfo("lsp", QStringLiteral("Polyglot LSP process exited"),
                        QStringLiteral("server=%1 exitCode=%2").arg(sessId).arg(exitCode));
            }
          });
  proc->start(exe, {});
  if (!proc->waitForStarted(1500)) {
    glLogWarn("lsp", QStringLiteral("Failed to launch polyglot LSP server"), exe);
    delete proc;
    return false;
  }
  s->process = proc;
  s->unavailableLogged = false;

  const int initId = m_nextRequestId++;
  s->initializeRequestId = initId;
  s->handshakeSent = true;
  QJsonObject params{
      {QStringLiteral("processId"), static_cast<qint64>(QCoreApplication::applicationPid())},
      {QStringLiteral("rootUri"), lsp_code_action::toFileUri(targetRoot)},
      {QStringLiteral("capabilities"), buildInitializeCapabilitiesJson()},
  };
  const QJsonObject initOpts =
      polyglot_lsp::buildInitializationOptions(kind, targetRoot, useSafeMode);
  if (!initOpts.isEmpty()) params.insert(QStringLiteral("initializationOptions"), initOpts);

  sendFrame(*s,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), initId},
                {QStringLiteral("method"), QStringLiteral("initialize")},
                {QStringLiteral("params"), params},
            },
            true);
  return true;
}

void PolyglotLspClient::shutdown(PolyglotLspKind kind) {
  if (auto* s = sessionFor(kind)) stopSession(*s);
}

void PolyglotLspClient::shutdownAll() {
  for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
    stopSession(it.value());
  }
}

void PolyglotLspClient::stopSession(ServerSession& session) {
  if (session.process) {
    session.process->disconnect(this);
    if (session.process->state() != QProcess::NotRunning) {
      if (session.process->isWritable()) session.process->closeWriteChannel();
      session.process->kill();
      session.process->waitForFinished(800);
    }
    delete session.process;
    session.process = nullptr;
  }
  const bool wasInit = session.serverInitialized;
  session.framer.clear();
  session.handshakeSent = false;
  session.serverInitialized = false;
  session.serverCapabilities = QJsonObject{};
  session.initializeRequestId = -1;
  session.pendingOutboundFrames.clear();
  session.openDocumentVersions.clear();
  session.rawDiagnosticsByFile.clear();
  session.pendingCodeActions.clear();
  session.pendingCodeResolves.clear();
  session.pendingCommands.clear();
  session.pendingHovers.clear();
  session.pendingPrepareRenames.clear();
  session.pendingRenames.clear();
  session.pendingReferences.clear();
  session.pendingFormattings.clear();
  session.pendingDocumentSymbols.clear();
  session.activeReqIdsByFile.clear();
  if (wasInit) emit serverInitializedChanged(session.kind, false);
}

void PolyglotLspClient::sendFrame(ServerSession& session,
                                  const QJsonObject& payload,
                                  bool allowBeforeInit) {
  const QByteArray framed = JsonRpcFramer::encode(payload);
  if (!allowBeforeInit && !session.serverInitialized) {
    session.pendingOutboundFrames.append(framed);
    return;
  }
  if (session.testSendFn) {
    session.testSendFn(framed);
    return;
  }
  if (session.process && session.process->state() == QProcess::Running) {
    session.process->write(framed);
  }
}

void PolyglotLspClient::flushPendingOutbound(ServerSession& session) {
  if (!session.serverInitialized || session.pendingOutboundFrames.isEmpty()) return;
  const QVector<QByteArray> queued = std::move(session.pendingOutboundFrames);
  session.pendingOutboundFrames.clear();
  for (const QByteArray& frame : queued) {
    if (session.testSendFn) {
      session.testSendFn(frame);
    } else if (session.process && session.process->state() == QProcess::Running) {
      session.process->write(frame);
    }
  }
}

void PolyglotLspClient::onProcessReadyRead(const QString& serverId) {
  auto* s = sessionForId(serverId);
  if (!s || !s->process) return;
  const QByteArray chunk = s->process->readAllStandardOutput();
  if (chunk.isEmpty()) return;
  const auto framed = s->framer.feed(chunk);
  for (const QByteArray& body : framed.payloads) {
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) dispatchIncomingMessage(*s, doc.object());
  }
}

void PolyglotLspClient::dispatchIncomingMessage(ServerSession& session, const QJsonObject& msg) {
  const bool hasMethod = msg.contains(QStringLiteral("method"));
  const bool hasId = msg.contains(QStringLiteral("id"));

  if (hasMethod && hasId) {
    handleServerRequest(session, msg);
    return;
  }
  if (hasMethod) {
    handleServerNotification(session, msg);
    return;
  }
  if (!hasId) return;

  const int reqId = msg.value(QStringLiteral("id")).toInt(-1);
  const bool hasError = msg.contains(QStringLiteral("error")) && msg.value(QStringLiteral("error")).isObject();
  const QString errMsg =
      hasError ? msg.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString()
               : QString();
  const QJsonValue resVal = msg.value(QStringLiteral("result"));

  if (reqId == session.initializeRequestId) {
    session.initializeRequestId = -1;
    if (!hasError && resVal.isObject()) {
      session.serverCapabilities = resVal.toObject().value(QStringLiteral("capabilities")).toObject();
      session.serverInitialized = true;
      sendFrame(session,
                QJsonObject{
                    {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                    {QStringLiteral("method"), QStringLiteral("initialized")},
                    {QStringLiteral("params"), QJsonObject{}},
                },
                true);
      flushPendingOutbound(session);
      emit serverInitializedChanged(session.kind, true);
    }
    return;
  }

  untrackFileRequest(session, reqId);

  if (session.pendingCodeActions.contains(reqId)) {
    const PendingCodeAction req = session.pendingCodeActions.take(reqId);
    const QVector<LspCodeActionItem> items =
        hasError ? QVector<LspCodeActionItem>{} : lsp_code_action::parseCodeActionsResult(resVal);
    emit codeActionsReady(req.seq, req.filePath, items, req.globalPos);
    return;
  }

  if (session.pendingCodeResolves.contains(reqId)) {
    const PendingCodeResolve req = session.pendingCodeResolves.take(reqId);
    const LspCodeActionItem merged =
        hasError ? req.baseItem : lsp_code_action::mergeResolvedCodeAction(req.baseItem, resVal);
    emit codeActionResolved(reqId, merged);
    return;
  }

  if (session.pendingCommands.contains(reqId)) {
    const PendingCommand req = session.pendingCommands.take(reqId);
    emit commandExecuted(reqId, req.command, !hasError, errMsg);
    return;
  }

  if (session.pendingHovers.contains(reqId)) {
    const PendingHover req = session.pendingHovers.take(reqId);
    const QString markdown =
        (!hasError && resVal.isObject()) ? detail::extractHoverMarkdown(resVal.toObject()) : QString();
    emit lspHoverReady(reqId, req.filePath, markdown, req.globalPos);
    return;
  }

  if (session.pendingPrepareRenames.contains(reqId)) {
    const PendingFileRequest req = session.pendingPrepareRenames.take(reqId);
    PolyglotPrepareRenameResult prep;
    if (hasError) {
      prep.errorMessage = errMsg;
    } else if (resVal.isObject()) {
      const QJsonObject obj = resVal.toObject();
      if (obj.contains(QStringLiteral("range"))) {
        prep.canRename = true;
        prep.range = LspRange::fromJson(obj.value(QStringLiteral("range")).toObject());
        prep.placeholder = obj.value(QStringLiteral("placeholder")).toString();
      } else if (obj.contains(QStringLiteral("start")) && obj.contains(QStringLiteral("end"))) {
        prep.canRename = true;
        prep.range = LspRange::fromJson(obj);
      } else if (obj.value(QStringLiteral("defaultBehavior")).toBool(false)) {
        prep.canRename = true;
      }
    }
    emit prepareRenameReady(reqId, req.filePath, prep);
    return;
  }

  if (session.pendingRenames.contains(reqId)) {
    const PendingFileRequest req = session.pendingRenames.take(reqId);
    const LspWorkspaceEdit edit =
        (!hasError && resVal.isObject()) ? LspWorkspaceEdit::fromJson(resVal.toObject())
                                         : LspWorkspaceEdit{};
    emit renameReady(reqId, req.filePath, edit, errMsg);
    return;
  }

  if (session.pendingReferences.contains(reqId)) {
    const PendingFileRequest req = session.pendingReferences.take(reqId);
    QVector<LspLocation> locs;
    if (!hasError && resVal.isArray()) {
      for (const QJsonValue& v : resVal.toArray()) {
        if (!v.isObject()) continue;
        const QJsonObject locObj = v.toObject();
        const QString p = lsp_code_action::normalizeUriOrPath(locObj.value(QStringLiteral("uri")).toString());
        const LspRange r = LspRange::fromJson(locObj.value(QStringLiteral("range")).toObject());
        if (!p.isEmpty()) {
          locs.append(LspLocation{p, r.start.line + 1, r.start.character, r.end.character});
        }
      }
    }
    emit referencesReady(reqId, req.filePath, locs, errMsg);
    return;
  }

  if (session.pendingFormattings.contains(reqId)) {
    const PendingFileRequest req = session.pendingFormattings.take(reqId);
    QVector<LspTextEdit> edits;
    if (!hasError && resVal.isArray()) {
      for (const QJsonValue& v : resVal.toArray()) {
        if (v.isObject()) edits.append(LspTextEdit::fromJson(v.toObject()));
      }
    }
    emit formattingReady(reqId, req.filePath, edits, errMsg);
    return;
  }

  if (session.pendingDocumentSymbols.contains(reqId)) {
    const PendingFileRequest req = session.pendingDocumentSymbols.take(reqId);
    emit documentSymbolsReady(reqId, req.filePath,
                              (!hasError && resVal.isArray()) ? resVal.toArray() : QJsonArray{});
  }
}

void PolyglotLspClient::handleServerRequest(ServerSession& session, const QJsonObject& msg) {
  const QString method = msg.value(QStringLiteral("method")).toString();
  const QJsonValue idVal = msg.value(QStringLiteral("id"));
  const QJsonObject params = msg.value(QStringLiteral("params")).toObject();

  if (method == QLatin1String("workspace/applyEdit")) {
    QString label;
    const LspWorkspaceEdit edit = lsp_code_action::parseWorkspaceApplyEditParams(params, &label);
    const auto res = WorkspaceEditApplier::applyWithRegisteredBuffers(
        edit, {}, WorkspaceEditApplier::ApplyOptions{session.activeRootDir, false});
    sendFrame(session,
              lsp_code_action::buildApplyEditResponseJson(idVal, res.success, res.errorMessage),
              true);
    emit workspaceEditApplied(label, res.modifiedFiles, res.modifiedDiskFiles, res.success,
                              res.errorMessage);
    return;
  }

  // Acknowledge workspace/configuration or client/registerCapability cleanly so servers do not stall.
  sendFrame(session,
            QJsonObject{
                {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), idVal},
                {QStringLiteral("result"), QJsonValue::Null},
            },
            true);
}

void PolyglotLspClient::handleServerNotification(ServerSession& session, const QJsonObject& msg) {
  const QString method = msg.value(QStringLiteral("method")).toString();
  if (method != QLatin1String("textDocument/publishDiagnostics")) return;
  const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
  const QString normPath =
      lsp_code_action::normalizeUriOrPath(params.value(QStringLiteral("uri")).toString());
  if (normPath.isEmpty()) return;
  const QJsonArray rawArr = params.value(QStringLiteral("diagnostics")).toArray();
  session.rawDiagnosticsByFile.insert(normPath, rawArr);

  QVector<LspDiagnostic> diags;
  diags.reserve(rawArr.size());
  for (const QJsonValue& v : rawArr) {
    if (!v.isObject()) continue;
    const QJsonObject d = v.toObject();
    const LspRange r = LspRange::fromJson(d.value(QStringLiteral("range")).toObject());
    diags.append(LspDiagnostic{
        r.start.line + 1,
        r.start.character,
        r.end.character,
        d.value(QStringLiteral("severity")).toInt(1),
        d.value(QStringLiteral("message")).toString(),
    });
  }
  emit diagnosticsReady(normPath, diags);
}

}  // namespace gridlock::core
