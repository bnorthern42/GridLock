/**
 * @file FileIconProvider.cpp
 * @brief High-DPI theme-aware vector file and semantic folder icon provider implementation.
 *
 * Renders crisp @2x (32x32 physical -> 16x16 logical) QPainter vector badges cached
 * by semantic key so every file type (.cpp vs .hpp, .sh, meson.build/CMakeLists.txt,
 * .py, .f90/.cu/.asm, .json/.toml/.yaml, .md, .o/.d) and semantic folder (src, tests,
 * scripts, docs, build) is immediately distinguishable with zero external font dependency.
 */

#include "FileIconProvider.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSettings>
#include <QThread>

namespace gridlock::ui {

namespace {

bool isColorizeEnabled() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    return s.value(QStringLiteral("appearance/colorize_icons"), true).toBool();
}

void drawFolderVector(QPainter &p, const QColor &fill, const QColor &accent, const QString &mark) {
    QPainterPath back;
    back.moveTo(1.5, 4.0);
    back.lineTo(1.5, 3.2);
    back.quadTo(1.5, 2.2, 2.5, 2.2);
    back.lineTo(6.2, 2.2);
    back.lineTo(7.6, 3.8);
    back.lineTo(13.5, 3.8);
    back.quadTo(14.5, 3.8, 14.5, 4.8);
    back.lineTo(14.5, 12.6);
    back.quadTo(14.5, 13.6, 13.5, 13.6);
    back.lineTo(2.5, 13.6);
    back.quadTo(1.5, 13.6, 1.5, 12.6);
    back.closeSubpath();

    p.setPen(QPen(fill.darker(125), 0.9));
    p.setBrush(fill);
    p.drawPath(back);

    // Subtle front folder lip highlight.
    p.setPen(Qt::NoPen);
    p.setBrush(fill.lighter(118));
    p.drawRoundedRect(QRectF(2.0, 5.2, 12.0, 7.8), 1.4, 1.4);

    if (!mark.isEmpty()) {
        p.setBrush(accent);
        p.drawRoundedRect(QRectF(7.2, 7.6, 6.2, 5.2), 1.2, 1.2);
        QFont f(QStringLiteral("Sans Serif"));
        f.setPixelSize(5);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(7.2, 7.4, 6.2, 5.4), Qt::AlignCenter, mark);
    }
}

void drawBadgeVector(QPainter &p, const QColor &bg, const QColor &fg, const QString &label, int pixelSize = 7) {
    p.setPen(QPen(bg.darker(130), 0.9));
    p.setBrush(bg);
    p.drawRoundedRect(QRectF(1.2, 1.8, 13.6, 12.4), 2.8, 2.8);

    QFont f(QStringLiteral("Sans Serif"));
    f.setPixelSize(pixelSize);
    f.setWeight(QFont::Bold);
    p.setFont(f);
    p.setPen(fg);
    p.drawText(QRectF(1.2, 1.8, 13.6, 12.4), Qt::AlignCenter, label);
}

void drawDocVector(QPainter &p, const QColor &accent, bool isMarkdown) {
    QPainterPath doc;
    doc.moveTo(2.5, 1.5);
    doc.lineTo(10.0, 1.5);
    doc.lineTo(13.5, 5.0);
    doc.lineTo(13.5, 14.5);
    doc.lineTo(2.5, 14.5);
    doc.closeSubpath();

    p.setPen(QPen(accent.darker(125), 1.0));
    p.setBrush(accent.lighter(165));
    p.drawPath(doc);

    // Folded corner dog-ear.
    QPainterPath fold;
    fold.moveTo(10.0, 1.5);
    fold.lineTo(10.0, 5.0);
    fold.lineTo(13.5, 5.0);
    fold.closeSubpath();
    p.setBrush(accent);
    p.drawPath(fold);

    if (isMarkdown) {
        QFont f(QStringLiteral("Sans Serif"));
        f.setPixelSize(7);
        f.setBold(true);
        p.setFont(f);
        p.setPen(accent.darker(150));
        p.drawText(QRectF(2.5, 5.6, 11.0, 8.2), Qt::AlignCenter, QStringLiteral("MD"));
    } else {
        p.setPen(QPen(accent.darker(130), 1.0));
        p.drawLine(QPointF(4.4, 7.6), QPointF(11.4, 7.6));
        p.drawLine(QPointF(4.4, 10.0), QPointF(11.4, 10.0));
        p.drawLine(QPointF(4.4, 12.4), QPointF(9.2, 12.4));
    }
}

