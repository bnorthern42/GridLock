#pragma once

/**
 * @file FileIconProvider.hpp
 * @brief Declarative, registry-backed high-DPI theme-aware file and semantic folder icon provider.
 *
 * Implements FileIconProvider, deriving from QAbstractFileIconProvider to supply
 * crisp theme-tinted role icons and @2x QPainter-rendered vector badges with deterministic
 * precedence (exact filename > longest compound extension > single extension > fallback).
 */

#include <QAbstractFileIconProvider>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QMetaObject>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>

namespace gridlock::ui {

/** @brief Rendering mechanism for a declarative `FileIconDescriptor`. */
enum class FileIconKind : uint8_t {
    ThemeRole = 0,  ///< Renders via `ThemeManager::iconForRole(themeRole, color)`.
    Badge,          ///< Renders a high-DPI `@2x` rounded vector badge with `badgeLabel`.
    FolderVector,   ///< Renders a high-DPI `@2x` vector folder with optional `badgeLabel` mark.
    DocVector,      ///< Renders a high-DPI `@2x` document vector.
    BuildVector,    ///< Renders a high-DPI `@2x` build prism vector.
    SvgVector,      ///< Renders validated static inline SVG bytes (`<= 64 KiB`).
};

/** @brief Declarative file or directory icon entry registered in `FileIconProvider`. */
struct FileIconDescriptor {
    QString id;                  ///< Unique stable semantic icon key (e.g. "rust", "zig", "build").
    QStringList exactFileNames;  ///< Exact filenames (e.g. "CMakeLists.txt", "Makefile").
    QStringList namePrefixes;    ///< Optional directory/file name prefixes (e.g. "build" for dir_build).
    QStringList extensions;      ///< Extensions with or without leading '.' (supports compound suffixes like ".zig.zon").
    FileIconKind kind = FileIconKind::Badge;
    QString themeRole;           ///< `ThemeManager::iconForRole(...)` role when `kind == FileIconKind::ThemeRole`.
    QString badgeLabel;          ///< Short uppercase label for `Badge` or mark for `FolderVector`.
    int badgeFontPixelSize = 7;  ///< Font pixel size for `Badge` label.
    QString darkHex;             ///< Primary color hex on dark themes.
    QString lightHex;            ///< Primary color hex on light themes (falls back to `darkHex` if empty).
    QString badgeFgHex;          ///< Optional foreground text hex for `Badge` (defaults to white).
    QString folderAccentHex;     ///< Optional accent hex for `FolderVector`.
    bool isDir = false;          ///< True for directory icons, false for file icons.
    bool isMarkdownDoc = false;  ///< True for `DocVector` markdown badge variant.
    int priority = 0;            ///< Higher priority wins on collision within the same match tier.
    bool caseSensitive = false;  ///< Default case-insensitive so `.RS`, `.ZIG`, `.NASM` match cleanly.
    QByteArray svgBytes;         ///< Validated static SVG UTF-8 payload when `kind == FileIconKind::SvgVector`.
};

/**
 * @class FileIconProvider
 * @brief Cached, registry-backed high-DPI icon provider mapping files and semantic folders to crisp icons.
 */
class FileIconProvider : public QAbstractFileIconProvider {
public:
    FileIconProvider();
    ~FileIconProvider() override;

    /** @brief Lazily and idempotently registers all built-in file and directory icon descriptors. */
    static void registerBuiltInIcons();

    /**
     * @brief Registers or replaces an icon descriptor by `descriptor.id` (thread-safe, idempotent).
     *        Invalidates icon caches across all `FileIconProvider` instances.
     */
    static bool registerIcon(const FileIconDescriptor &descriptor);

    /**
     * @brief Unregisters a previously registered icon descriptor by @p id (thread-safe).
     *        Invalidates icon caches across all `FileIconProvider` instances.
     */
    static bool unregisterIcon(QStringView id);

    /** @brief Returns a copy of the registered descriptor for @p id, or `std::nullopt`. */
    static std::optional<FileIconDescriptor> findIconDescriptor(QStringView id);

    /** @brief Returns all currently registered icon IDs in registration order. */
    static QStringList registeredIconIds();

    /** @brief Returns the monotonic registry generation counter bumped on register/unregister. */
    static uint64_t registryGeneration() noexcept;

    /** @brief Returns a cached high-DPI vector icon for @p info. */
    QIcon icon(const QFileInfo &info) const override;

    /** @brief Returns a cached high-DPI vector icon using only file/folder name (zero disk stat). */
    QIcon iconForName(const QString &fileName, bool isDir) const;

    /** @brief Returns a cached high-DPI vector icon for standard abstract @p type. */
    QIcon icon(IconType type) const override;

    /** @brief Returns a stable semantic icon key (e.g. "cpp", "hpp", "sh", "build", "dir_src"). */
    static QString iconKeyForFile(const QFileInfo &info);

    /** @brief Returns a stable semantic icon key from name and directory flag without disk stat. */
    static QString iconKeyForName(QStringView fileName, bool isDir);

    /** @brief Returns true when @p info is a build/object/dependency artifact (.o, .d, .lo, .a). */
    static bool isBuildArtifactFile(const QFileInfo &info);

    /** @brief Fast zero-stat build-artifact extension check directly on a filename. */
    static bool isBuildArtifactFileName(QStringView fileName) noexcept;

    /** @brief Refreshes the cached colorize-icons setting from QSettings and clears stale cache entries. */
    void refreshColorizeSetting();

    /** @brief Clears this provider's local rendered `QIcon` cache cleanly. */
    void clearCache() const;

    /** @brief Returns the cached colorize-icons preference without disk I/O. */
    bool isColorizeEnabledCached() const noexcept { return m_colorize.load(std::memory_order_relaxed); }

private:
    QIcon renderIconForKey(const QString &key, bool colorize) const;
    QIcon renderIconForKeyWithPolarity(const QString &key, bool colorize, bool isDark) const;
    mutable std::mutex m_cacheMutex;
    mutable QHash<QString, QIcon> m_cache;
    mutable uint64_t m_cachedGeneration{0};
    std::atomic<bool> m_colorize{true};
    std::atomic<bool> m_isDark{true};
    QMetaObject::Connection m_themeModeConn;
    QMetaObject::Connection m_themeIdConn;
};

}  // namespace gridlock::ui
