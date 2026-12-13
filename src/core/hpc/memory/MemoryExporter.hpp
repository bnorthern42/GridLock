// Exports captured target memory buffers to structured 2D CSV matrices or raw
// binary files.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::hpc {

// Scalar element type used when unpacking a raw byte buffer into CSV cells.
enum class DataType {
  // 32-bit signed two's-complement integer (`int32_t`).
  Int32,
  // 32-bit IEEE-754 single-precision float (`float`).
  Float,
  // 64-bit IEEE-754 double-precision float (`double`).
  Double
};

// Serializes captured target memory buffers to disk for offline analysis.
class MemoryExporter {
 public:
  // Unpacks `buffer` as a row-major `rows x cols` matrix of `type` and writes
  // comma-separated values to `filePath`, returning false on dimension or I/O
  // failure.
  static bool exportToCsv(const std::string& filePath,
                          const std::vector<uint8_t>& buffer,
                          int rows,
                          int cols,
                          DataType type);

  // Writes raw bytes `buffer` verbatim to `filePath` in binary mode.
  static bool exportToBinary(const std::string& filePath,
                             const std::vector<uint8_t>& buffer);
};

}  // namespace gridlock::core::hpc
