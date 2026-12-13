// Overflow-safe memory bounds verification before remote array and heatmap
// reads.
//
// Rejects null/guard-page base addresses, `size_t` / `uintptr_t` multiplication
// or addition wraparound, out-of-bounds slices, and transfers exceeding the
// `64 MiB` single-IPC read ceiling.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "../../models/VariableNode.hpp"

namespace gridlock {
namespace hpc {

// Stateless helper verifying offset, stride, element width, and allocation
// bounds prior to `process_vm_readv` or GDB/DAP memory transfers.
struct MemoryBoundsValidator {
  // Minimum accepted user-space virtual address, rejecting null and guard page
  // mappings (`0x0..0xfff`).
  static constexpr uintptr_t MIN_VALID_BASE_ADDRESS = 0x1000;
  // Maximum single-read IPC transfer size (`64 MiB`) permitted before
  // `process_vm_readv`.
  static constexpr size_t MAX_SAFE_IPC_BYTES = 64ULL * 1024ULL * 1024ULL;

  // Validates that `[requestedOffset, requestedOffset + requestedBytes)` is
  // overflow-safe, lies within `totalAllocatedBytes` at
  // `baseAddress >= MIN_VALID_BASE_ADDRESS`, and does not exceed
  // `MAX_SAFE_IPC_BYTES`, writing any rejection reason to `outWarning`.
  static bool validateBounds(uintptr_t baseAddress,
                             size_t totalAllocatedBytes,
                             size_t requestedOffset,
                             size_t requestedBytes,
                             std::string& outWarning);

  // Validates whether reading `renderCount` elements spaced by
  // `requestedStride` with width `elementSize` (`0` infers width from
  // `node->type`, defaulting to `1`) from `node` is overflow-safe and within
  // known allocation bounds, populating `outWarning` on failure.
  static bool isSafeToRender(gridlock::VariableNode* node,
                             size_t requestedStride,
                             size_t renderCount,
                             std::string& outWarning,
                             size_t elementSize = 0);
};

}  // namespace hpc
}  // namespace gridlock
