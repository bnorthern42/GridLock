/**
 * @file CodeFormatterService.hpp
 * @brief Extensible, trust-gated async external code formatter registry (`ICodeFormatter`,
 *        `FormatterDescriptor`, `CodeFormatterService`) with minimal line-diff Piece Table
 *        application and `AnchorStore` preservation.
 */

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../../core/editor/BufferEngine.hpp"
#include "../../core/process/IProcessRunner.hpp"

namespace gridlock::services::editor {

enum class FormatterLanguage : int {
  Unsupported = 0,
  Cpp = 1,
  Fortran = 2,
  Rust = 3,
  Zig = 4,
  Odin = 5,
};

/** @brief Input transport mode used when invoking an external formatter executable. */
enum class FormatterInputMode : uint8_t {
  Stdin = 0,        ///< Pipes UTF-8 source on stdin and reads formatted UTF-8 from stdout.
  InPlaceFile = 1,  ///< Formats a file argument and reads stdout (or updated file content).
};

struct FormatOptions {
  QString filePath;
  QString sourceText;
  QString workspaceRoot;   ///< Optional workspace root used for trust gating & tool lookup.
  QString binaryOverride;  ///< Optional explicit binary path override (primarily for tests).
  int startLineOneBased = 0;  ///< 1-based inclusive start line (0 = full document).
  int endLineOneBased = 0;    ///< 1-based inclusive end line (0 = full document).
  int timeoutMs = 5000;
  core::process::IProcessRunner* processRunner = nullptr;  ///< Optional mock/custom runner override.
};

struct FormatResult {
  QString missingBinaryName;
  QString formattedText;
  QString errorMessage;
  bool ok = false;
  bool binaryMissing = false;
  bool trustBlocked = false;
};

struct LineDiffHunk {
  size_t startLine = 0;
  size_t removedLineCount = 0;
  std::string replacementUtf8;
};

/**
 * @struct FormatterDescriptor
 * @brief Declarative metadata and argument-builder hooks for a registered external code formatter.
 */
struct FormatterDescriptor {
  QString id;  ///< Stable unique ID (e.g. `"clang-format"`, `"fprettify"`, `"rustfmt"`, `"zig-fmt"`, `"odinfmt"`).
  FormatterLanguage legacyLanguage = FormatterLanguage::Unsupported;
  QStringList extensions;  ///< Lowercase file extensions (with or without leading `.`, e.g. `{"rs"}`).
  QString executable;      ///< Default CLI binary name (e.g. `"rustfmt"`, `"zig"`, `"odinfmt"`).
  QStringList rootMarkers;  ///< Project root markers searched upward when `workspaceRoot` is omitted.
  FormatterInputMode inputMode = FormatterInputMode::Stdin;
  bool requiresTrust = true;         ///< Always require trusted workspace when true (even if `workspaceRoot` is empty).
  bool searchUserToolDirs = false;   ///< Also probe `~/.cargo/bin`, `~/.local/bin`, `/usr/local/bin`, `/usr/bin`.
  bool spliceSelectionSlice = false;  ///< Splice only selected lines through stdin when tool lacks native range flag.

  /// @brief Optional callback resolving a user/workspace configured executable path.
  std::function<QString(const QString& filePath, const QString& workspaceRoot)> resolveConfiguredBinary;

  /// @brief Builds CLI arguments for formatting @p options within @p workspaceRoot.
  std::function<QStringList(const FormatOptions& options, const QString& workspaceRoot)> buildArgs;
};

/**
 * @class ICodeFormatter
 * @brief Polymorphic external formatter abstraction registered in `CodeFormatterService`.
 */
class ICodeFormatter {
 public:
  virtual ~ICodeFormatter() = default;

  [[nodiscard]] virtual const FormatterDescriptor& descriptor() const noexcept = 0;

  [[nodiscard]] virtual QStringList buildArguments(const FormatOptions& options,
                                                   const QString& workspaceRoot) const {
    const auto& desc = descriptor();
    return desc.buildArgs ? desc.buildArgs(options, workspaceRoot) : QStringList{};
  }

