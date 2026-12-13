/// @file RemoteTargetConfig.hpp
/// @brief Remote `gdbserver` / QEMU endpoint descriptors, port-range expansion, and versioned `remote.toml` preset serialization.

#pragma once

#include <utility>

#include <QList>
#include <QString>

namespace gridlock {

/// @brief Connection descriptor for a single remote `gdbserver` or `qemu-user -g` stub.
struct RemoteTargetSpec {
  /// @brief Normalized `host:port` endpoint (for example, `"localhost:1234"`).
  QString endpoint;
  /// @brief Optional host ELF binary supplying local DWARF debug symbols.
  QString localSymbolBinary;
  /// @brief Debugger executable (`"gdb"`, `"gdb-multiarch"`, etc.).
  QString gdbBinary = QStringLiteral("gdb");
  /// @brief True to select `-target-select extended-remote`, false for `remote`.
  bool extendedRemote = false;
  /// @brief Zero-based MPI rank index assigned to this endpoint.
  int mpiRank = 0;
  /// @brief Optional GDB `set substitute-path` (`from`, `to`) remapping rules.
  QList<std::pair<QString, QString>> pathSubstitutions;
};

/// @brief Persistent Remote Target dialog state and `remote.toml` preset model.
struct RemoteTargetDialogState {
  /// @brief Optional display name stored in `remote.toml`.
  QString targetName;
  /// @brief Raw single, comma-separated, or port-range endpoint specification text.
  QString endpoints = QStringLiteral("localhost:1234");
  /// @brief Local ELF binary path used for symbol resolution.
  QString localSymbolBinary;
  /// @brief Selected or custom GDB executable path.
  QString gdbBinary = QStringLiteral("gdb");
  /// @brief True when `extended-remote` protocol mode is selected.
  bool extendedRemote = false;
  /// @brief Optional `target.auto_connect` flag from `remote.toml`.
  bool autoConnect = false;
  /// @brief True when the Remote Target tab was active in `AttachProcessDialog`.
  bool remoteTabActive = false;
  /// @brief True once populated by user edits or restored from `QSettings`.
  bool initialized = false;
  /// @brief Optional `paths.substitute` (`from`, `to`) source remapping pairs.
  QList<std::pair<QString, QString>> pathSubstitutions;
};

/// @brief Stateless remote endpoint range expander and `version = 1` `remote.toml` preset reader/writer.
class RemoteTargetConfig {
 public:
  /// @brief Parses and expands single, port-range (`host:1234..1237`), or comma-separated endpoints in `specText` into ordered `RemoteTargetSpec` entries (`mpiRank` `0..N-1`).
  /// @param specText Single endpoint, comma-separated list, or `host:start..end` range.
  /// @param localSymbolBinary Host ELF binary supplying local debug symbols.
  /// @param gdbBinary GDB executable name or path.
  /// @param extendedRemote True for `extended-remote`, false for `remote`.
  /// @param pathSubstitutions Optional `{from, to}` source-path remapping pairs.
  /// @returns Expanded `RemoteTargetSpec` list, or empty if any token is malformed or out of TCP port bounds.
  static QList<RemoteTargetSpec> expandRemoteEndpoints(
      const QString& specText,
      const QString& localSymbolBinary = QString(),
      const QString& gdbBinary = QStringLiteral("gdb"),
      bool extendedRemote = false,
      const QList<std::pair<QString, QString>>& pathSubstitutions = {});

  /// @brief Parses and validates a `version = 1` `remote.toml` preset at `filePath` into `outState`.
  /// @param filePath Path to `remote.toml`.
  /// @param outState Destination state populated on success.
  /// @param outError Optional error diagnostic populated on failure.
  /// @returns True on valid parse.
  static bool loadRemoteTomlPreset(const QString& filePath,
                                   RemoteTargetDialogState* outState,
                                   QString* outError = nullptr);

  /// @brief Serializes `state` to `filePath` as a valid `version = 1` `remote.toml` preset.
  /// @param filePath Destination `remote.toml` file path.
  /// @param state Remote target configuration state to persist.
  /// @param outError Optional error diagnostic populated on write failure.
  /// @returns True on atomic write success.
  static bool saveRemoteTomlPreset(const QString& filePath,
                                   const RemoteTargetDialogState& state,
                                   QString* outError = nullptr);
};

namespace core {
using ::gridlock::RemoteTargetConfig;
using ::gridlock::RemoteTargetDialogState;
using ::gridlock::RemoteTargetSpec;
namespace hpc {
using ::gridlock::RemoteTargetConfig;
using ::gridlock::RemoteTargetDialogState;
using ::gridlock::RemoteTargetSpec;
}  // namespace hpc
}  // namespace core

}  // namespace gridlock
