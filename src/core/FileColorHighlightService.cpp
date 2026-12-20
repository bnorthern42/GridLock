/**
 * @file FileColorHighlightService.cpp
 * @brief Implementation of optional per-project file and folder color highlighting.
 */

#include "FileColorHighlightService.hpp"

#include <algorithm>
#include <cmath>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>

#include "managers/ConfigManager.hpp"

namespace gridlock::core {

namespace {
constexpr const char* kSettingsKeyEnabled = "appearance/file_color_highlight";
}  // namespace

FileColorHighlightService& FileColorHighlightService::instance() {
    static FileColorHighlightService s_instance;
    s_instance.ensureAppRegistration();
    return s_instance;
}

FileColorHighlightService::FileColorHighlightService(QObject* parent)
    : QObject(parent) {
    reloadEnabledFromSettings();
    ensureAppRegistration();
}

void FileColorHighlightService::ensureAppRegistration() {
    if (QCoreApplication* app = QCoreApplication::instance()) {
        if (app->property("_gridlock_file_color_highlight_service").value<QObject*>() != this) {
            app->setProperty("_gridlock_file_color_highlight_service", QVariant::fromValue<QObject*>(this));
        }
    }
}

QVector<FileColorPreset> FileColorHighlightService::presetPalette() {
    return {
        {QStringLiteral("Blue"), QColor(59, 130, 246)},
        {QStringLiteral("Teal"), QColor(20, 184, 166)},
        {QStringLiteral("Emerald"), QColor(16, 185, 129)},
        {QStringLiteral("Amber"), QColor(245, 158, 11)},
        {QStringLiteral("Coral"), QColor(249, 115, 22)},
        {QStringLiteral("Rose"), QColor(244, 63, 94)},
        {QStringLiteral("Violet"), QColor(139, 92, 246)},
        {QStringLiteral("Slate"), QColor(100, 116, 139)},
    };
}

QColor FileColorHighlightService::subtleTintBackground(const QColor& baseBg, const QColor& accent,
                                                       bool isDark, bool isSelected) {
    if (!accent.isValid()) return baseBg;
    const QColor base = baseBg.isValid() ? baseBg : (isDark ? QColor(30, 34, 42) : QColor(248, 250, 252));
    const double alpha = isDark ? (isSelected ? 0.25 : 0.17) : (isSelected ? 0.21 : 0.14);
    const double inv = 1.0 - alpha;
    const int r = std::clamp(static_cast<int>(std::lround(base.red() * inv + accent.red() * alpha)), 0, 255);
    const int g = std::clamp(static_cast<int>(std::lround(base.green() * inv + accent.green() * alpha)), 0, 255);
    const int b = std::clamp(static_cast<int>(std::lround(base.blue() * inv + accent.blue() * alpha)), 0, 255);
    return QColor(r, g, b);
}

void FileColorHighlightService::reloadEnabledFromSettings() {
    QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const bool enabled = s.value(QLatin1String(kSettingsKeyEnabled), false).toBool();
    if (m_enabled != enabled) {
        m_enabled = enabled;
        emit enabledChanged(m_enabled);
        emit colorsChanged();
    }
}

void FileColorHighlightService::setEnabled(bool enabled, bool persist) {
    if (persist) {
        QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        s.setValue(QLatin1String(kSettingsKeyEnabled), enabled);
        s.sync();
    }
    if (m_enabled != enabled) {
        m_enabled = enabled;
        emit enabledChanged(m_enabled);
        emit colorsChanged();
    }
}

QString FileColorHighlightService::cleanDirPath(const QString& dirPath) {
    const QString trimmed = dirPath.trimmed();
    if (trimmed.isEmpty()) return QString();
    const QFileInfo fi(trimmed);
    const QString resolved = fi.exists() && !fi.canonicalFilePath().isEmpty()
                                 ? fi.canonicalFilePath()
                                 : fi.absoluteFilePath();
    return QDir::cleanPath(QDir::fromNativeSeparators(resolved));
}

void FileColorHighlightService::setProjectRoot(const QString& rootDir) {
    const QString cleaned = cleanDirPath(rootDir);
    if (cleaned == m_projectRoot) return;
    m_projectRoot = cleaned;
    const QFileInfo fi(m_projectRoot);
    m_canonicalProjectRoot =
        fi.exists() && !fi.canonicalFilePath().isEmpty()
            ? QDir::cleanPath(QDir::fromNativeSeparators(fi.canonicalFilePath()))
            : m_projectRoot;
    m_rules.clear();
    if (!m_projectRoot.isEmpty()) {
        (void)loadFromDisk();
    }
    emit colorsChanged();
}

QString FileColorHighlightService::configFilePath() const {
    if (m_projectRoot.isEmpty()) return QString();
    return QDir(m_projectRoot).filePath(QStringLiteral(".gridlock/highlighted_files.json"));
}

QString FileColorHighlightService::normalizePathKey(const QString& path) const {
    QString cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed()));
    if (cleaned.isEmpty() || cleaned == QStringLiteral(".")) return QString();

    const QFileInfo rawInfo(cleaned);
    if (rawInfo.isAbsolute() && !m_projectRoot.isEmpty()) {
        QString candidate = cleaned;
        if (rawInfo.exists() && !rawInfo.canonicalFilePath().isEmpty()) {
            candidate = QDir::cleanPath(QDir::fromNativeSeparators(rawInfo.canonicalFilePath()));
        }
        const QString baseRoot = !m_canonicalProjectRoot.isEmpty() ? m_canonicalProjectRoot : m_projectRoot;
        const QString rel = QDir::cleanPath(QDir(baseRoot).relativeFilePath(candidate));
        if (!rel.isEmpty() && rel != QStringLiteral(".") &&
            rel != QStringLiteral("..") && !rel.startsWith(QStringLiteral("../")) &&
            !QFileInfo(rel).isAbsolute()) {
            cleaned = rel;
        }
    }

    while (cleaned.startsWith(QStringLiteral("./"))) {
        cleaned.remove(0, 2);
    }
    while (cleaned.size() > 1 && cleaned.endsWith(QLatin1Char('/'))) {
        cleaned.chop(1);
    }
    if (cleaned == QStringLiteral(".")) return QString();
    return cleaned;
}

