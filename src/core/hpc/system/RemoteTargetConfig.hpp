// Remote `gdbserver` / QEMU endpoint descriptors, port-range expansion, and
// versioned `remote.toml` preset serialization.

#pragma once

#include <utility>

#include <QList>
#include <QString>

namespace gridlock {

// Connection descriptor for a single remote `gdbserver` or `qemu-user -g` stub.
struct RemoteTargetSpec {
  // Normalized `host:port` endpoint (for example, `"localhost:1234"`).
  QString endpoint;
  // Optional host ELF binary supplying local DWARF debug symbols.
  QString localSymbolBinary;
  // Debugger executable (`"gdb"`, `"gdb-multiarch"`, etc.).
  QString gdbBinary = QStringLiteral("gdb");
  // True to select `-target-select extended-remote`, false for `remote`.
  bool extendedRemote = false;
  // Zero-based MPI rank index assigned to this endpoint.
  int mpiRank = 0;
  // Optional GDB `set substitute-path` (`from`, `to`) remapping rules.
  QList<std::pair<QString, QString>> pathSubstitutions;
};

// Persistent Remote Target dialog state and `remote.toml` preset model.
struct RemoteTargetDialogState {
  // Optional display name stored in `remote.toml`.
  QString targetName;
  // Raw single, comma-separated, or port-range endpoint specification text.
  QString endpoints = QStringLiteral("localhost:1234");
  // Local ELF binary path used for symbol resolution.
  QString localSymbolBinary;
  // Selected or custom GDB executable path.
  QString gdbBinary = QStringLiteral("gdb");
  // True when `extended-remote` protocol mode is selected.
  bool extendedRemote = false;
  // Optional `target.auto_connect` flag from `remote.toml`.
  bool autoConnect = false;
  // True when the Remote Target tab was active in `AttachProcessDialog`.
  bool remoteTabActive = false;
  // True once populated by user edits or restored from `QSettings`.
  bool initialized = false;
  // Optional `paths.substitute` (`from`, `to`) source remapping pairs.
  QList<std::pair<QString, QString>> pathSubstitutions;
};

// Stateless remote endpoint range expander and `version = 1` `remote.toml`
// preset reader/writer.
class RemoteTargetConfig {
 public:
  // Parses and expands single, port-range (`host:1234..1237`), or
  // comma-separated endpoints in `specText` into ordered `RemoteTargetSpec`
  // entries (`mpiRank` `0..N-1`), returning an empty list if any token is
  // malformed or out of TCP port bounds.
  static QList<RemoteTargetSpec> expandRemoteEndpoints(
      const QString& specText,
      const QString& localSymbolBinary = QString(),
      const QString& gdbBinary = QStringLiteral("gdb"),
      bool extendedRemote = false,
      const QList<std::pair<QString, QString>>& pathSubstitutions = {});

  // Parses and validates a `version = 1` `remote.toml` preset at `filePath`
  // into `outState`, returning false and populating `outError` on failure.
  static bool loadRemoteTomlPreset(const QString& filePath,
                                   RemoteTargetDialogState* outState,
                                   QString* outError = nullptr);

  // Serializes `state` to `filePath` as a valid `version = 1` `remote.toml`
  // preset, returning false and populating `outError` on write failure.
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
