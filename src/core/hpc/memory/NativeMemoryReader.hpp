/// @file NativeMemoryReader.hpp
/// @brief Zero-copy cross-process memory reader backed by Linux `process_vm_readv`.

#pragma once

#include <sys/types.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

/// @brief Reads contiguous byte and IEEE-754 `double` slices directly from a local target process virtual address space via `process_vm_readv`.
/// @par Threading & Platform Caveats
/// Bypasses GDB/MI and DAP hex/base64 text serialization overhead when reading large contiguous
/// arrays from local MPI rank processes. Safe to invoke from worker threads
/// (`DapCoordinator::dispatchAsyncHeatmapRead()`). Returns an empty vector on `EPERM` (for example
/// under Linux `kernel.yama.ptrace_scope >= 1`), `ESRCH`, `EFAULT`, or short reads so callers can
/// fall back to debugger-protocol reads.
class NativeMemoryReader {
 public:
  /// @brief Reads `count` contiguous `double` elements starting at `baseAddress` from local process `targetPid`.
  /// @param targetPid Target OS process ID.
  /// @param baseAddress Target virtual start address.
  /// @param count Number of `double` elements to read.
  /// @returns Decoded values, or empty on error or short read.
  static std::vector<double> readDoubles(pid_t targetPid,
                                         uintptr_t baseAddress,
                                         size_t count);

  /// @brief Detailed outcome of a local `process_vm_readv` exact byte read.
  struct NativeReadResult {
    std::vector<uint8_t> bytes;
    int errorCode = 0;
    bool partialRead = false;
    size_t bytesRead = 0;
    std::string errorDetail;
    [[nodiscard]] bool ok() const noexcept { return errorCode == 0 && !partialRead && !bytes.empty(); }
  };

  /// @brief Reads exactly `byteCount` raw bytes starting at `baseAddress` from local process `targetPid`.
  /// @param targetPid Target OS process ID.
  /// @param baseAddress Target virtual start address.
  /// @param byteCount Number of bytes to read.
  /// @returns Raw bytes, or empty on error or short read.
  static std::vector<uint8_t> readBytes(pid_t targetPid,
                                        uintptr_t baseAddress,
                                        size_t byteCount);

  /// @brief Reads exactly `byteCount` raw bytes and returns structured `errno` / partial-read diagnostics.
  static NativeReadResult readBytesDetailed(pid_t targetPid,
                                            uintptr_t baseAddress,
                                            size_t byteCount);
};
