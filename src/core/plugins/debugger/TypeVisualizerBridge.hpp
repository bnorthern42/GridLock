/**
 * @file TypeVisualizerBridge.hpp
 * @brief Registry and evaluator for C99 plugin custom variable type visualizers (`VariablesDockWidget`).
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "gridlock/plugin_api.h"

#include <cstdint>
#include <mutex>
#include <vector>

#include <QObject>
#include <QRegularExpression>
#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

struct VisualizerChildRow {
  QString name;
  QString value;
  QString type;
};

struct EvaluatedTypeVisualization {
  bool matched = false;
  QString summary;
  QVector<VisualizerChildRow> children;
};

/**
 * @class TypeVisualizerBridge
 * @brief Stores priority-sorted regex type visualizers and evaluates C99 callbacks safely.
 */
class TypeVisualizerBridge : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit TypeVisualizerBridge(QObject* parent = nullptr);
  ~TypeVisualizerBridge() override = default;

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  GridLockStatus registerVisualizer(uint32_t ownerPluginId,
                                    const QString& pluginIdStr,
                                    const gridlock_host_api_t* hostApi,
                                    const gridlock_type_visualizer_desc_t* desc);
  GridLockStatus unregisterVisualizer(uint32_t ownerPluginId, const QString& visualizerId);

  EvaluatedTypeVisualization evaluate(int32_t rank,
                                      const QString& name,
                                      const QString& expression,
                                      const QString& typeName,
                                      const QString& rawValue,
                                      uint64_t address = 0u) const;

  bool hasVisualizers() const;

 signals:
  void visualizersChanged();

 private:
  struct RegisteredTypeVisualizer {
    uint32_t ownerPluginId = 0u;
    QString pluginIdStr;
    QString visualizerId;
    QString typeRegexPattern;
    QRegularExpression compiledRegex;
    int32_t priority = 0;
    gridlock_type_visualizer_fn_t formatFn = nullptr;
    void* pluginCtx = nullptr;
    const gridlock_host_api_t* hostApi = nullptr;
  };

  mutable std::mutex m_mutex;
  std::vector<RegisteredTypeVisualizer> m_visualizers;
};

}  // namespace gridlock::core::plugins
