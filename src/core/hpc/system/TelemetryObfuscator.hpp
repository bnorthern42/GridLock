/**
 * @file TelemetryObfuscator.hpp
 * @brief Constant-rate, MTU-padded telemetry packet shaper guarding SSH tunnels against traffic analysis.
 *
 * Buffers outgoing debugger telemetry and emits fixed `1400`-byte frames every `50 ms`
 * padded with random tail noise so bursty GDB/MI inspection patterns appear uniform on the wire.
 */

#pragma once

#include <mutex>
#include <queue>
#include <random>

#include <QByteArray>
#include <QObject>
#include <QTimer>

namespace gridlock::core {

/// @brief Shapes variable-length telemetry chunks into constant-rate, fixed-size `MTU_THRESHOLD` frames at 20 Hz.
///
/// @par Threading & Protocol Invariants
/// `pushData()` is thread-safe (`m_mutex`) for producer threads. `onFlush()` runs on the
/// owning Qt thread every `FLUSH_INTERVAL_MS` and emits a dummy padded frame whenever
/// `m_buffer` is empty.
class TelemetryObfuscator : public QObject {
  Q_OBJECT

 public:
  /// @brief Fixed Ethernet/SSH-friendly frame payload size in bytes (`1400`).
  static constexpr size_t MTU_THRESHOLD = 1400;
  /// @brief Constant periodic flush interval in milliseconds (`50 ms`, 20 Hz).
  static constexpr int FLUSH_INTERVAL_MS = 50;

  /// @brief Starts the periodic `FLUSH_INTERVAL_MS` flush timer and seeds the 64-bit PRNG for tail padding.
  explicit TelemetryObfuscator(QObject* parent = nullptr);

  /// @brief Stops the periodic flush timer on destruction.
  ~TelemetryObfuscator() override;

  /// @brief Appends raw telemetry bytes to the mutex-protected outbound buffer.
  /// @param data Raw telemetry payload bytes to queue for framed emission.
  void pushData(const QByteArray& data);

 signals:
  /// @brief Emitted every `FLUSH_INTERVAL_MS` with a length-prefixed frame padded to `MTU_THRESHOLD` bytes.
  void dataFlushed(const QByteArray& paddedData);

 private slots:
  void onFlush();

 private:
  QByteArray m_buffer;
  QTimer* m_timer = nullptr;
  std::mt19937_64 m_prng;
  std::mutex m_mutex;
};

}  // namespace gridlock::core
