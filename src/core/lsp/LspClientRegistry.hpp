/**
 * @file LspClientRegistry.hpp
 * @brief Central polymorphic registry routing source files to registered `ILspClient` backends.
 */

#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include "ILspClient.hpp"

namespace gridlock::core {

/**
 * @class LspClientRegistry
 * @brief Maintains ordered `ILspClient` registrations, routes file paths without concrete
 *        client switches, and aggregates unified async LSP signals for UI consumers.
 */
class LspClientRegistry : public QObject {
  Q_OBJECT

 public:
  /// @brief Returns the process-wide shared registry pre-populated with built-in LSP clients.
  static LspClientRegistry& instance();

  explicit LspClientRegistry(QObject* parent = nullptr);
  ~LspClientRegistry() override = default;

  /**
   * @brief Registers a non-owning @p client under its `serverId()`.
   * @param client Polymorphic LSP client; automatically unregistered if destroyed.
   * @param prepend When true, places @p client ahead of existing registrations (useful for scoped test overrides).
   */
  void registerClient(ILspClient* client, bool prepend = false);

  /// @brief Removes the registration matching @p serverId.
  void unregisterClient(const QString& serverId);

  /// @brief Removes the registration for @p client pointer.
  void unregisterClient(ILspClient* client);

  /// @brief Clears all registered clients and disconnects forwarded signals.
  void clear();

  /// @brief Restores the default built-in clients (`polyglot`, `fortls`, `clangd`).
  void registerBuiltinClients();

  /// @brief Returns the first registered `ILspClient` that `supportsFile(filePath)`, or `nullptr`.
  [[nodiscard]] ILspClient* clientForFile(const QString& filePath) const;

  /// @brief Returns the registered client matching @p serverId, or `nullptr`.
  [[nodiscard]] ILspClient* clientById(const QString& serverId) const;

  /// @brief Returns all currently registered clients in routing priority order.
  [[nodiscard]] QVector<ILspClient*> clients() const;

  /// @brief Returns the ordered `serverId()` list of all registered clients.
  [[nodiscard]] QStringList registeredServerIds() const;

  /// @brief Broadcasts `setWorkspaceRoot(rootDir)` to every registered client.
  void setWorkspaceRootAll(const QString& rootDir);

  /// @brief Broadcasts `shutdownClient()` to every registered client.
  void shutdownAll();

 signals:
  void hoverReady(int requestId,
                  const QString& filePath,
                  const QString& markdown,
                  const QPoint& globalPos);

  void referencesReady(int requestId,
                       const QString& filePath,
                       const QVector<gridlock::core::LspLocation>& locations,
                       const QString& errorMessage);

  void codeActionsReady(quint64 seq,
                        const QString& filePath,
                        const QVector<gridlock::core::LspCodeActionItem>& actions,
                        const QPoint& globalPos);

  void codeActionResolved(int requestId,
                          const gridlock::core::LspCodeActionItem& resolvedAction);

  void commandExecuted(int requestId,
                       const QString& command,
                       bool success,
                       const QString& errorMessage);

  void workspaceEditApplied(const QString& label,
                            const QStringList& modifiedFiles,
                            const QStringList& modifiedDiskFiles,
                            bool success,
                            const QString& errorMessage);

 private:
  struct Registration {
    QString serverId;
    QPointer<ILspClient> client;
    QVector<QMetaObject::Connection> connections;
  };

  void disconnectRegistration(Registration& reg);

  QVector<Registration> m_registrations;
};

}  // namespace gridlock::core
