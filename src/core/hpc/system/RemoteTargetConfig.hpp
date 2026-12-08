/**
 * @file RemoteTargetConfig.hpp
 * @brief Remote `gdbserver`/QEMU endpoint descriptors, range expansion, and `remote.toml` preset I/O.
 */

#pragma once

#include <QList>
#include <QString>
#include <utility>

namespace gridlock {

/**
 * @struct RemoteTargetSpec
 * @brief Connection descriptor for a remote `gdbserver` or `qemu-user -g` stub.
 */
struct RemoteTargetSpec {
  QString endpoint;                                  ///< Normalized `host:port` endpoint (e.g. `"localhost:1234"`).
  QString localSymbolBinary;                         ///< Optional host ELF binary with DWARF debug symbols.
  QString gdbBinary = QStringLiteral("gdb");         ///< Debugger binary (`"gdb"`, `"gdb-multiarch"`, etc.).
  bool extendedRemote = false;                       ///< True for `-target-select extended-remote`, false for `remote`.
  int mpiRank = 0;                                   ///< Zero-based MPI rank index assigned to this endpoint.
  QList<std::pair<QString, QString>> pathSubstitutions;  ///< Optional GDB `substitute-path` (`from`, `to`) pairs.
};

/**
 * @struct RemoteTargetDialogState
 * @brief In-memory and `QSettings` state preserving Remote Target dialog inputs and `remote.toml` presets.
 */
struct RemoteTargetDialogState {
  QString targetName;                                    ///< Optional preset display name from `remote.toml`.
  QString endpoints = QStringLiteral("localhost:1234");  ///< Raw endpoint/range input text.
  QString localSymbolBinary;                             ///< Local ELF DWARF symbol path.
  QString gdbBinary = QStringLiteral("gdb");             ///< Selected or custom GDB executable.
  bool extendedRemote = false;                           ///< True when `extended-remote` is selected.
  bool autoConnect = false;                              ///< Optional `target.auto_connect` flag from `remote.toml`.
  bool remoteTabActive = false;                          ///< True when Tab 2 (Remote Target) was active.
  bool initialized = false;                              ///< True once populated by user interaction or `QSettings`.
  QList<std::pair<QString, QString>> pathSubstitutions;      ///< Optional `paths.substitute` (`from`, `to`) rules.
};

/**
 * @class RemoteTargetConfig
 * @brief Stateless remote endpoint range expander and `version = 1` `remote.toml` preset serializer/deserializer.
 */
class RemoteTargetConfig {
 public:
  /**
   * @brief Parses and expands single, port-range (`host:1234..1237`), or comma-separated remote endpoints.
   * @return Ordered list of `RemoteTargetSpec` (Rank `0..N-1`), or empty list if any token is invalid.
   */
  static QList<RemoteTargetSpec> expandRemoteEndpoints(
      const QString& specText,
      const QString& localSymbolBinary = QString(),
      const QString& gdbBinary = QStringLiteral("gdb"),
      bool extendedRemote = false,
      const QList<std::pair<QString, QString>>& pathSubstitutions = {});

  /**
   * @brief Parses and validates a `remote.toml` preset file into @p outState.
   * @return True on valid config; false with human-readable diagnostic in @p outError otherwise.
   */
  static bool loadRemoteTomlPreset(const QString& filePath,
                                   RemoteTargetDialogState* outState,
                                   QString* outError = nullptr);

  /**
   * @brief Serializes @p state to @p filePath as a valid `version = 1` `remote.toml` preset file.
   */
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
