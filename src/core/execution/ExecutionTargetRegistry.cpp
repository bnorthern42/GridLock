/**
 * @file ExecutionTargetRegistry.cpp
 * @brief Implementation of `ExecutionTargetRegistry` and built-in target registration.
 */

#include "ExecutionTargetRegistry.hpp"

#include "ContainerExecutionTarget.hpp"
#include "LocalExecutionTarget.hpp"
#include "LxdLxcExecutionTarget.hpp"
#include "RemoteExecutionTarget.hpp"

namespace gridlock::core::execution {

ExecutionTargetRegistry& ExecutionTargetRegistry::instance() {
  static ExecutionTargetRegistry s_instance;
  return s_instance;
}

ExecutionTargetRegistry::ExecutionTargetRegistry() {
  registerBuiltins();
}

void ExecutionTargetRegistry::registerBuiltins() {
  registerProvider(std::make_shared<LocalExecutionTarget>());
  registerProvider(std::make_shared<ContainerExecutionTarget>());
  registerProvider(std::make_shared<LxdLxcExecutionTarget>());
  registerProvider(std::make_shared<RemoteExecutionTarget>());
}

void ExecutionTargetRegistry::registerProvider(std::shared_ptr<IExecutionTargetProvider> provider) {
  if (!provider) return;
  const QString key = provider->id().trimmed().toLower();
  if (key.isEmpty()) return;
  for (int i = 0; i < m_providers.size(); ++i) {
    if (m_providers[i] && m_providers[i]->id().trimmed().toLower() == key) {
      m_providers[i] = std::move(provider);
      return;
    }
  }
  m_providers.append(std::move(provider));
}

void ExecutionTargetRegistry::unregisterProvider(const QString& id) {
  const QString key = id.trimmed().toLower();
  for (int i = static_cast<int>(m_providers.size()) - 1; i >= 0; --i) {
    if (m_providers[i] && m_providers[i]->id().trimmed().toLower() == key) {
      m_providers.removeAt(i);
    }
  }
}

QVector<std::shared_ptr<IExecutionTargetProvider>> ExecutionTargetRegistry::providers() const {
  return m_providers;
}

QStringList ExecutionTargetRegistry::providerIds() const {
  QStringList ids;
  ids.reserve(m_providers.size());
  for (const auto& p : m_providers) {
    if (p) ids.append(p->id());
  }
  return ids;
}

IExecutionTargetProvider* ExecutionTargetRegistry::providerById(const QString& id) const {
  const QString key = id.trimmed().toLower();
  for (const auto& p : m_providers) {
    if (p && p->id().trimmed().toLower() == key) return p.get();
  }
  return nullptr;
}

void ExecutionTargetRegistry::registerWidgetFactory(const QString& targetId, WidgetFactoryFn factory) {
  const QString key = targetId.trimmed().toLower();
  if (key.isEmpty()) return;
  if (!factory) {
    m_widgetFactories.remove(key);
    return;
  }
  m_widgetFactories.insert(key, std::move(factory));
}

QWidget* ExecutionTargetRegistry::createSettingsWidget(const QString& targetId, QWidget* parent) const {
  const QString key = targetId.trimmed().toLower();
  if (auto* p = providerById(key)) {
    if (QWidget* w = p->createSettingsWidget(parent)) return w;
  }
  const auto it = m_widgetFactories.constFind(key);
  if (it != m_widgetFactories.constEnd() && it.value()) {
    return it.value()(parent);
  }
  return nullptr;
}

}  // namespace gridlock::core::execution
