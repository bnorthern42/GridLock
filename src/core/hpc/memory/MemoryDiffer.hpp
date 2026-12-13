// Cross-rank memory comparison engine built over Linux `process_vm_readv`.

#pragma once

#include <sys/types.h>

#include <cstdint>
#include <vector>

namespace gridlock::core::hpc {

// Raw memory snapshots captured from two MPI ranks paired with their
// byte-level divergence mask.
struct CompareResult {
  // Bytes read from `baselinePid`.
  std::vector<uint8_t> baselineBuffer;
  // Bytes read from `targetPid`.
  std::vector<uint8_t> targetBuffer;
  // Bytewise inequality mask where `diffMask[i]` is true iff
  // `baselineBuffer[i] != targetBuffer[i]`.
  std::vector<bool> diffMask;
  // True only when both cross-process reads transferred the full requested
  // byte count.
  bool success{false};
};

// Compares identical virtual address ranges across two local MPI rank PIDs via
// `process_vm_readv` for `MemView` rank-diff highlighting.
//
// Requires `PTRACE_MODE_ATTACH_REALCREDS` permission on Linux; under restricted
// `kernel.yama.ptrace_scope >= 1`, reads from non-descendant PIDs fail cleanly
// with `success == false`.
class MemoryDiffer {
 public:
  // Reads `length` bytes at `remoteAddress` from both `baselinePid` and
  // `targetPid` and computes the bytewise `CompareResult::diffMask`.
  static CompareResult compareMemory(pid_t baselinePid,
                                     pid_t targetPid,
                                     void* remoteAddress,
                                     size_t length);
};

}  // namespace gridlock::core::hpc
