#pragma once

/**
 * @file MemoryRankDiffCoordinator.hpp
 * @brief Asynchronous multi-rank and multi-thread memory diff coordinator for `MemView`.
 *
 * Resolves hex/register/symbolic addresses per rank or thread, performs off-GUI-thread
 * exact-byte `process_vm_readv` reads with structured `errno` reporting, falls back cleanly
 * to async per-rank `IBackendCoordinator::readMemory`, and drops stale async replies via
 * a monotonic request generation counter.
 */

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>

#include "../../../core/hpc/IBackendCoordinator.hpp"
#include "../../../core/hpc/memory/NativeMemoryReader.hpp"

namespace gridlock::ui {

enum class MemoryCompareScope {
  Ranks,
  Threads,
};

struct MemoryDiffTargetEntry {
  int rank = 0;
  int threadId = -1;
  QString label;
  uint64_t resolvedAddress = 0;
  QByteArray bytes;
  QString error;
  bool isBaseline = false;

  [[nodiscard]] bool ok() const noexcept { return error.isEmpty() && !bytes.isEmpty(); }
};

struct MemoryDiffBatchResult {
  uint64_t generation = 0;
  MemoryCompareScope scope = MemoryCompareScope::Ranks;
  QString expression;
  int requestedLength = 0;
  MemoryDiffTargetEntry baseline;
  QVector<MemoryDiffTargetEntry> targets;
};

struct MemoryDiffRequest {
  MemoryCompareScope scope = MemoryCompareScope::Ranks;
  int baselineRank = 0;
  int baselineThreadId = 0;
  QVector<int> targetIds;  // Target ranks (Ranks scope) or thread IDs on baselineRank (Threads scope).
  QString addressExpression;
  int length = 256;
};

class MemoryRankDiffCoordinator : public QObject {
  Q_OBJECT

 public:
  static constexpr int kMaxDiffTabs = 16;
  static constexpr int kMaxDiffBytes = 4096;

  using RegisterResolverFn = std::function<uint64_t(int rank, const QString& expr, bool* okOut)>;
  using RankStoppedCheckFn = std::function<bool(int rank)>;
  using PidResolverFn = std::function<qint64(int rank)>;
  using NativeByteReaderFn = std::function<NativeMemoryReader::NativeReadResult(
      pid_t pid, uintptr_t address, size_t byteCount)>;

  explicit MemoryRankDiffCoordinator(QObject* parent = nullptr);
  ~MemoryRankDiffCoordinator() override = default;

  void setBackendCoordinator(::IBackendCoordinator* coordinator);
  void setRegisterResolver(RegisterResolverFn fn) { m_registerResolver = std::move(fn); }
  void setRankStoppedCheck(RankStoppedCheckFn fn) { m_rankStoppedCheck = std::move(fn); }
  void setPidResolver(PidResolverFn fn) { m_pidResolver = std::move(fn); }
  void setNativeByteReader(NativeByteReaderFn fn) { m_nativeReader = std::move(fn); }
  void setIsSingleAdapterDap(bool isDap) noexcept { m_isSingleAdapterDap = isDap; }

  /// @brief Starts a new asynchronous comparison batch, invalidating any earlier in-flight batch.
  uint64_t startComparison(const MemoryDiffRequest& request);

  /// @brief Cancels any in-flight comparison so late async replies are ignored.
  void cancel();

  [[nodiscard]] uint64_t currentGeneration() const noexcept { return m_generation; }

  /// @brief Parses `"1"`, `"1,2,3"`, `"0-7"`, or `"all"` into unique IDs excluding @p baselineId, capped at @p maxTabs.
  static QVector<int> parseTargetSpec(const QString& spec,
                                      int baselineId,
                                      int maxCount,
                                      int maxTabs = kMaxDiffTabs);

 signals:
  void diffCompleted(const gridlock::ui::MemoryDiffBatchResult& result);

 private:
  struct PendingItem {
    MemoryDiffTargetEntry entry;
    bool addrResolved = false;
    bool done = false;
    bool awaitingEval = false;
    bool awaitingMemRead = false;
  };

  void startAddressResolution(uint64_t gen, int itemIndex);
  void beginMemoryRead(uint64_t gen, int itemIndex);
  void dispatchBackendMemoryFallback(uint64_t gen, int itemIndex, const QString& nativeErr);
  void onExpressionEvaluated(int rankId, const QString& expr, const QString& result);
  void onBackendMemoryRead(int rankId, const QString& address, const QByteArray& data);
  void finishIfComplete(uint64_t gen);
  static uint64_t parseHexOrDecAddress(const QString& text, bool* okOut = nullptr);

  QPointer<::IBackendCoordinator> m_coordinator;
  RegisterResolverFn m_registerResolver;
  RankStoppedCheckFn m_rankStoppedCheck;
  PidResolverFn m_pidResolver;
  NativeByteReaderFn m_nativeReader;
  bool m_isSingleAdapterDap = false;

  uint64_t m_generation = 0;
  MemoryCompareScope m_activeScope = MemoryCompareScope::Ranks;
  QString m_activeExpr;
  int m_activeLength = 0;
  QVector<PendingItem> m_items;  // Index 0 is baseline; indices 1..N are targets.
};

}  // namespace gridlock::ui