  [[nodiscard]] virtual QString resolveConfiguredExecutable(const QString& filePath,
                                                            const QString& workspaceRoot) const {
    const auto& desc = descriptor();
    return desc.resolveConfiguredBinary ? desc.resolveConfiguredBinary(filePath, workspaceRoot)
                                        : QString();
  }

  /// @brief Returns true when this formatter runs an in-process UTF-8 transform instead of spawning a subprocess.
  [[nodiscard]] virtual bool isInProcess() const noexcept { return false; }

  /// @brief Executes an in-process UTF-8 formatting transform when `isInProcess()` is true.
  [[nodiscard]] virtual FormatResult formatInProcess(const FormatOptions& options) const {
    Q_UNUSED(options);
    return {};
  }
};

/**
 * @class CodeFormatterService
 * @brief Thread-safe registry and async runner for external code formatters with trust gating,
 *        timeout protection, and atomic minimal line-diff `BufferEngine` application.
 */
class CodeFormatterService {
 public:
  /// @brief Registers a descriptor-backed formatter (replaces any existing entry with the same `id`).
  static void registerFormatter(FormatterDescriptor descriptor);

  /// @brief Registers a polymorphic `ICodeFormatter` implementation (replaces same `id`).
  static void registerFormatter(std::shared_ptr<const ICodeFormatter> formatter);

  /// @brief Unregisters a formatter by `id`; returns true if an entry was removed.
  static bool unregisterFormatter(const QString& id);

  /// @brief Resolves the highest-priority registered formatter matching `filePath`'s extension.
  [[nodiscard]] static std::shared_ptr<const ICodeFormatter> findFormatterForFile(
      const QString& filePath);

  /// @brief Resolves a registered formatter by its unique `id`, or `nullptr`.
  [[nodiscard]] static std::shared_ptr<const ICodeFormatter> findFormatterById(
      const QString& id);

  /// @brief Returns a snapshot of all currently registered formatters.
  [[nodiscard]] static std::vector<std::shared_ptr<const ICodeFormatter>> registeredFormatters();

  /// @brief Returns true when any registered formatter matches `filePath`.
  [[nodiscard]] static bool supportsFile(const QString& filePath);

  /// @brief Detects the legacy `FormatterLanguage` for `filePath` via the formatter registry.
  [[nodiscard]] static FormatterLanguage detectLanguage(const QString& filePath);

  /// @brief Returns the registered executable name for `lang`.
  [[nodiscard]] static QString formatterBinaryName(FormatterLanguage lang);

  /// @brief Walks upward from `filePath` to nearest `Cargo.toml` to resolve the Rust edition (defaults to `"2021"`).
  [[nodiscard]] static QString discoverRustEdition(const QString& filePath);

  /// @brief Computes minimal line-level diff hunks transforming `originalUtf8` into `formattedUtf8`.
  [[nodiscard]] static std::vector<LineDiffHunk> computeMinimalLineDiffEdits(
      const std::string& originalUtf8,
      const std::string& formattedUtf8);

  /// @brief Applies `formattedUtf8` to `engine` as minimal line-diff edits inside one atomic undo group.
  /// @return Number of hunks applied (0 when `formattedUtf8` is identical to `engine.text()`).
  static size_t applyFormattedTextToBuffer(core::editor::BufferEngine& engine,
                                           const std::string& formattedUtf8);

  /// @brief Synchronously runs the registered formatter matching `options.filePath` with trust and timeout checks.
  [[nodiscard]] static FormatResult formatSync(const FormatOptions& options);

  /// @brief Asynchronously runs the formatter via `QtConcurrent::run` and delivers `callback` on `receiver`'s thread.
  static void formatAsync(QObject* receiver,
                          const FormatOptions& options,
                          std::function<void(FormatResult)> callback);
};

/// @brief Alias matching external trust-gated CLI formatter architecture terminology.
using ExternalFormatterRunner = CodeFormatterService;

}  // namespace gridlock::services::editor
