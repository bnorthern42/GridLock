/// @file MemoryExporter.hpp
/// @brief Exports captured target memory buffers to structured 2D CSV matrices or raw binary files.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::hpc {

/// @brief Scalar element type used when unpacking a raw byte buffer into CSV cells.
enum class DataType {
  /// @brief 32-bit signed two's-complement integer (`int32_t`).
  Int32,
  /// @brief 32-bit IEEE-754 single-precision float (`float`).
  Float,
  /// @brief 64-bit IEEE-754 double-precision float (`double`).
  Double
};

/// @brief Serializes captured target memory buffers to disk for offline analysis.
class MemoryExporter {
 public:
  /// @brief Unpacks `buffer` as a row-major `rows x cols` matrix of `type` and writes comma-separated values to `filePath`.
  /// @param filePath Destination CSV file path.
  /// @param buffer Raw captured target memory bytes.
  /// @param rows Matrix row count.
  /// @param cols Matrix column count.
  /// @param type Element scalar interpretation.
  /// @returns False on dimension mismatch or I/O failure.
  static bool exportToCsv(const std::string& filePath,
                          const std::vector<uint8_t>& buffer,
                          int rows,
                          int cols,
                          DataType type);

  /// @brief Writes raw bytes `buffer` verbatim to `filePath` in binary mode.
  /// @param filePath Destination binary file path.
  /// @param buffer Raw byte buffer to write.
  /// @returns True on write success.
  static bool exportToBinary(const std::string& filePath,
                             const std::vector<uint8_t>& buffer);
};

}  // namespace gridlock::core::hpc