bool FileColorHighlightService::loadFromDisk() {
    m_rules.clear();
    const QString cfgPath = configFilePath();
    if (cfgPath.isEmpty()) return false;
    QFile file(cfgPath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) return false;

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;

    const QJsonObject root = doc.object();
    const QJsonObject colorsObj = root.value(QStringLiteral("colors")).toObject();
    for (auto it = colorsObj.constBegin(); it != colorsObj.constEnd(); ++it) {
        const QString key = normalizePathKey(it.key());
        const QColor color(it.value().toString().trimmed());
        if (!key.isEmpty() && color.isValid()) {
            m_rules.insert(key, color);
        }
    }
    return true;
}

bool FileColorHighlightService::saveToDisk() const {
    const QString cfgPath = configFilePath();
    if (cfgPath.isEmpty()) return false;
    const QFileInfo cfgInfo(cfgPath);
    QDir dir(cfgInfo.absolutePath());
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;

    QJsonObject colorsObj;
    for (auto it = m_rules.constBegin(); it != m_rules.constEnd(); ++it) {
        if (!it.key().isEmpty() && it.value().isValid()) {
            colorsObj.insert(it.key(), it.value().name(QColor::HexRgb));
        }
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("colors"), colorsObj);

    QSaveFile out(cfgPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(json) != json.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

QColor FileColorHighlightService::exactColorForPath(const QString& path) const {
    if (m_rules.isEmpty()) return QColor();
    const QString key = normalizePathKey(path);
    if (key.isEmpty()) return QColor();
    const auto it = m_rules.constFind(key);
    return (it != m_rules.constEnd()) ? it.value() : QColor();
}

QColor FileColorHighlightService::resolvedColorForPath(const QString& path) const {
    if (m_rules.isEmpty()) return QColor();
    QString key = normalizePathKey(path);
    if (key.isEmpty()) return QColor();

    while (!key.isEmpty()) {
        const auto it = m_rules.constFind(key);
        if (it != m_rules.constEnd() && it.value().isValid()) {
            return it.value();
        }
        const int slashIdx = key.lastIndexOf(QLatin1Char('/'));
        if (slashIdx <= 0) break;
        key.truncate(slashIdx);
    }
    return QColor();
}

QColor FileColorHighlightService::effectiveColorForPath(const QString& path) const {
    if (!m_enabled || m_rules.isEmpty()) return QColor();
    return resolvedColorForPath(path);
}

void FileColorHighlightService::setColor(const QString& path, const QColor& color, bool persist) {
    if (!color.isValid()) {
        (void)clearColor(path, persist);
        return;
    }
    const QString key = normalizePathKey(path);
    if (key.isEmpty()) return;
    m_rules.insert(key, color);
    if (persist) (void)saveToDisk();
    emit colorsChanged();
}

void FileColorHighlightService::previewColor(const QString& path, const QColor& color) {
    if (!color.isValid()) return;
    const QString key = normalizePathKey(path);
    if (key.isEmpty()) return;
    m_rules.insert(key, color);
    emit colorsChanged();
}

void FileColorHighlightService::restorePreviewColor(const QString& path, const QColor& previousColor) {
    const QString key = normalizePathKey(path);
    if (key.isEmpty()) return;
    if (previousColor.isValid()) {
        m_rules.insert(key, previousColor);
    } else {
        m_rules.remove(key);
    }
    emit colorsChanged();
}

bool FileColorHighlightService::clearColor(const QString& path, bool persist) {
    const QString key = normalizePathKey(path);
    if (key.isEmpty()) return false;
    const bool removed = m_rules.remove(key) > 0;
    if (!removed) return false;
    if (persist) (void)saveToDisk();
    emit colorsChanged();
    return true;
}

void FileColorHighlightService::resetAll(bool persist) {
    if (m_rules.isEmpty()) {
        if (persist && QFileInfo::exists(configFilePath())) (void)saveToDisk();
        return;
    }
    m_rules.clear();
    if (persist) (void)saveToDisk();
    emit colorsChanged();
}

bool FileColorHighlightService::luaIsValidColor(const QString& colorStr) const {
    const QString trimmed = colorStr.trimmed();
    if (trimmed.isEmpty()) return false;
    return QColor::isValidColorName(trimmed) && QColor(trimmed).isValid();
}

bool FileColorHighlightService::luaIsValidPath(const QString& path) const {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral(".")) return false;
    const QString unified = QDir::fromNativeSeparators(trimmed);
    const QStringList segs = unified.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& seg : segs) {
        if (seg == QStringLiteral("..")) return false;
    }
    const QString key = normalizePathKey(trimmed);
    return !key.isEmpty() && key != QStringLiteral("..") && !key.startsWith(QStringLiteral("../"));
}

