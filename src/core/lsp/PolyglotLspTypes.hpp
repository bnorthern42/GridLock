/**
 * @file PolyglotLspTypes.hpp
 * @brief Server profiles, file-extension routing, workspace root discovery, trust gating,
 *        and initialization option builders for `rust-analyzer`, `zls`, and `ols`.
 */

#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "WorkspaceEditApplier.hpp"

#include <cstdint>

namespace gridlock::core {

/**
 * @enum PolyglotLspKind
 * @brief Language server identity managed by `PolyglotLspClient`.
 */
enum class PolyglotLspKind : uint8_t {
  None = 0,
  RustAnalyzer = 1,
  Zls = 2,
  Ols = 3,
};

/**
 * @struct PolyglotServerProfile
 * @brief Static configuration profile for a supported polyglot language server.
 */
struct PolyglotServerProfile {
  PolyglotLspKind kind = PolyglotLspKind::None;
  QString serverName;
  QString languageId;
  QStringList extensions;
  QStringList rootMarkers;
  bool requiresTrust = true;
};

/**
 * @struct PolyglotPrepareRenameResult
 * @brief Outcome of `textDocument/prepareRename`.
 */
struct PolyglotPrepareRenameResult {
  bool canRename = false;
  LspRange range{};
  QString placeholder;
  QString errorMessage;
};

namespace polyglot_lsp {

/// @brief Returns the static profile metadata for `kind`.
[[nodiscard]] PolyglotServerProfile profileForKind(PolyglotLspKind kind);

/// @brief Routes `filePath` strictly by extension to `RustAnalyzer`, `Zls`, `Ols`, or `None`.
///        Never routes C/C++, Fortran, Python, Markdown, Org, or Assembly files.
[[nodiscard]] PolyglotLspKind serverKindForFile(const QString& filePath);

/// @brief Returns true if `filePath` is owned by `PolyglotLspClient` (`.rs`, `.zig`, `.zon`, `.odin`).
[[nodiscard]] bool isSupportedFile(const QString& filePath);

/// @brief Returns the LSP 3.17 `languageId` (`"rust"`, `"zig"`, `"odin"`) for `filePath`, or empty.
[[nodiscard]] QString languageIdForFile(const QString& filePath);

/// @brief Walks upward from `filePath` looking for language root markers (`Cargo.toml`, `build.zig`, `ols.json`, `.git`).
[[nodiscard]] QString discoverWorkspaceRoot(PolyglotLspKind kind,
                                            const QString& filePath,
                                            const QString& fallbackWorkspaceRoot = QString());

/// @brief Resolves the server executable using `configuredOverride`, `ConfigManager`, `PATH`, and user tool dirs.
[[nodiscard]] QString resolveExecutable(PolyglotLspKind kind,
                                        const QString& configuredOverride = QString());

/// @brief Checks whether `kind` may spawn in `workspaceRoot` under GridLock's workspace trust policy.
[[nodiscard]] bool canSpawnForWorkspace(PolyglotLspKind kind,
                                        const QString& workspaceRoot,
                                        QString* outReason = nullptr,
                                        bool* outUseSafeMode = nullptr);

/// @brief Builds server-specific `initializationOptions` (safe mode for `rust-analyzer`, `zig_exe_path` for `zls`, `ols` assists).
[[nodiscard]] QJsonObject buildInitializationOptions(PolyglotLspKind kind,
                                                     const QString& workspaceRoot,
                                                     bool safeMode = false);

/// @brief Builds the shared LSP 3.17 client capability payload advertised during `initialize`.
[[nodiscard]] QJsonObject buildInitializeCapabilitiesJson();

}  // namespace polyglot_lsp

}  // namespace gridlock::core
