// Zero-copy cross-process memory reader backed by Linux `process_vm_readv`.
//
// Bypasses GDB/MI and DAP hex/base64 text serialization overhead when reading
// large contiguous arrays from local MPI rank processes.

#pragma once

#include <sys/types.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

// Reads contiguous byte and IEEE-754 `double` slices directly from a local
// target process virtual address space via `process_vm_readv`.
//
// Safe to invoke from worker threads (`DapCoordinator::dispatchAsyncHeatmapRead`).
// Returns an empty vector on `EPERM` (for example under Linux
// `kernel.yama.ptrace_scope >= 1`), `ESRCH`, `EFAULT`, or short reads so
// callers can fall back to debugger-protocol reads.
class NativeMemoryReader {
 public:
  // Reads `count` contiguous `double` elements starting at `baseAddress` from
  // local process `targetPid`, returning empty on error or short read.
  static std::vector<double> readDoubles(pid_t targetPid,
                                         uintptr_t baseAddress,
                                         size_t count);

  // Reads exactly `byteCount` raw bytes starting at `baseAddress` from local
  // process `targetPid`, returning empty on error or short read.
  static std::vector<uint8_t> readBytes(pid_t targetPid,
                                        uintptr_t baseAddress,
                                        size_t byteCount);
};
