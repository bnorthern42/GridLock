/**
 * @file FileColorHighlightService.hpp
 * @brief Optional (default-off) per-project file and folder color highlighter service.
 */

#pragma once

#include <QColor>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVector>

namespace gridlock::core {

/** @brief Named color preset entry displayed in the Highlight Color submenu. */
struct FileColorPreset {
    QString name;
    QColor color;
};

/**
 * @class FileColorHighlightService
 * @brief Stores per-project relative-path color rules with folder inheritance and a default-off master toggle.
 */
class FileColorHighlightService : public QObject {
    Q_OBJECT

public:
    /// @brief Returns the process-wide singleton service instance.
    static FileColorHighlightService& instance();

    /// @brief Returns curated preset swatches suitable for both dark and light themes.
    static QVector<FileColorPreset> presetPalette();

    /// @brief Blends an accent highlight subtly onto a theme background color while keeping text legible.
    static QColor subtleTintBackground(const QColor& baseBg, const QColor& accent, bool isDark,
                                       bool isSelected = false);

    /// @brief Returns true if file and editor tab color highlighting is enabled (defaults to false).
    [[nodiscard]] bool isEnabled() const noexcept { return m_enabled; }

    /// @brief Enables or disables color highlighting globally and optionally persists the setting.
    void setEnabled(bool enabled, bool persist = true);

    /// @brief Reloads the master toggle from the active debugger settings INI file.
    void reloadEnabledFromSettings();

    /// @brief Returns the active project root directory used to resolve relative paths and persistence.
    [[nodiscard]] QString projectRoot() const { return m_projectRoot; }

    /// @brief Switches the active project root and loads `<projectRoot>/.gridlock/highlighted_files.json`.
    void setProjectRoot(const QString& rootDir);

    /// @brief Returns the per-project JSON config path (`<projectRoot>/.gridlock/highlighted_files.json`).
    [[nodiscard]] QString configFilePath() const;

    /// @brief Loads rules from `configFilePath()` into memory.
    bool loadFromDisk();

    /// @brief Saves the current rules map to `configFilePath()`.
    [[nodiscard]] bool saveToDisk() const;

    /// @brief Normalizes `path` to a clean project-relative path (or clean absolute path if outside project).
    [[nodiscard]] QString normalizePathKey(const QString& path) const;

    /// @brief Returns the exact stored color for `path`, or an invalid QColor if none is assigned.
    [[nodiscard]] QColor exactColorForPath(const QString& path) const;

    /// @brief Returns the resolved color for `path` (exact file overrides parent folder), ignoring master toggle.
    [[nodiscard]] QColor resolvedColorForPath(const QString& path) const;

    /// @brief Returns the effective color for `path` (exact file overrides parent folder), or invalid if disabled.
    [[nodiscard]] QColor effectiveColorForPath(const QString& path) const;

    /// @brief Assigns `color` to `path` (clears if invalid), optionally saving to disk, and emits `colorsChanged()`.
    void setColor(const QString& path, const QColor& color, bool persist = true);

    /// @brief Applies a transient in-memory color preview without writing to disk.
    void previewColor(const QString& path, const QColor& color);

    /// @brief Restores a previous in-memory color after cancelling a live preview without writing to disk.
    void restorePreviewColor(const QString& path, const QColor& previousColor);

    /// @brief Removes any exact color rule for `path` and optionally persists the change.
    bool clearColor(const QString& path, bool persist = true);

    /// @brief Clears all color rules for the current project and optionally persists the empty state.
    void resetAll(bool persist = true);

    /// @brief Returns a copy of all stored relative-path -> QColor rules.
    [[nodiscard]] QMap<QString, QColor> allRules() const { return m_rules; }

    /// @brief Cross-module invokable bridge helpers used by the embedded Lua plugin host (`gl.colors.*`).
    Q_INVOKABLE bool luaIsEnabled() const { return m_enabled; }
    Q_INVOKABLE bool luaHasProjectRoot() const { return !m_projectRoot.isEmpty(); }
    Q_INVOKABLE bool luaIsValidColor(const QString& colorStr) const;
    Q_INVOKABLE bool luaIsValidPath(const QString& path) const;
    Q_INVOKABLE QString luaGetColorHex(const QString& path) const;
    Q_INVOKABLE bool luaSetColorHex(const QString& path, const QString& colorStr);
    Q_INVOKABLE bool luaClearColor(const QString& path);
    Q_INVOKABLE bool luaResetAll();
    Q_INVOKABLE QVariantMap luaListRules() const;

signals:
    /// @brief Emitted whenever effective colors change (rule edit, preview, clear, reset, project switch, or toggle).
    void colorsChanged();

    /// @brief Emitted when the master enabled flag changes.
    void enabledChanged(bool enabled);

private:
    explicit FileColorHighlightService(QObject* parent = nullptr);

    void ensureAppRegistration();
    static QString cleanDirPath(const QString& dirPath);

    bool m_enabled = false;
    QString m_projectRoot;
    QString m_canonicalProjectRoot;
    QMap<QString, QColor> m_rules;
};

}  // namespace gridlock::core
