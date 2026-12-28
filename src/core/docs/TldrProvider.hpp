/**
 * @file TldrProvider.hpp
 * @brief Safe offline-first tldr-pages cache lookup, CommonMark/plain-text parser,
 *        bounded async CLI fallback via `IProcessRunner`, and theme-aware HTML rendering.
 */

#pragma once

#include "../process/IProcessRunner.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

namespace gridlock::core::docs {

/** @brief Configured documentation backend mode for command manuals (`docs.manual_provider`). */
enum class DocsManualProvider : int {
  Man = 0,              ///< Traditional system `man` pages (default).
  TldrFallbackMan = 1,  ///< Prefer `tldr` command examples, falling back to `man` when missing.
  TldrOnly = 2,         ///< Use `tldr` only; show honest not-found state without invoking `man`.
};

[[nodiscard]] QString docsManualProviderToString(DocsManualProvider provider);
[[nodiscard]] DocsManualProvider docsManualProviderFromString(const QString& raw);

/** @brief Single token span inside a parsed tldr command line. */
struct TldrCommandSegment {
  QString text;
  bool isPlaceholder = false;
};

/** @brief Single command example parsed from a tldr page. */
struct TldrExample {
  QString description;
  QVector<TldrCommandSegment> segments;
  QString commandPlain;  ///< Copyable plain command text with outer `{{ }}` stripped and escapes unescaped.
};

/** @brief Structured representation of a parsed tldr page. */
struct TldrPage {
  QString title;
  QStringList descriptionLines;
  QVector<TldrExample> examples;
  QStringList seeAlsoLinks;
  QString platform;
  QString sourcePath;
  QString rawPlainText;
  bool fromCliFallback = false;

  [[nodiscard]] bool isValid() const noexcept {
    return !title.isEmpty() || !examples.isEmpty() || !rawPlainText.trimmed().isEmpty();
  }
};

/** @brief Options controlling tldr cache discovery and optional local CLI fallback. */
struct TldrLookupOptions {
  QString platform = QStringLiteral("auto");
  QString customCacheDir;
  QString customExecutable;
  bool skipStandardCacheDirs = false;
};

/** @brief Result of a synchronous cache lookup or asynchronous cache + CLI lookup. */
struct TldrLookupResult {
  bool found = false;
  bool invalidQuery = false;
  bool binaryMissing = false;
  bool cliFailed = false;
  QString normalizedCommand;
  QString errorMessage;
  TldrPage page;
};

/** @brief Theme color and font tokens consumed by `TldrProvider` HTML renderers. */
struct TldrThemeColors {
  QString canvasHex = QStringLiteral("#16181d");
  QString surfaceHex = QStringLiteral("#1e222a");
  QString altRowHex = QStringLiteral("#232833");
  QString borderHex = QStringLiteral("#303643");
  QString textHex = QStringLiteral("#e2e8f0");
  QString mutedTextHex = QStringLiteral("#94a3b8");
  QString accentHex = QStringLiteral("#38bdf8");
  QString warningHex = QStringLiteral("#f59e0b");
  QString successHex = QStringLiteral("#22c55e");
  QString uiFontCss = QStringLiteral("sans-serif");
  QString codeFontCss = QStringLiteral("monospace");
  bool isDark = true;
};

/**
 * @class TldrProvider
 * @brief Pure-core helper implementing tldr command validation, cache lookup, CLI fallback,
 *        tldr-pages CommonMark parsing, and safe HTML rendering.
 */
class TldrProvider {
 public:
  static constexpr int kMaxCommandLength = 128;

  /** @brief Validates and normalizes @p rawCommand; returns false on unsafe or empty inputs. */
  [[nodiscard]] static bool validateAndNormalizeCommand(const QString& rawCommand,
                                                        QString* outNormalized);

  /** @brief Normalizes @p rawPlatform against the tldr platform allowlist (defaults to `"auto"`). */
  [[nodiscard]] static QString normalizePlatform(const QString& rawPlatform);

  /** @brief Returns the current host OS tldr platform token (`"linux"`, `"osx"`, or `"windows"`). */
  [[nodiscard]] static QString hostPlatform();

  /** @brief Returns supported explicit platform choices for UI selectors (`"auto"` first). */
  [[nodiscard]] static QStringList supportedPlatforms();

  /** @brief Strips ANSI CSI/OSC escape codes from CLI output. */
  [[nodiscard]] static QString stripAnsiEscapes(const QString& raw);

  /** @brief Parses a single backticked command line honoring `{{placeholder}}`, nested `{...}`, and `\{\{`/`\}\}`. */
  [[nodiscard]] static QVector<TldrCommandSegment> parseCommandSegments(const QString& rawCommand);

  /** @brief Parses CommonMark tldr-pages markdown text into a structured `TldrPage`. */
  [[nodiscard]] static TldrPage parseTldrMarkdown(const QString& markdown,
                                                  const QString& fallbackTitle = QString(),
                                                  const QString& platform = QString());

  /** @brief Parses plain-text tldr CLI output (after ANSI stripping) into a structured `TldrPage`. */
  [[nodiscard]] static TldrPage parseTldrPlainText(const QString& plainText,
                                                   const QString& fallbackTitle,
                                                   const QString& platform = QStringLiteral("cli"));

  /** @brief Returns ordered candidate tldr page root directories from override + standard XDG/client paths. */
  [[nodiscard]] static QStringList candidateCacheRoots(const TldrLookupOptions& options);

  /** @brief Performs synchronous read-only lookup strictly against local cached `.md` files (zero subprocesses). */
  [[nodiscard]] static TldrLookupResult lookupCachedPage(const QString& rawCommand,
                                                         const TldrLookupOptions& options = {});

  /**
   * @brief Resolves @p rawCommand using Step A (local `.md` cache) and Step B (async local `tldr` CLI via
   *        @p runner, never invoking `/bin/sh -c` or network downloads).
   */
  static std::shared_ptr<process::ProcessHandle> lookupAsync(
      const QString& rawCommand,
      const TldrLookupOptions& options,
      process::IProcessRunner* runner,
      std::function<void(TldrLookupResult)> onDone);

  /** @brief Renders a parsed `TldrPage` into HTML with strict escaping, Copy links, and optional man link. */
  [[nodiscard]] static QString renderTldrPageHtml(const TldrPage& page,
                                                  const TldrThemeColors& colors,
                                                  bool showOpenManLink = true);

  /** @brief Renders an actionable empty-state card when a tldr page is not found. */
  [[nodiscard]] static QString renderTldrNotFoundHtml(const QString& command,
                                                      const QString& detail,
                                                      const TldrThemeColors& colors,
                                                      bool showOpenManLink = true);

  /** @brief Prepends a subtle theme-aware fallback banner above rendered man HTML. */
  [[nodiscard]] static QString prependFallbackNoticeHtml(const QString& manHtml,
                                                         const QString& noticeText,
                                                         const TldrThemeColors& colors);
};

}  // namespace gridlock::core::docs
