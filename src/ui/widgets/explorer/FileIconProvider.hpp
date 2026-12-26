#pragma once

/**
 * @file FileIconProvider.hpp
 * @brief High-DPI theme-aware vector file and semantic folder icon provider.
 *
 * Implements FileIconProvider, deriving from QAbstractFileIconProvider to supply
 * crisp @2x QPainter-rendered vector icons for C/C++ sources, headers, shell scripts,
 * build files, Python, Fortran, CUDA, Assembly, data/config files, documentation,
 * compiled object artifacts, and semantic project directories with zero external font dependency.
 */

#include <QAbstractFileIconProvider>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QMetaObject>
#include <QString>

#include <atomic>
#include <mutex>

namespace gridlock::ui {

/**
 * @class FileIconProvider
 * @brief Cached high-DPI vector icon provider mapping file types and semantic folders to crisp badges.
 */
class FileIconProvider : public QAbstractFileIconProvider {
public:
    FileIconProvider();
    ~FileIconProvider() override;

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

    /** @brief Refreshes the cached colorize-icons setting from QSettings. */
    void refreshColorizeSetting();

    /** @brief Returns the cached colorize-icons preference without disk I/O. */
    bool isColorizeEnabledCached() const noexcept { return m_colorize.load(std::memory_order_relaxed); }

private:
    QIcon renderIconForKey(const QString &key, bool colorize) const;
    QIcon renderIconForKeyWithPolarity(const QString &key, bool colorize, bool isDark) const;
    mutable std::mutex m_cacheMutex;
    mutable QHash<QString, QIcon> m_cache;
    std::atomic<bool> m_colorize{true};
    std::atomic<bool> m_isDark{true};
    QMetaObject::Connection m_themeModeConn;
    QMetaObject::Connection m_themeIdConn;
};

}  // namespace gridlock::ui
