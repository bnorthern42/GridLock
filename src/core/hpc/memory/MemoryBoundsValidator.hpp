/// @file MemoryBoundsValidator.hpp
/// @brief Overflow-safe memory bounds verification before remote array and heatmap reads.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "../../models/VariableNode.hpp"

namespace gridlock {
namespace hpc {

/// @brief Stateless helper verifying offset, stride, element width, and allocation bounds prior to `process_vm_readv` or GDB/DAP memory transfers.
/// @par Safety Bounds
/// Rejects null/guard-page base addresses (`< 0x1000`), `size_t`/`uintptr_t` multiplication or
/// addition wraparound, out-of-bounds slices, and transfers exceeding the `64 MiB` single-IPC read
/// ceiling.
struct MemoryBoundsValidator {
  /// @brief Minimum accepted user-space virtual address, rejecting null and guard page mappings (`0x0..0xfff`).
  static constexpr uintptr_t MIN_VALID_BASE_ADDRESS = 0x1000;
  /// @brief Maximum single-read IPC transfer size (`64 MiB`) permitted before `process_vm_readv`.
  static constexpr size_t MAX_SAFE_IPC_BYTES = 64ULL * 1024ULL * 1024ULL;

  /// @brief Validates that `[requestedOffset, requestedOffset + requestedBytes)` is overflow-safe and within `totalAllocatedBytes` at `baseAddress`.
  /// @param baseAddress Target virtual base address.
  /// @param totalAllocatedBytes Known total allocation size in bytes.
  /// @param requestedOffset Byte offset from `baseAddress`.
  /// @param requestedBytes Number of bytes requested.
  /// @param outWarning Output diagnostic reason populated on rejection.
  /// @returns True if the transfer is safe to execute.
  static bool validateBounds(uintptr_t baseAddress,
                             size_t totalAllocatedBytes,
                             size_t requestedOffset,
                             size_t requestedBytes,
                             std::string& outWarning);

  /// @brief Validates whether reading `renderCount` elements spaced by `requestedStride` with width `elementSize` from `node` is overflow-safe and within known allocation bounds.
  /// @param node Variable tree node describing base address and allocation metadata.
  /// @param requestedStride Element stride step.
  /// @param renderCount Number of elements to read.
  /// @param outWarning Output diagnostic reason populated on rejection.
  /// @param elementSize Explicit element byte width (`0` infers width from `node->type`, defaulting to `1`).
  /// @returns True if safe to read and render.
  static bool isSafeToRender(gridlock::VariableNode* node,
                             size_t requestedStride,
                             size_t renderCount,
                             std::string& outWarning,
                             size_t elementSize = 0);
};

}  // namespace hpc
}  // namespace gridlock
