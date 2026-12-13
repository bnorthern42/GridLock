/// @file TypeVisualizerBridge.hpp
/// @brief Registry and evaluator for C99 plugin custom variable type visualizers surfaced in `VariablesDockWidget`.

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

/// @brief Single synthetic child row produced by a custom type visualizer.
struct VisualizerChildRow {
  /// @brief Child field or index label.
  QString name;
  /// @brief Formatted display value.
  QString value;
  /// @brief Optional child type label.
  QString type;
};

/// @brief Result of evaluating registered type visualizers against a debugger variable.
struct EvaluatedTypeVisualization {
  /// @brief True when a visualizer matched `typeName` and produced output.
  bool matched = false;
  /// @brief Replacement one-line summary shown in the variable tree's Value column.
  QString summary;
  /// @brief Optional synthetic child rows appended beneath the variable node.
  QVector<VisualizerChildRow> children;
};

/// @brief Stores priority-sorted regex type visualizers and evaluates their C99 formatting callbacks safely.
/// @par Concurrency
/// Snapshots matching entries under `m_mutex` and invokes C99 formatting callbacks without holding
/// the lock so visualizers can inspect debugger state re-entrantly without deadlocking.
class TypeVisualizerBridge : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs an empty visualizer bridge owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit TypeVisualizerBridge(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~TypeVisualizerBridge() override = default;

  /// @brief Removes all type visualizers registered by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all registered visualizers and emits `visualizersChanged()`.
  void clearAll() override;

  /// @brief Registers or updates a regex-matched type visualizer, keeping entries sorted by descending priority.
  /// @param ownerPluginId Numeric plugin ID of the registering plugin.
  /// @param pluginIdStr Canonical string ID of the registering plugin.
  /// @param hostApi Host API table pointer forwarded to the visualizer callback.
  /// @param desc C99 type visualizer descriptor.
  /// @returns `GRIDLOCK_OK` on success, or an error status if `desc` is invalid.
  GridLockStatus registerVisualizer(uint32_t ownerPluginId,
                                    const QString& pluginIdStr,
                                    const gridlock_host_api_t* hostApi,
                                    const gridlock_type_visualizer_desc_t* desc);

  /// @brief Removes `visualizerId` owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the owning plugin.
  /// @param visualizerId Identifier of the visualizer to remove.
  /// @returns `GRIDLOCK_OK` on removal, or `GRIDLOCK_ERR_NOT_FOUND` if absent.
  GridLockStatus unregisterVisualizer(uint32_t ownerPluginId, const QString& visualizerId);

  /// @brief Evaluates the highest-priority visualizer matching `typeName` for the variable on `rank`.
  /// @param rank Target MPI rank index.
  /// @param name Variable name.
  /// @param expression Evaluation expression string.
  /// @param typeName Debugger-reported C/C++ type name.
  /// @param rawValue Raw formatted value string from the backend.
  /// @param address Target memory address of the variable (`0` if unavailable).
  /// @returns Evaluation result with `matched == false` when none applies or the callback declines.
  EvaluatedTypeVisualization evaluate(int32_t rank,
                                      const QString& name,
                                      const QString& expression,
                                      const QString& typeName,
                                      const QString& rawValue,
                                      uint64_t address = 0u) const;

  /// @brief Returns true when at least one type visualizer is currently registered.
  /// @returns True if one or more visualizers are active.
  bool hasVisualizers() const;

 signals:
  /// @brief Emitted whenever visualizers are registered, unregistered, or cleared.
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
