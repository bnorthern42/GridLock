// Registry and evaluator for C99 plugin custom variable type visualizers
// surfaced in `VariablesDockWidget`.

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

// Single synthetic child row produced by a custom type visualizer.
struct VisualizerChildRow {
  // Child field or index label.
  QString name;
  // Formatted display value.
  QString value;
  // Optional child type label.
  QString type;
};

// Result of evaluating registered type visualizers against a debugger variable.
struct EvaluatedTypeVisualization {
  // True when a visualizer matched `typeName` and produced output.
  bool matched = false;
  // Replacement one-line summary shown in the variable tree's Value column.
  QString summary;
  // Optional synthetic child rows appended beneath the variable node.
  QVector<VisualizerChildRow> children;
};

// Stores priority-sorted regex type visualizers and evaluates their C99
// formatting callbacks safely without holding `m_mutex` during callback
// execution.
class TypeVisualizerBridge : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs an empty visualizer bridge owned by `parent`.
  explicit TypeVisualizerBridge(QObject* parent = nullptr);

  // Default virtual destructor.
  ~TypeVisualizerBridge() override = default;

  // Removes all type visualizers registered by `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Clears all registered visualizers and emits `visualizersChanged()`.
  void clearAll() override;

  // Registers or updates a regex-matched type visualizer described by `desc`,
  // keeping entries sorted by descending priority.
  GridLockStatus registerVisualizer(uint32_t ownerPluginId,
                                    const QString& pluginIdStr,
                                    const gridlock_host_api_t* hostApi,
                                    const gridlock_type_visualizer_desc_t* desc);

  // Removes `visualizerId` owned by `ownerPluginId`.
  GridLockStatus unregisterVisualizer(uint32_t ownerPluginId, const QString& visualizerId);

  // Evaluates the highest-priority visualizer matching `typeName` for the
  // variable on `rank`, returning `matched == false` when none applies or the
  // callback declines.
  EvaluatedTypeVisualization evaluate(int32_t rank,
                                      const QString& name,
                                      const QString& expression,
                                      const QString& typeName,
                                      const QString& rawValue,
                                      uint64_t address = 0u) const;

  // Returns true when at least one type visualizer is currently registered.
  bool hasVisualizers() const;

 signals:
  // Emitted whenever visualizers are registered, unregistered, or cleared.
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
