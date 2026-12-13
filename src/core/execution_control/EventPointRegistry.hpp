// Unified CRUD store, multi-axis filtering, dependency chaining
// (`dependsOnId`), hit counting, and TOML/JSON preset serialization for all
// execution-control event points.

#pragma once

#include "EventPointTypes.hpp"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::execution {

// Multi-axis query filter over `EventPointRegistry::query()`.
struct EventPointFilter {
  // Optional exact category filter.
  std::optional<EventPointType> type = std::nullopt;
  // Case-insensitive substring matched against target, file, or symbol.
  QString targetSubstring;
  // Optional MPI rank that must match `EventPointSpec::scope`.
  std::optional<int> matchingRank = std::nullopt;
  // Optional enabled-state filter.
  std::optional<bool> enabledOnly = std::nullopt;
  // Optional exact `groupName` filter.
  QString groupName;
  // When true, match only event points with `dependsOnId != 0`.
  bool dependentOnly = false;
};

// Central GUI-thread registry unifying breakpoints, watchpoints, catchpoints,
// tracepoints, MPI event points, and Timepoints while keeping signal policies
// and `CheckpointManager` decoupled as independent services.
//
// `commitImportedEventPoints()` remaps preset `dependsOnId` references onto
// newly allocated monotonic IDs and emits per-item removal/addition signals so
// debugger backends synchronize backend breakpoints cleanly on preset import.
class EventPointRegistry : public QObject {
  Q_OBJECT

 public:
  // Constructs an empty registry owned by `parent`.
  explicit EventPointRegistry(QObject* parent = nullptr);

  // Default virtual destructor.
  ~EventPointRegistry() override = default;

  // Returns the process-wide shared `EventPointRegistry` singleton.
  static EventPointRegistry& instance();

  // Inserts `spec`, assigning a monotonic non-zero `id` and `displayCode` if
  // unset, and returns the assigned ID.
  uint64_t addEventPoint(EventPointSpec spec);

  // Replaces the stored entry matching `spec.id`, returning false if absent.
  bool updateEventPoint(const EventPointSpec& spec);

  // Removes event point `id` and clears dangling `dependsOnId` references on
  // downstream entries.
  bool removeEventPoint(uint64_t id);

  // Toggles `enabled` on event point `id` without removing it.
  bool setEventPointEnabled(uint64_t id, bool enabled);

  // Removes all event points and resets per-type display code counters.
  void clear();

  // Returns the total number of registered event points.
  [[nodiscard]] size_t size() const noexcept { return static_cast<size_t>(m_items.size()); }
  // Returns true if an entry with `id` exists.
  [[nodiscard]] bool contains(uint64_t id) const noexcept;
  // Returns a copy of event point `id`, or `std::nullopt` if absent.
  [[nodiscard]] std::optional<EventPointSpec> eventPoint(uint64_t id) const;
  // Returns a snapshot vector of all registered event points.
  [[nodiscard]] QVector<EventPointSpec> allEventPoints() const { return m_items; }
  // Returns all event points satisfying every populated predicate in `filter`.
  [[nodiscard]] QVector<EventPointSpec> query(const EventPointFilter& filter) const;

  // Increments `hitCount` on `id` and returns the new 1-based hit count (`0`
  // when `id` is not found).
  uint64_t incrementHitCount(uint64_t id);

  // Resets `hitCount` to `0` on `id`, or across every event point when
  // `id == 0`.
  void resetHitCounts(uint64_t id = 0);

  // Enables all disabled downstream event points whose
  // `dependsOnId == upstreamId` and returns their newly activated IDs.
  QVector<uint64_t> activateDependentsOf(uint64_t upstreamId);

  // Serializes all registered event points to a TOML preset document.
  [[nodiscard]] QString exportToToml(const QString& presetName = QString()) const;

  // Imports event points from `tomlText`, optionally replacing existing entries
  // and reporting parse errors through `outError`.
  bool importFromToml(const QString& tomlText, bool replaceExisting = true, QString* outError = nullptr);

  // Serializes all registered event points to a UTF-8 JSON preset document.
  [[nodiscard]] QByteArray exportToJson(const QString& presetName = QString()) const;

  // Imports event points from UTF-8 `jsonBytes`, optionally replacing existing
  // entries and reporting parse errors through `outError`.
  bool importFromJson(const QByteArray& jsonBytes, bool replaceExisting = true, QString* outError = nullptr);

  // Serializes only `EventPointType::Timepoint` entries for workspace/session
  // persistence.
  [[nodiscard]] QByteArray exportTimepointsToJson() const;

  // Restores persisted `EventPointType::Timepoint` entries without removing
  // non-timepoint event points.
  bool importTimepointsFromJson(const QByteArray& jsonBytes, bool replaceExistingTimepoints = true);

 signals:
  // Emitted after `id` is inserted into the registry.
  void eventPointAdded(uint64_t id);
  // Emitted after `id` is modified or toggled.
  void eventPointUpdated(uint64_t id);
  // Emitted after `id` is removed from the registry.
  void eventPointRemoved(uint64_t id);
  // Emitted with the full removed `spec` so backends can remove paired target
  // breakpoints before state is lost.
  void eventPointSpecRemoved(const gridlock::core::execution::EventPointSpec& spec);
  // Emitted after any add, update, remove, clear, or import operation.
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