QString FileColorHighlightService::luaGetColorHex(const QString& path) const {
    if (m_projectRoot.isEmpty()) return QString();
    const QColor c = resolvedColorForPath(path);
    return c.isValid() ? c.name(QColor::HexRgb) : QString();
}

bool FileColorHighlightService::luaSetColorHex(const QString& path, const QString& colorStr) {
    if (m_projectRoot.isEmpty() || !luaIsValidPath(path) || !luaIsValidColor(colorStr)) return false;
    setColor(path, QColor(colorStr.trimmed()), true);
    return true;
}

bool FileColorHighlightService::luaClearColor(const QString& path) {
    if (m_projectRoot.isEmpty() || !luaIsValidPath(path)) return false;
    return clearColor(path, true);
}

bool FileColorHighlightService::luaResetAll() {
    if (m_projectRoot.isEmpty()) return false;
    resetAll(true);
    return true;
}

QVariantMap FileColorHighlightService::luaListRules() const {
    QVariantMap out;
    if (m_projectRoot.isEmpty()) return out;
    for (auto it = m_rules.constBegin(); it != m_rules.constEnd(); ++it) {
        if (!it.key().isEmpty() && it.value().isValid()) {
            out.insert(it.key(), it.value().name(QColor::HexRgb));
        }
    }
    return out;
}

}  // namespace gridlock::core
