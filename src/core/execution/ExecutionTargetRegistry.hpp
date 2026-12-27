/**
 * @file ExecutionTargetRegistry.hpp
 * @brief Singleton registry of built-in and custom `IExecutionTargetProvider` implementations.
 */

#pragma once

#include "IExecutionTargetProvider.hpp"

#include <functional>
#include <memory>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::execution {

/**
 * @class ExecutionTargetRegistry
 * @brief Manages ordered execution target providers (`local`, `container`, `lxd_lxc`, `remote`,
 *        and extensible custom targets such as Apptainer/Singularity or cluster launchers).
 */
class ExecutionTargetRegistry {
 public:
  using WidgetFactoryFn = std::function<QWidget*(QWidget* parent)>;

  /// @brief Returns the process-wide singleton pre-populated with built-in providers.
  static ExecutionTargetRegistry& instance();

  ExecutionTargetRegistry();

  /// @brief Registers or replaces an execution target provider by `provider->id()`.
  void registerProvider(std::shared_ptr<IExecutionTargetProvider> provider);

  /// @brief Unregisters the provider matching @p id.
  void unregisterProvider(const QString& id);

  /// @brief Returns all registered providers in display order.
  [[nodiscard]] QVector<std::shared_ptr<IExecutionTargetProvider>> providers() const;

  /// @brief Returns ordered provider IDs.
  [[nodiscard]] QStringList providerIds() const;

  /// @brief Looks up a provider by @p id (case-insensitive), or `nullptr`.
  [[nodiscard]] IExecutionTargetProvider* providerById(const QString& id) const;

  /// @brief Registers a UI widget factory for @p targetId (decouples `gridlock_core` from `Qt6Widgets`).
  void registerWidgetFactory(const QString& targetId, WidgetFactoryFn factory);

  /// @brief Creates an embeddable settings widget for @p targetId, or `nullptr` if none is needed.
  [[nodiscard]] QWidget* createSettingsWidget(const QString& targetId, QWidget* parent) const;

 private:
  void registerBuiltins();

  QVector<std::shared_ptr<IExecutionTargetProvider>> m_providers;
  QHash<QString, WidgetFactoryFn> m_widgetFactories;
};

}  // namespace gridlock::core::execution