void drawBuildVector(QPainter &p, const QColor &bg, const QColor &fg) {
    p.setPen(QPen(bg.darker(130), 0.9));
    p.setBrush(bg);
    p.drawRoundedRect(QRectF(1.2, 1.8, 13.6, 12.4), 2.8, 2.8);

    // Crisp build triangle/prism icon inside amber badge.
    QPainterPath tri;
    tri.moveTo(8.0, 3.8);
    tri.lineTo(12.2, 11.8);
    tri.lineTo(3.8, 11.8);
    tri.closeSubpath();
    p.setPen(QPen(fg, 1.1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(tri);
    p.setBrush(fg);
    p.drawEllipse(QPointF(8.0, 9.2), 1.3, 1.3);
}

}  // namespace

FileIconProvider::FileIconProvider() : QAbstractFileIconProvider() {
    refreshColorizeSetting();
    const bool onGuiThread =
        QCoreApplication::instance() != nullptr &&
        QThread::currentThread() == QCoreApplication::instance()->thread();
    if (onGuiThread) {
        auto &tm = gridlock::core::managers::ThemeManager::instance();
        m_themeModeConn = QObject::connect(
            &tm, &gridlock::core::managers::ThemeManager::themeModeChanged,
            [this](bool isDark) { m_isDark.store(isDark, std::memory_order_relaxed); });
        m_themeIdConn = QObject::connect(
            &tm, &gridlock::core::managers::ThemeManager::themeChanged,
            [this](const QString &) {
                m_isDark.store(gridlock::core::managers::ThemeManager::instance().isDarkMode(),
                               std::memory_order_relaxed);
            });
        static const QString kKeys[] = {
            QStringLiteral("dir_src"),   QStringLiteral("dir_tests"),  QStringLiteral("dir_scripts"),
            QStringLiteral("dir_docs"),  QStringLiteral("dir_build"),  QStringLiteral("dir"),
            QStringLiteral("cpp"),       QStringLiteral("hpp"),        QStringLiteral("c"),
            QStringLiteral("sh"),        QStringLiteral("build"),      QStringLiteral("py"),
            QStringLiteral("fortran"),   QStringLiteral("cuda"),       QStringLiteral("asm"),
            QStringLiteral("nasm"),      QStringLiteral("rust"),       QStringLiteral("zig"),
            QStringLiteral("odin"),      QStringLiteral("lua"),        QStringLiteral("config"),
            QStringLiteral("md"),        QStringLiteral("doc"),        QStringLiteral("artifact"),
            QStringLiteral("file"),
        };
        for (const QString &k : kKeys) {
            (void)renderIconForKeyWithPolarity(k, true, true);
            (void)renderIconForKeyWithPolarity(k, false, true);
            (void)renderIconForKeyWithPolarity(k, true, false);
            (void)renderIconForKeyWithPolarity(k, false, false);
        }
    }
}

FileIconProvider::~FileIconProvider() {
    QObject::disconnect(m_themeModeConn);
    QObject::disconnect(m_themeIdConn);
}

bool FileIconProvider::isBuildArtifactFileName(QStringView fileName) noexcept {
    const qsizetype dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot + 1 >= fileName.size()) return false;
    const QStringView ext = fileName.mid(dot + 1);
    return ext.compare(u"o", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"d", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"lo", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"a", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"obj", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"dep", Qt::CaseInsensitive) == 0 ||
           ext.compare(u"pyc", Qt::CaseInsensitive) == 0;
}

bool FileIconProvider::isBuildArtifactFile(const QFileInfo &info) {
    if (info.isDir()) return false;
    return isBuildArtifactFileName(info.fileName());
}

