// Sandboxed post-build and CLI conformance verifier for GridLock C99 ABI v2.0
// plugins.

#pragma once

#include <cstddef>
#include <cstdint>

#include <QString>
#include <QStringList>

namespace gridlock::core::plugins {

// Structured diagnostic summary returned by `PluginVerifier::verifyBinary()`.
struct PluginVerifyReport {
  // True when zero fatal conformance errors were encountered.
  bool passed = false;
  // Canonical or absolute path to the inspected plugin binary.
  QString libraryPath;
  // Descriptor `plugin_id_utf8` if valid.
  QString pluginId;
  // Descriptor `plugin_name_utf8` if valid.
  QString pluginName;
  // Descriptor `plugin_version_utf8` if valid.
  QString pluginVersion;
  // Reported descriptor `abi_major`.
  uint32_t abiMajor = 0u;
  // Reported descriptor `abi_minor`.
  uint32_t abiMinor = 0u;
  // Unfreed `core->alloc_bytes` block count remaining after `shutdown()`.
  int32_t outstandingAllocCount = 0;
  // Unfreed `core->alloc_bytes` byte total remaining after `shutdown()`.
  size_t outstandingBytes = 0u;
  // Valid actions committed during `gridlock_plugin_init`.
  int registeredActionCount = 0;
  // Non-fatal symbol visibility and `STB_GNU_UNIQUE` warnings.
  QStringList warnings;
  // Fatal ABI, missing-symbol, registration, lifecycle, or leak errors.
  QStringList errors;

  // Returns the number of unfreed bytes still live on the host heap after
  // `shutdown()`.
  size_t outstandingAllocBytes() const noexcept { return outstandingBytes; }

  // Formats a human-readable pass, warning, and error summary suitable for CLI
  // output.
  QString formatSummary() const;
};

// Runs isolated symbol-hygiene, ABI v2.0 header, lifecycle, and heap-leak
// checks on a compiled plugin shared library.
class PluginVerifier {
 public:
  // Verifies `soPath` inside an isolated `PluginManager` and `PluginHostBridge`
  // sandbox.
  //
  // Exercises `gridlock_plugin_init`, inspects ELF symbol hygiene for
  // `STB_GNU_UNIQUE` exports, runs synthetic lifecycle hooks, verifies zero
  // leaked `core->alloc_bytes` allocations after `shutdown()`, and populates
  // `outReport` when non-null. Returns true when `errors` is empty.
  static bool verifyBinary(const QString& soPath, PluginVerifyReport* outReport = nullptr);
};

}  // namespace gridlock::core::plugins
