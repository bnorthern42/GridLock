/// @file PluginVerifier.hpp
/// @brief Sandboxed post-build and CLI conformance verifier for GridLock C99 ABI v2.0 plugins.

#pragma once

#include <cstddef>
#include <cstdint>

#include <QString>
#include <QStringList>

namespace gridlock::core::plugins {

/// @brief Structured diagnostic summary returned by `PluginVerifier::verifyBinary()`.
struct PluginVerifyReport {
  /// @brief True when zero fatal conformance errors were encountered.
  bool passed = false;
  /// @brief Canonical or absolute path to the inspected plugin binary.
  QString libraryPath;
  /// @brief Descriptor `plugin_id_utf8` if valid.
  QString pluginId;
  /// @brief Descriptor `plugin_name_utf8` if valid.
  QString pluginName;
  /// @brief Descriptor `plugin_version_utf8` if valid.
  QString pluginVersion;
  /// @brief Reported descriptor `abi_major`.
  uint32_t abiMajor = 0u;
  /// @brief Reported descriptor `abi_minor`.
  uint32_t abiMinor = 0u;
  /// @brief Unfreed `core->alloc_bytes` block count remaining after `shutdown()`.
  int32_t outstandingAllocCount = 0;
  /// @brief Unfreed `core->alloc_bytes` byte total remaining after `shutdown()`.
  size_t outstandingBytes = 0u;
  /// @brief Valid actions committed during `gridlock_plugin_init`.
  int registeredActionCount = 0;
  /// @brief Non-fatal symbol visibility and `STB_GNU_UNIQUE` warnings.
  QStringList warnings;
  /// @brief Fatal ABI, missing-symbol, registration, lifecycle, or leak errors.
  QStringList errors;

  /// @brief Returns the number of unfreed bytes still live on the host heap after `shutdown()`.
  /// @returns Outstanding byte count.
  size_t outstandingAllocBytes() const noexcept { return outstandingBytes; }

  /// @brief Formats a human-readable pass, warning, and error summary suitable for CLI output.
  /// @returns Formatted diagnostic report string.
  QString formatSummary() const;
};

/// @brief Runs isolated symbol-hygiene, ABI v2.0 header, lifecycle, and heap-leak checks on a compiled plugin shared library.
class PluginVerifier {
 public:
  /// @brief Verifies `soPath` inside an isolated `PluginManager` and `PluginHostBridge` sandbox.
  /// @par Verification Pipeline
  /// Exercises `gridlock_plugin_init`, inspects ELF symbol hygiene for `STB_GNU_UNIQUE` exports,
  /// runs synthetic lifecycle hooks, verifies zero leaked `core->alloc_bytes` allocations after
  /// `shutdown()`, and populates `outReport` when non-null.
  /// @param soPath Path to the compiled shared library binary.
  /// @param outReport Optional structured report populated with warnings, errors, and leak metrics.
  /// @param allowInProcessLoad When false, runs static permissions/ELF/symbol verification only
  ///        without invoking `QLibrary::load()` (`dlopen()`) on unapproved binaries.
  /// @returns True when `errors` is empty.
  static bool verifyBinary(const QString& soPath, PluginVerifyReport* outReport = nullptr,
                           bool allowInProcessLoad = true);
};

}  // namespace gridlock::core::plugins