QString FileIconProvider::iconKeyForName(QStringView fileName, bool isDir) {
    const QString name = fileName.toString().toLower();
    if (isDir) {
        if (name == QLatin1String("src") || name == QLatin1String("source") || name == QLatin1String("include"))
            return QStringLiteral("dir_src");
        if (name == QLatin1String("tests") || name == QLatin1String("test"))
            return QStringLiteral("dir_tests");
        if (name == QLatin1String("scripts") || name == QLatin1String("bin"))
            return QStringLiteral("dir_scripts");
        if (name == QLatin1String("docs") || name == QLatin1String("doc") || name == QLatin1String("tutorial"))
            return QStringLiteral("dir_docs");
        if (name.startsWith(QLatin1String("build")) || name == QLatin1String("out") || name == QLatin1String("dist"))
            return QStringLiteral("dir_build");
        return QStringLiteral("dir");
    }

    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const QString ext = (dot > 0 && dot + 1 < name.size()) ? name.mid(dot + 1) : QString();
    if (name == QLatin1String("meson.build") || name == QLatin1String("meson_options.txt") ||
        name == QLatin1String("cmakelists.txt") || name == QLatin1String("makefile") ||
        name == QLatin1String("gnumakefile") || name == QLatin1String("build.ninja") ||
        name == QLatin1String("configure.ac") || name == QLatin1String("configure.in") ||
        name == QLatin1String("makefile.am") || name == QLatin1String("makefile.in") ||
        name == QLatin1String("aclocal.m4") || name == QLatin1String("config.status") ||
        name == QLatin1String("config.h.in") ||
        ext == QLatin1String("cmake") || ext == QLatin1String("mk") || ext == QLatin1String("m4")) {
        return QStringLiteral("build");
    }
    if (ext == QLatin1String("cpp") || ext == QLatin1String("cc") || ext == QLatin1String("cxx"))
        return QStringLiteral("cpp");
    if (ext == QLatin1String("hpp") || ext == QLatin1String("h") || ext == QLatin1String("hh") ||
        ext == QLatin1String("hxx") || ext == QLatin1String("inl"))
        return QStringLiteral("hpp");
    if (ext == QLatin1String("c")) return QStringLiteral("c");
    if (ext == QLatin1String("sh") || ext == QLatin1String("bash") || ext == QLatin1String("zsh"))
        return QStringLiteral("sh");
    if (ext == QLatin1String("py") || ext == QLatin1String("pyi")) return QStringLiteral("py");
    if (ext == QLatin1String("f90") || ext == QLatin1String("f95") || ext == QLatin1String("f03") ||
        ext == QLatin1String("f08") || ext == QLatin1String("f77") ||
        ext == QLatin1String("f") || ext == QLatin1String("for"))
        return QStringLiteral("fortran");
    if (ext == QLatin1String("cu") || ext == QLatin1String("cuh")) return QStringLiteral("cuda");
    if (ext == QLatin1String("nasm")) return QStringLiteral("nasm");
    if (ext == QLatin1String("s") || ext == QLatin1String("asm") || ext == QLatin1String("inc"))
        return QStringLiteral("asm");
    if (ext == QLatin1String("rs")) return QStringLiteral("rust");
    if (ext == QLatin1String("zig") || ext == QLatin1String("zon")) return QStringLiteral("zig");
    if (ext == QLatin1String("odin")) return QStringLiteral("odin");
    if (ext == QLatin1String("lua")) return QStringLiteral("lua");
    if (ext == QLatin1String("json") || ext == QLatin1String("toml") || ext == QLatin1String("yaml") ||
        ext == QLatin1String("yml") || ext == QLatin1String("xml") || ext == QLatin1String("ini") ||
        ext == QLatin1String("conf") || ext == QLatin1String("cfg"))
        return QStringLiteral("config");
    if (ext == QLatin1String("md") || ext == QLatin1String("rst")) return QStringLiteral("md");
    if (ext == QLatin1String("txt")) return QStringLiteral("doc");
    if (isBuildArtifactFileName(name) || ext == QLatin1String("so") || ext == QLatin1String("elf"))
        return QStringLiteral("artifact");
    return QStringLiteral("file");
}

QString FileIconProvider::iconKeyForFile(const QFileInfo &info) {
    const QString key = iconKeyForName(info.fileName(), info.isDir());
    if (key == QLatin1String("file") && !info.isDir() && info.suffix().isEmpty() && info.isExecutable()) {
        return QStringLiteral("artifact");
    }
    return key;
}

QIcon FileIconProvider::renderIconForKey(const QString &key, bool colorize) const {
    return renderIconForKeyWithPolarity(key, colorize, m_isDark.load(std::memory_order_relaxed));
}

