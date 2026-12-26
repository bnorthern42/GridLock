/**
 * @file LspClientRegistry.cpp
 * @brief Implementation of `LspClientRegistry`.
 */

#include "LspClientRegistry.hpp"

#include "ClangdLspClient.hpp"
#include "FortlsLspClient.hpp"
#include "PolyglotLspClient.hpp"

namespace gridlock::core {

LspClientRegistry& LspClientRegistry::instance() {
  static LspClientRegistry s_instance;
  static const bool s_initialized = []() {
    s_instance.registerBuiltinClients();
    return true;
  }();
  (void)s_initialized;
  return s_instance;
}

LspClientRegistry::LspClientRegistry(QObject* parent) : QObject(parent) {}

void LspClientRegistry::registerBuiltinClients() {
  registerClient(&PolyglotLspClient::instance());
  registerClient(&FortlsLspClient::instance());
  registerClient(&ClangdLspClient::instance());
}

void LspClientRegistry::disconnectRegistration(Registration& reg) {
  for (const QMetaObject::Connection& conn : std::as_const(reg.connections)) {
    QObject::disconnect(conn);
  }
  reg.connections.clear();
}

void LspClientRegistry::registerClient(ILspClient* client, bool prepend) {
  if (!client) return;
  const QString id = client->serverId().trimmed();
  if (id.isEmpty()) return;

  unregisterClient(id);
  unregisterClient(client);

  Registration reg;
  reg.serverId = id;
  reg.client = client;
  reg.connections = {
      connect(client, &ILspClient::lspHoverReady, this, &LspClientRegistry::hoverReady),
      connect(client, &ILspClient::lspReferencesReady, this, &LspClientRegistry::referencesReady),
      connect(client, &ILspClient::lspCodeActionsReady, this, &LspClientRegistry::codeActionsReady),
      connect(client, &ILspClient::lspCodeActionResolved, this,
              &LspClientRegistry::codeActionResolved),
      connect(client, &ILspClient::lspCommandExecuted, this, &LspClientRegistry::commandExecuted),
      connect(client, &ILspClient::lspWorkspaceEditApplied, this,
              &LspClientRegistry::workspaceEditApplied),
      connect(client, &QObject::destroyed, this, [this, client]() { unregisterClient(client); }),
  };

  if (prepend) {
    m_registrations.prepend(std::move(reg));
  } else {
    m_registrations.append(std::move(reg));
  }
}

void LspClientRegistry::unregisterClient(const QString& serverId) {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return;
  for (int i = static_cast<int>(m_registrations.size()) - 1; i >= 0; --i) {
    if (m_registrations[i].serverId == id) {
      disconnectRegistration(m_registrations[i]);
      m_registrations.removeAt(i);
    }
  }
}

void LspClientRegistry::unregisterClient(ILspClient* client) {
  if (!client) return;
  for (int i = static_cast<int>(m_registrations.size()) - 1; i >= 0; --i) {
    if (m_registrations[i].client.data() == client || m_registrations[i].client.isNull()) {
      disconnectRegistration(m_registrations[i]);
      m_registrations.removeAt(i);
    }
  }
}

void LspClientRegistry::clear() {
  for (Registration& reg : m_registrations) {
    disconnectRegistration(reg);
  }
  m_registrations.clear();
}

ILspClient* LspClientRegistry::clientForFile(const QString& filePath) const {
  if (filePath.trimmed().isEmpty()) return nullptr;
  for (const Registration& reg : m_registrations) {
    if (reg.client && reg.client->supportsFile(filePath)) {
      return reg.client.data();
    }
  }
  return nullptr;
}

ILspClient* LspClientRegistry::clientById(const QString& serverId) const {
  const QString id = serverId.trimmed();
  if (id.isEmpty()) return nullptr;
  for (const Registration& reg : m_registrations) {
    if (reg.client && reg.serverId == id) {
      return reg.client.data();
    }
  }
  return nullptr;
}

QVector<ILspClient*> LspClientRegistry::clients() const {
  QVector<ILspClient*> out;
  out.reserve(m_registrations.size());
  for (const Registration& reg : m_registrations) {
    if (reg.client) out.append(reg.client.data());
  }
  return out;
}

QStringList LspClientRegistry::registeredServerIds() const {
  QStringList out;
  out.reserve(m_registrations.size());
  for (const Registration& reg : m_registrations) {
    if (reg.client) out.append(reg.serverId);
  }
  return out;
}

void LspClientRegistry::setWorkspaceRootAll(const QString& rootDir) {
  const QVector<ILspClient*> snapshot = clients();
  for (ILspClient* c : snapshot) {
    if (c) c->setWorkspaceRoot(rootDir);
  }
}

void LspClientRegistry::shutdownAll() {
  const QVector<ILspClient*> snapshot = clients();
  for (ILspClient* c : snapshot) {
    if (c) c->shutdownClient();
  }
}

}  // namespace gridlock::core
