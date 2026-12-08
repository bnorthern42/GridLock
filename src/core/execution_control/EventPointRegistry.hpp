/**
 * @file EventPointRegistry.hpp
 * @brief Unified CRUD, multi-axis filtering, dependency chaining (`depends_on_id`),
 *        hit counting, and TOML/JSON preset serialization for all execution-control event points.
 */

#pragma once

#include "EventPointTypes.hpp"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::execution {

/** @brief Multi-axis query filter over `EventPointRegistry`. */
struct EventPointFilter {
  std::optional<EventPointType> type = std::nullopt;
  QString targetSubstring;
  std::optional<int> matchingRank = std::nullopt;
  std::optional<bool> enabledOnly = std::nullopt;
  QString groupName;
  bool dependentOnly = false;
};

/**
 * @class EventPointRegistry
 * @brief Thread-compatible central store unifying breakpoints, watchpoints, catchpoints,
 *        tracepoints, and MPI event points while keeping `SignalPolicyManager` and
 *        `CheckpointManager` cleanly decoupled as domain services.
 */
class EventPointRegistry : public QObject {
  Q_OBJECT

 public:
  explicit EventPointRegistry(QObject* parent = nullptr);
  ~EventPointRegistry() override = default;

  /** @brief Returns the shared process-wide `EventPointRegistry` instance. */
  static EventPointRegistry& instance();

  /** @brief Inserts `spec`, assigning a monotonic non-zero `id` and `displayCode` if unset. */
  uint64_t addEventPoint(EventPointSpec spec);

  /** @brief Updates an existing event point matching `spec.id`. */
  bool updateEventPoint(const EventPointSpec& spec);

  /** @brief Removes event point `id` and clears broken `dependsOnId` references. */
  bool removeEventPoint(uint64_t id);

  /** @brief Enables or disables event point `id` without deleting it. */
  bool setEventPointEnabled(uint64_t id, bool enabled);

  /** @brief Clears all event points and resets hit counters. */
  void clear();

  [[nodiscard]] size_t size() const noexcept { return static_cast<size_t>(m_items.size()); }
  [[nodiscard]] bool contains(uint64_t id) const noexcept;
  [[nodiscard]] std::optional<EventPointSpec> eventPoint(uint64_t id) const;
  [[nodiscard]] QVector<EventPointSpec> allEventPoints() const { return m_items; }
  [[nodiscard]] QVector<EventPointSpec> query(const EventPointFilter& filter) const;

  /** @brief Increments `hitCount` on `id` and returns the new 1-based hit count (`0` if missing). */
  uint64_t incrementHitCount(uint64_t id);

  /** @brief Resets `hitCount = 0` across one or all (`id == 0`) event points. */
  void resetHitCounts(uint64_t id = 0);

  /**
   * @brief Enables all currently disabled downstream event points whose `dependsOnId == upstreamId`.
   * @return List of newly enabled downstream event point IDs.
   */
  QVector<uint64_t> activateDependentsOf(uint64_t upstreamId);

  /** @brief Serializes all registered event points to a TOML preset document. */
  [[nodiscard]] QString exportToToml(const QString& presetName = QString()) const;

  /** @brief Imports event points from a TOML preset document. */
  bool importFromToml(const QString& tomlText, bool replaceExisting = true, QString* outError = nullptr);

  /** @brief Serializes all registered event points to a UTF-8 JSON preset document. */
  [[nodiscard]] QByteArray exportToJson(const QString& presetName = QString()) const;

  /** @brief Imports event points from a UTF-8 JSON preset document. */
  bool importFromJson(const QByteArray& jsonBytes, bool replaceExisting = true, QString* outError = nullptr);

  /** @brief Serializes only `EventPointType::Timepoint` entries for workspace/session persistence. */
  [[nodiscard]] QByteArray exportTimepointsToJson() const;

  /** @brief Restores persisted `EventPointType::Timepoint` entries without deleting other event points. */
  bool importTimepointsFromJson(const QByteArray& jsonBytes, bool replaceExistingTimepoints = true);

 signals:
  void eventPointAdded(uint64_t id);
  void eventPointUpdated(uint64_t id);
  void eventPointRemoved(uint64_t id);
  void eventPointSpecRemoved(const gridlock::core::execution::EventPointSpec& spec);
  void registryChanged();

 private:
  [[nodiscard]] QString allocateDisplayCode(EventPointType type);
  void advanceDisplayCodeCounter(EventPointType type, const QString& displayCode);
  void commitImportedEventPoints(QVector<EventPointSpec>& staged, bool replaceExisting);

  uint64_t m_nextId = 1;
  uint32_t m_nextSeqByType[7]{1, 1, 1, 1, 1, 1, 1};
  QVector<EventPointSpec> m_items;
};

}  // namespace gridlock::core::execution