QIcon FileIconProvider::renderIconForKeyWithPolarity(const QString &key, bool colorize, bool isDark) const {
    QString cacheKey;
    cacheKey.reserve(4 + key.size());
    cacheKey.append(colorize ? QLatin1String("c:") : QLatin1String("m:"));
    cacheKey.append(isDark ? QLatin1String("d:") : QLatin1String("l:"));
    cacheKey.append(key);
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (auto it = m_cache.constFind(cacheKey); it != m_cache.constEnd()) return it.value();
    }

    auto faIconForKey = [&](QStringView role, const char *darkHex, const char *lightHex) -> QIcon {
        const QColor col = colorize ? QColor(QString::fromLatin1(isDark ? darkHex : lightHex)) : QColor();
        QIcon ic = gridlock::core::ThemeManager::iconForRole(role, col);
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        m_cache.insert(cacheKey, ic);
        return ic;
    };

    if (key == QLatin1String("dir_src")) return faIconForKey(u"folder_src", "#38bdf8", "#0369a1");
    if (key == QLatin1String("dir_tests")) return faIconForKey(u"folder", "#34d399", "#047857");
    if (key == QLatin1String("dir_scripts")) return faIconForKey(u"folder", "#2dd4bf", "#0f766e");
    if (key == QLatin1String("dir_docs")) return faIconForKey(u"folder", "#a78bfa", "#6d28d9");
    if (key == QLatin1String("dir_build")) return faIconForKey(u"folder", "#64748b", "#475569");
    if (key == QLatin1String("dir")) return faIconForKey(u"folder", "#60a5fa", "#1d4ed8");
    if (key == QLatin1String("cpp")) return faIconForKey(u"file_cpp", "#38bdf8", "#0369a1");
    if (key == QLatin1String("hpp")) return faIconForKey(u"file_header", "#a78bfa", "#6d28d9");
    if (key == QLatin1String("c")) return faIconForKey(u"file_cpp", "#60a5fa", "#1d4ed8");
    if (key == QLatin1String("sh")) return faIconForKey(u"file_script", "#34d399", "#047857");
    if (key == QLatin1String("build")) return faIconForKey(u"file_build", "#f59e0b", "#b45309");
    if (key == QLatin1String("py")) return faIconForKey(u"file_python", "#eab308", "#a16207");
    if (key == QLatin1String("fortran")) return faIconForKey(u"file_fortran", "#f472b6", "#be185d");
    if (key == QLatin1String("config")) return faIconForKey(u"file_data", "#2dd4bf", "#0f766e");
    if (key == QLatin1String("md")) return faIconForKey(u"file_doc", "#818cf8", "#4338ca");
    if (key == QLatin1String("doc")) return faIconForKey(u"file_doc", "#94a3b8", "#475569");
    if (key == QLatin1String("artifact")) return faIconForKey(u"file_binary", "#94a3b8", "#475569");
    if (key == QLatin1String("file")) return faIconForKey(u"file_generic", "#94a3b8", "#475569");

    // Never construct or paint QPixmap off the GUI thread (e.g. QFileSystemModel's QFileInfoGatherer).
    if (QCoreApplication::instance() != nullptr &&
        QThread::currentThread() != QCoreApplication::instance()->thread()) {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        const QString fallbackKey = cacheKey.left(4) + QLatin1String("file");
        if (auto it = m_cache.constFind(fallbackKey); it != m_cache.constEnd()) return it.value();
        return QIcon();
    }

    QPixmap pix(32, 32);
    pix.setDevicePixelRatio(2.0);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QColor monoBg(QStringLiteral("#64748b"));
    const QColor monoDir(QStringLiteral("#7c8aa0"));
    auto col = [&](const char *hex) { return colorize ? QColor(QString::fromLatin1(hex)) : monoBg; };
    auto pcol = [&](const char *darkHex, const char *lightHex) {
        return colorize ? QColor(QString::fromLatin1(isDark ? darkHex : lightHex)) : monoBg;
    };
    auto dcol = [&](const char *hex) { return colorize ? QColor(QString::fromLatin1(hex)) : monoDir; };

    if (key == QLatin1String("dir_src")) drawFolderVector(p, dcol("#38bdf8"), col("#0369a1"), QStringLiteral("S"));
    else if (key == QLatin1String("dir_tests")) drawFolderVector(p, dcol("#34d399"), col("#047857"), QStringLiteral("T"));
    else if (key == QLatin1String("dir_scripts")) drawFolderVector(p, dcol("#2dd4bf"), col("#0f766e"), QStringLiteral(">"));
    else if (key == QLatin1String("dir_docs")) drawFolderVector(p, dcol("#a78bfa"), col("#6d28d9"), QStringLiteral("D"));
    else if (key == QLatin1String("dir_build")) drawFolderVector(p, dcol("#64748b"), col("#334155"), QStringLiteral("B"));
    else if (key == QLatin1String("dir")) drawFolderVector(p, dcol("#60a5fa"), col("#1d4ed8"), QString());
    else if (key == QLatin1String("cpp")) drawBadgeVector(p, col("#0284c7"), Qt::white, QStringLiteral("C++"), 6);
    else if (key == QLatin1String("hpp")) drawBadgeVector(p, col("#7c3aed"), Qt::white, QStringLiteral("H"), 8);
    else if (key == QLatin1String("c")) drawBadgeVector(p, col("#2563eb"), Qt::white, QStringLiteral("C"), 8);
    else if (key == QLatin1String("sh")) drawBadgeVector(p, col("#059669"), Qt::white, QStringLiteral(">_"), 7);
    else if (key == QLatin1String("build")) drawBuildVector(p, col("#b45309"), Qt::white);
    else if (key == QLatin1String("py")) drawBadgeVector(p, col("#eab308"), colorize ? QColor(QStringLiteral("#0f172a")) : Qt::white, QStringLiteral("PY"), 7);
    else if (key == QLatin1String("fortran")) drawBadgeVector(p, col("#db2777"), Qt::white, QStringLiteral("F90"), 5);
    else if (key == QLatin1String("cuda")) drawBadgeVector(p, pcol("#84cc16", "#65a30d"), colorize ? QColor(QStringLiteral("#0f172a")) : Qt::white, QStringLiteral("CU"), 7);
    else if (key == QLatin1String("asm")) drawBadgeVector(p, pcol("#dc2626", "#b91c1c"), Qt::white, QStringLiteral("ASM"), 5);
    else if (key == QLatin1String("nasm")) drawBadgeVector(p, pcol("#e11d48", "#9f1239"), Qt::white, QStringLiteral("NSM"), 5);
    else if (key == QLatin1String("rust")) drawBadgeVector(p, pcol("#ea580c", "#c2410c"), Qt::white, QStringLiteral("RS"), 7);
    else if (key == QLatin1String("zig")) drawBadgeVector(p, pcol("#f59e0b", "#d97706"), colorize ? QColor(QStringLiteral("#0f172a")) : Qt::white, QStringLiteral("ZIG"), 5);
    else if (key == QLatin1String("odin")) drawBadgeVector(p, pcol("#3b82f6", "#1d4ed8"), Qt::white, QStringLiteral("ODN"), 5);
    else if (key == QLatin1String("lua")) drawBadgeVector(p, pcol("#6366f1", "#4338ca"), Qt::white, QStringLiteral("LUA"), 5);
    else if (key == QLatin1String("config")) drawBadgeVector(p, col("#0d9488"), Qt::white, QStringLiteral("{}"), 7);
    else if (key == QLatin1String("md")) drawDocVector(p, col("#6366f1"), true);
    else if (key == QLatin1String("doc")) drawDocVector(p, col("#64748b"), false);
    else if (key == QLatin1String("artifact")) drawBadgeVector(p, col("#475569"), QColor(QStringLiteral("#cbd5e1")), QStringLiteral("01"), 7);
    else drawDocVector(p, col("#94a3b8"), false);

    p.end();
    QIcon icon(pix);
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        m_cache.insert(cacheKey, icon);
    }
    return icon;
}

void FileIconProvider::refreshColorizeSetting() {
    m_colorize.store(isColorizeEnabled(), std::memory_order_relaxed);
    m_isDark.store(gridlock::core::managers::ThemeManager::instance().isDarkMode(),
                   std::memory_order_relaxed);
}

QIcon FileIconProvider::icon(const QFileInfo &info) const {
    return renderIconForKey(iconKeyForFile(info), m_colorize.load(std::memory_order_relaxed));
}

QIcon FileIconProvider::iconForName(const QString &fileName, bool isDir) const {
    return renderIconForKey(iconKeyForName(fileName, isDir), m_colorize.load(std::memory_order_relaxed));
}

QIcon FileIconProvider::icon(IconType type) const {
    return renderIconForKey(type == Folder ? QStringLiteral("dir") : QStringLiteral("file"),
                            m_colorize.load(std::memory_order_relaxed));
}

}  // namespace gridlock::ui
