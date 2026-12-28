/**
 * @file FileIconProvider.cpp
 * @brief Declarative, registry-backed high-DPI theme-aware file and semantic folder icon provider.
 *
 * Resolves icons strictly through a thread-safe declarative registry with deterministic precedence:
 *   1. Exact filename match (highest priority wins)
 *   2. Longest matching compound extension suffix (e.g. `.zig.zon` before `.zon`)
 *   3. Single extension match (highest priority wins)
 *   4. Generic fallback (`"file"` or `"dir"`)
 */

#include "FileIconProvider.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginIdeBridgeStores.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"
#include "gridlock/plugin_ide_api.h"

#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
#include <QSvgRenderer>
#endif

#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSettings>
#include <QThread>

#include <algorithm>
#include <vector>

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

struct RegisteredIconEntry {
    FileIconDescriptor descriptor;
    uint64_t order = 0;
};

struct IconRegistryState {
    std::mutex mutex;
    bool builtInsRegistered = false;
    uint64_t nextOrder = 1;
    std::atomic<uint64_t> generation{1};
    std::vector<RegisteredIconEntry> entries;
};

IconRegistryState &iconRegistry() {
    static IconRegistryState s_registry;
    return s_registry;
}

FileIconDescriptor normalizeDescriptor(FileIconDescriptor desc) {
    desc.id = desc.id.trimmed();
    QStringList normExact;
    for (const QString &name : desc.exactFileNames) {
        const QString t = name.trimmed();
        if (!t.isEmpty()) normExact.append(t);
    }
    desc.exactFileNames = std::move(normExact);

    QStringList normPrefixes;
    for (const QString &pref : desc.namePrefixes) {
        const QString t = pref.trimmed();
        if (!t.isEmpty()) normPrefixes.append(t);
    }
    desc.namePrefixes = std::move(normPrefixes);

    QStringList normExts;
    for (const QString &rawExt : desc.extensions) {
        QString t = rawExt.trimmed();
        if (t.isEmpty()) continue;
        if (!t.startsWith(QLatin1Char('.'))) t.prepend(QLatin1Char('.'));
        if (t.size() > 1) normExts.append(t);
    }
    desc.extensions = std::move(normExts);
    return desc;
}

void upsertEntryLocked(IconRegistryState &reg, const FileIconDescriptor &rawDesc) {
    FileIconDescriptor desc = normalizeDescriptor(rawDesc);
    if (desc.id.isEmpty()) return;
    const uint64_t order = reg.nextOrder++;
    for (auto &entry : reg.entries) {
        if (entry.descriptor.id == desc.id) {
            entry.descriptor = std::move(desc);
            entry.order = order;
            reg.generation.fetch_add(1, std::memory_order_acq_rel);
            return;
        }
    }
    reg.entries.push_back(RegisteredIconEntry{std::move(desc), order});
    reg.generation.fetch_add(1, std::memory_order_acq_rel);
}

FileIconDescriptor makeRoleIcon(const QString &id,
                                const QString &themeRole,
                                const QString &darkHex,
                                const QString &lightHex,
                                QStringList exactFileNames,
                                QStringList extensions,
                                bool isDir = false,
                                QStringList namePrefixes = {}) {
    FileIconDescriptor d;
    d.id = id;
    d.exactFileNames = std::move(exactFileNames);
    d.namePrefixes = std::move(namePrefixes);
    d.extensions = std::move(extensions);
    d.kind = FileIconKind::ThemeRole;
    d.themeRole = themeRole;
    d.darkHex = darkHex;
    d.lightHex = lightHex;
    d.isDir = isDir;
    return d;
}

FileIconDescriptor makeBadgeIcon(const QString &id,
                                 const QString &badgeLabel,
                                 int pixelSize,
                                 const QString &darkHex,
                                 const QString &lightHex,
                                 const QString &badgeFgHex,
                                 QStringList extensions,
                                 QStringList exactFileNames = {}) {
    FileIconDescriptor d;
    d.id = id;
    d.exactFileNames = std::move(exactFileNames);
    d.extensions = std::move(extensions);
    d.kind = FileIconKind::Badge;
    d.badgeLabel = badgeLabel;
    d.badgeFontPixelSize = pixelSize;
    d.darkHex = darkHex;
    d.lightHex = lightHex;
    d.badgeFgHex = badgeFgHex;
    d.isDir = false;
    return d;
}

void populateBuiltInDescriptorsLocked(IconRegistryState &reg) {
    if (reg.builtInsRegistered) return;
    reg.builtInsRegistered = true;

    const auto &buildReg = gridlock::core::BuildSystemRegistry::instance();
    QStringList buildDirExact = buildReg.allIgnoredBuildDirs();
    for (const QString &extra : {QStringLiteral("out"), QStringLiteral("dist")}) {
        if (!buildDirExact.contains(extra, Qt::CaseInsensitive)) buildDirExact.append(extra);
    }
    QStringList buildDirPrefixes = buildReg.allIgnoredBuildDirPrefixes();
    if (!buildDirPrefixes.contains(QStringLiteral("build"), Qt::CaseInsensitive)) {
        buildDirPrefixes.append(QStringLiteral("build"));
    }

    // Collect native build-system manifest filenames (keeping language/config files like
    // `build.zig.zon`, `Cargo.toml`, and `ols.json` on their language/config icons).
    QStringList buildManifestNames = {
        QStringLiteral("build.ninja"),   QStringLiteral("config.h.in"),
        QStringLiteral("Makefile.am"),   QStringLiteral("Makefile.in"),
        QStringLiteral("Makefile.inc"),  QStringLiteral("Makefile.defs"),
        QStringLiteral("Makefile.rules"),
    };
    for (const auto &prov : buildReg.providers()) {
        if (!prov) continue;
        const auto kind = prov->legacyToolKind();
        if (kind != gridlock::core::BuildToolKind::Meson && kind != gridlock::core::BuildToolKind::Bazel &&
            kind != gridlock::core::BuildToolKind::CMake && kind != gridlock::core::BuildToolKind::Autotools &&
            kind != gridlock::core::BuildToolKind::Make) {
            continue;
        }
        for (const QString &marker : prov->manifestMarkers()) {
            if (!buildManifestNames.contains(marker, Qt::CaseInsensitive)) buildManifestNames.append(marker);
        }
    }

    const std::vector<FileIconDescriptor> builtIns = {
        // Semantic folders
        makeRoleIcon(QStringLiteral("dir_src"), QStringLiteral("folder_src"),
                     QStringLiteral("#38bdf8"), QStringLiteral("#0369a1"),
                     {QStringLiteral("src"), QStringLiteral("source"), QStringLiteral("include")},
                     {}, true),
        makeRoleIcon(QStringLiteral("dir_tests"), QStringLiteral("folder"),
                     QStringLiteral("#34d399"), QStringLiteral("#047857"),
                     {QStringLiteral("tests"), QStringLiteral("test")},
                     {}, true),
        makeRoleIcon(QStringLiteral("dir_scripts"), QStringLiteral("folder"),
                     QStringLiteral("#2dd4bf"), QStringLiteral("#0f766e"),
                     {QStringLiteral("scripts"), QStringLiteral("bin")},
                     {}, true),
        makeRoleIcon(QStringLiteral("dir_docs"), QStringLiteral("folder"),
                     QStringLiteral("#a78bfa"), QStringLiteral("#6d28d9"),
                     {QStringLiteral("docs"), QStringLiteral("doc"), QStringLiteral("tutorial")},
                     {}, true),
        makeRoleIcon(QStringLiteral("dir_build"), QStringLiteral("folder"),
                     QStringLiteral("#64748b"), QStringLiteral("#475569"),
                     buildDirExact,
                     {}, true, buildDirPrefixes),
        makeRoleIcon(QStringLiteral("dir"), QStringLiteral("folder"),
                     QStringLiteral("#60a5fa"), QStringLiteral("#1d4ed8"),
                     {}, {}, true),

        // Build system definitions (exact filenames take Tier-1 precedence over `.txt`/`.in`/`.ac`)
        makeRoleIcon(QStringLiteral("build"), QStringLiteral("file_build"),
                     QStringLiteral("#f59e0b"), QStringLiteral("#b45309"),
                     buildManifestNames,
                     {QStringLiteral(".cmake"), QStringLiteral(".mk"), QStringLiteral(".mak"),
                      QStringLiteral(".make"), QStringLiteral(".m4")}),

        // Core source, header, scripting, data, documentation, and artifact role icons
        makeRoleIcon(QStringLiteral("cpp"), QStringLiteral("file_cpp"),
                     QStringLiteral("#38bdf8"), QStringLiteral("#0369a1"),
                     {}, {QStringLiteral(".cpp"), QStringLiteral(".cc"), QStringLiteral(".cxx")}),
        makeRoleIcon(QStringLiteral("hpp"), QStringLiteral("file_header"),
                     QStringLiteral("#a78bfa"), QStringLiteral("#6d28d9"),
                     {}, {QStringLiteral(".hpp"), QStringLiteral(".h"), QStringLiteral(".hh"),
                          QStringLiteral(".hxx"), QStringLiteral(".inl")}),
        makeRoleIcon(QStringLiteral("c"), QStringLiteral("file_cpp"),
                     QStringLiteral("#60a5fa"), QStringLiteral("#1d4ed8"),
                     {}, {QStringLiteral(".c")}),
        makeRoleIcon(QStringLiteral("sh"), QStringLiteral("file_script"),
                     QStringLiteral("#34d399"), QStringLiteral("#047857"),
                     {QStringLiteral(".bashrc"), QStringLiteral(".bash_profile"),
                      QStringLiteral(".bash_login"), QStringLiteral(".bash_logout"),
                      QStringLiteral(".bash_aliases"), QStringLiteral(".profile"),
                      QStringLiteral(".zshrc"), QStringLiteral(".zshenv"),
                      QStringLiteral(".zprofile"), QStringLiteral(".zlogin"),
                      QStringLiteral(".zlogout"), QStringLiteral(".kshrc"),
                      QStringLiteral("PKGBUILD"), QStringLiteral("config.fish"),
                      QStringLiteral("fish_variables"), QStringLiteral(".cshrc"),
                      QStringLiteral(".tcshrc"), QStringLiteral(".login"),
                      QStringLiteral(".logout"), QStringLiteral("csh.cshrc"),
                      QStringLiteral("csh.login")},
                     {QStringLiteral(".sh"), QStringLiteral(".bash"), QStringLiteral(".zsh"),
                      QStringLiteral(".ksh"), QStringLiteral(".dash"), QStringLiteral(".ash"),
                      QStringLiteral(".mksh"), QStringLiteral(".ebuild"), QStringLiteral(".install"),
                      QStringLiteral(".fish"), QStringLiteral(".csh"), QStringLiteral(".tcsh")}),
        makeRoleIcon(QStringLiteral("py"), QStringLiteral("file_python"),
                     QStringLiteral("#eab308"), QStringLiteral("#a16207"),
                     {}, {QStringLiteral(".py"), QStringLiteral(".pyi")}),
        makeRoleIcon(QStringLiteral("fortran"), QStringLiteral("file_fortran"),
                     QStringLiteral("#f472b6"), QStringLiteral("#be185d"),
                     {}, {QStringLiteral(".f90"), QStringLiteral(".f95"), QStringLiteral(".f03"),
                          QStringLiteral(".f08"), QStringLiteral(".f77"), QStringLiteral(".f"),
                          QStringLiteral(".for")}),

        // High-DPI @2x programmatic vector badges
        makeBadgeIcon(QStringLiteral("cuda"), QStringLiteral("CU"), 7,
                      QStringLiteral("#84cc16"), QStringLiteral("#65a30d"), QStringLiteral("#0f172a"),
                      {QStringLiteral(".cu"), QStringLiteral(".cuh")}),
        makeBadgeIcon(QStringLiteral("nasm"), QStringLiteral("NSM"), 5,
                      QStringLiteral("#e11d48"), QStringLiteral("#9f1239"), QString(),
                      {QStringLiteral(".nasm")}),
        makeBadgeIcon(QStringLiteral("asm"), QStringLiteral("ASM"), 5,
                      QStringLiteral("#dc2626"), QStringLiteral("#b91c1c"), QString(),
                      {QStringLiteral(".s"), QStringLiteral(".asm"), QStringLiteral(".inc")}),
        makeBadgeIcon(QStringLiteral("rust"), QStringLiteral("RS"), 7,
                      QStringLiteral("#ea580c"), QStringLiteral("#c2410c"), QString(),
                      {QStringLiteral(".rs")}),
        makeBadgeIcon(QStringLiteral("zig"), QStringLiteral("ZIG"), 5,
                      QStringLiteral("#f59e0b"), QStringLiteral("#d97706"), QStringLiteral("#0f172a"),
                      {QStringLiteral(".zig.zon"), QStringLiteral(".zig"), QStringLiteral(".zon")}),
        makeBadgeIcon(QStringLiteral("odin"), QStringLiteral("ODN"), 5,
                      QStringLiteral("#3b82f6"), QStringLiteral("#1d4ed8"), QString(),
                      {QStringLiteral(".odin")}),
        makeBadgeIcon(QStringLiteral("lua"), QStringLiteral("LUA"), 5,
                      QStringLiteral("#6366f1"), QStringLiteral("#4338ca"), QString(),
                      {QStringLiteral(".lua")}),

        // Config, docs, artifacts, and generic fallback
        makeRoleIcon(QStringLiteral("config"), QStringLiteral("file_data"),
                     QStringLiteral("#2dd4bf"), QStringLiteral("#0f766e"),
                     {}, {QStringLiteral(".json"), QStringLiteral(".toml"), QStringLiteral(".yaml"),
                          QStringLiteral(".yml"), QStringLiteral(".xml"), QStringLiteral(".ini"),
                          QStringLiteral(".conf"), QStringLiteral(".cfg")}),
        makeRoleIcon(QStringLiteral("md"), QStringLiteral("file_doc"),
                     QStringLiteral("#818cf8"), QStringLiteral("#4338ca"),
                     {}, {QStringLiteral(".md"), QStringLiteral(".rst")}),
        makeRoleIcon(QStringLiteral("org"), QStringLiteral("file_doc"),
                     QStringLiteral("#10b981"), QStringLiteral("#047857"),
                     {}, {QStringLiteral(".org"), QStringLiteral(".org_archive")}),
        makeRoleIcon(QStringLiteral("doc"), QStringLiteral("file_doc"),
                     QStringLiteral("#94a3b8"), QStringLiteral("#475569"),
                     {}, {QStringLiteral(".txt")}),
        makeRoleIcon(QStringLiteral("artifact"), QStringLiteral("file_binary"),
                     QStringLiteral("#94a3b8"), QStringLiteral("#475569"),
                     {}, {QStringLiteral(".o"), QStringLiteral(".d"), QStringLiteral(".lo"),
                          QStringLiteral(".a"), QStringLiteral(".obj"), QStringLiteral(".dep"),
                          QStringLiteral(".pyc"), QStringLiteral(".so"), QStringLiteral(".elf")}),
        makeRoleIcon(QStringLiteral("file"), QStringLiteral("file_generic"),
                     QStringLiteral("#94a3b8"), QStringLiteral("#475569"),
                     {}, {}),
    };

    for (const FileIconDescriptor &desc : builtIns) {
        upsertEntryLocked(reg, desc);
    }
}

void ensureBuiltInsRegisteredLocked(IconRegistryState &reg) {
    if (!reg.builtInsRegistered) populateBuiltInDescriptorsLocked(reg);
}

}  // namespace

void FileIconProvider::registerBuiltInIcons() {
    auto &reg = iconRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    ensureBuiltInsRegisteredLocked(reg);
}

bool FileIconProvider::registerIcon(const FileIconDescriptor &descriptor) {
    if (descriptor.id.trimmed().isEmpty()) return false;
    auto &reg = iconRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    ensureBuiltInsRegisteredLocked(reg);
    upsertEntryLocked(reg, descriptor);
    return true;
}

bool FileIconProvider::unregisterIcon(QStringView id) {
    const QString key = id.trimmed().toString();
    if (key.isEmpty()) return false;
    auto &reg = iconRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    ensureBuiltInsRegisteredLocked(reg);
    const auto oldSize = reg.entries.size();
    reg.entries.erase(
        std::remove_if(reg.entries.begin(), reg.entries.end(),
                       [&](const RegisteredIconEntry &e) { return e.descriptor.id == key; }),
        reg.entries.end());
    if (reg.entries.size() != oldSize) {
        reg.generation.fetch_add(1, std::memory_order_acq_rel);
        return true;
    }
    return false;
}

FileIconDescriptor pluginIconToDescriptor(const gridlock::core::plugins::PluginFileIconSpec &spec) {
    FileIconDescriptor d;
    d.id = spec.id;
    d.exactFileNames = spec.exactFileNames;
    d.extensions = spec.extensions;
    d.priority = spec.priority;
    d.caseSensitive = spec.caseSensitive;
    d.isDir = false;
    if (spec.isSvg) {
        d.kind = FileIconKind::SvgVector;
        d.svgBytes = spec.svgBytes;
        d.badgeLabel = QStringLiteral("SVG");
        d.darkHex = QStringLiteral("#38bdf8");
        d.lightHex = QStringLiteral("#0369a1");
    } else {
        d.kind = FileIconKind::Badge;
        d.badgeLabel = spec.badgeText;
        d.badgeFontPixelSize = spec.badgeText.size() >= 4 ? 5 : (spec.badgeText.size() == 3 ? 6 : 7);
        auto roleHex = [](uint32_t role, bool dark) -> QString {
            switch (role) {
                case GRIDLOCK_ICON_COLOR_INFO: return dark ? QStringLiteral("#38bdf8") : QStringLiteral("#0369a1");
                case GRIDLOCK_ICON_COLOR_SUCCESS: return dark ? QStringLiteral("#34d399") : QStringLiteral("#047857");
                case GRIDLOCK_ICON_COLOR_WARNING: return dark ? QStringLiteral("#f59e0b") : QStringLiteral("#b45309");
                case GRIDLOCK_ICON_COLOR_ERROR: return dark ? QStringLiteral("#f87171") : QStringLiteral("#b91c1c");
                case GRIDLOCK_ICON_COLOR_MUTED: return dark ? QStringLiteral("#64748b") : QStringLiteral("#475569");
                case GRIDLOCK_ICON_COLOR_PRIMARY_TEXT: return dark ? QStringLiteral("#f8fafc") : QStringLiteral("#0f172a");
                case GRIDLOCK_ICON_COLOR_INVERSE_TEXT: return dark ? QStringLiteral("#0f172a") : QStringLiteral("#ffffff");
                case GRIDLOCK_ICON_COLOR_ACCENT:
                default: return dark ? QStringLiteral("#818cf8") : QStringLiteral("#4f46e5");
            }
        };
        d.darkHex = roleHex(spec.badgeBgRole, true);
        d.lightHex = roleHex(spec.badgeBgRole, false);
        d.badgeFgHex = roleHex(spec.badgeFgRole, true);
    }
    return d;
}

std::optional<FileIconDescriptor> FileIconProvider::findIconDescriptor(QStringView id) {
    const QString key = id.trimmed().toString();
    if (key.isEmpty()) return std::nullopt;
    if (const auto plug = gridlock::core::plugins::PluginFileIconStore::instance().findById(key);
        plug.has_value()) {
        return pluginIconToDescriptor(*plug);
    }
    auto &reg = iconRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    ensureBuiltInsRegisteredLocked(reg);
    for (const auto &entry : reg.entries) {
        if (entry.descriptor.id == key) return entry.descriptor;
    }
    return std::nullopt;
}

QStringList FileIconProvider::registeredIconIds() {
    QStringList ids;
    {
        auto &reg = iconRegistry();
        std::lock_guard<std::mutex> lock(reg.mutex);
        ensureBuiltInsRegisteredLocked(reg);
        ids.reserve(static_cast<qsizetype>(reg.entries.size()));
        for (const auto &entry : reg.entries) {
            ids.append(entry.descriptor.id);
        }
    }
    for (const auto &spec : gridlock::core::plugins::PluginFileIconStore::instance().allIcons()) {
        if (!ids.contains(spec.id)) ids.append(spec.id);
    }
    return ids;
}

uint64_t FileIconProvider::registryGeneration() noexcept {
    return iconRegistry().generation.load(std::memory_order_acquire) +
           gridlock::core::plugins::PluginFileIconStore::instance().generation();
}

FileIconProvider::FileIconProvider() : QAbstractFileIconProvider() {
    registerBuiltInIcons();
    refreshColorizeSetting();
    const bool onGuiThread =
        QCoreApplication::instance() != nullptr &&
        QThread::currentThread() == QCoreApplication::instance()->thread();
    if (onGuiThread) {
        auto &tm = gridlock::core::managers::ThemeManager::instance();
        m_themeModeConn = QObject::connect(
            &tm, &gridlock::core::managers::ThemeManager::themeModeChanged,
            [this](bool isDark) {
                m_isDark.store(isDark, std::memory_order_relaxed);
                clearCache();
            });
        m_themeIdConn = QObject::connect(
            &tm, &gridlock::core::managers::ThemeManager::themeChanged,
            [this](const QString &) {
                m_isDark.store(gridlock::core::managers::ThemeManager::instance().isDarkMode(),
                               std::memory_order_relaxed);
                clearCache();
            });
        for (const QString &k : registeredIconIds()) {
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
    std::vector<RegisteredIconEntry> allEntries;
    {
        auto &reg = iconRegistry();
        std::lock_guard<std::mutex> lock(reg.mutex);
        ensureBuiltInsRegisteredLocked(reg);
        allEntries = reg.entries;
    }
    if (!isDir) {
        uint64_t plugOrder = 1000000u;
        for (const auto &spec : gridlock::core::plugins::PluginFileIconStore::instance().allIcons()) {
            allEntries.push_back(RegisteredIconEntry{pluginIconToDescriptor(spec), plugOrder++});
        }
    }

    // Tier 1: Exact filename match (highest priority wins; later registration breaks ties).
    const RegisteredIconEntry *bestExact = nullptr;
    for (const auto &entry : allEntries) {
        const auto &d = entry.descriptor;
        if (d.isDir != isDir) continue;
        const Qt::CaseSensitivity cs = d.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        for (const QString &exact : d.exactFileNames) {
            if (fileName.compare(exact, cs) == 0) {
                if (!bestExact || d.priority > bestExact->descriptor.priority ||
                    (d.priority == bestExact->descriptor.priority && entry.order > bestExact->order)) {
                    bestExact = &entry;
                }
                break;
            }
        }
    }
    if (bestExact) return bestExact->descriptor.id;

    // Tier 1b (directories): longest prefix match (e.g. `build*` -> `dir_build`), then priority.
    if (isDir) {
        const RegisteredIconEntry *bestPrefix = nullptr;
        qsizetype bestPrefixLen = -1;
        for (const auto &entry : allEntries) {
            const auto &d = entry.descriptor;
            if (!d.isDir) continue;
            const Qt::CaseSensitivity cs = d.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            for (const QString &pref : d.namePrefixes) {
                if (fileName.startsWith(pref, cs)) {
                    const qsizetype len = pref.size();
                    if (!bestPrefix || len > bestPrefixLen ||
                        (len == bestPrefixLen && d.priority > bestPrefix->descriptor.priority) ||
                        (len == bestPrefixLen && d.priority == bestPrefix->descriptor.priority &&
                         entry.order > bestPrefix->order)) {
                        bestPrefix = &entry;
                        bestPrefixLen = len;
                    }
                }
            }
        }
        return bestPrefix ? bestPrefix->descriptor.id : QStringLiteral("dir");
    }

    // Tier 2 & Tier 3: Longest matching extension suffix (compound `.foo.bar` > single `.bar`),
    // then highest priority, then latest registration.
    const RegisteredIconEntry *bestExt = nullptr;
    qsizetype bestExtLen = -1;
    for (const auto &entry : allEntries) {
        const auto &d = entry.descriptor;
        if (d.isDir) continue;
        const Qt::CaseSensitivity cs = d.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        for (const QString &ext : d.extensions) {
            if (fileName.size() <= ext.size()) continue;
            if (fileName.endsWith(ext, cs)) {
                const qsizetype len = ext.size();
                if (!bestExt || len > bestExtLen ||
                    (len == bestExtLen && d.priority > bestExt->descriptor.priority) ||
                    (len == bestExtLen && d.priority == bestExt->descriptor.priority &&
                     entry.order > bestExt->order)) {
                    bestExt = &entry;
                    bestExtLen = len;
                }
            }
        }
    }
    if (bestExt) return bestExt->descriptor.id;

    // Tier 4: Generic fallback.
    return QStringLiteral("file");
}

QString FileIconProvider::iconKeyForFile(const QFileInfo &info) {
    const QString key = iconKeyForName(info.fileName(), info.isDir());
    if (key == QLatin1String("file") && !info.isDir() && info.suffix().isEmpty() && info.isExecutable()) {
        return QStringLiteral("artifact");
    }
    return key;
}

void FileIconProvider::clearCache() const {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_cache.clear();
}

QIcon FileIconProvider::renderIconForKey(const QString &key, bool colorize) const {
    return renderIconForKeyWithPolarity(key, colorize, m_isDark.load(std::memory_order_relaxed));
}

QIcon FileIconProvider::renderIconForKeyWithPolarity(const QString &key, bool colorize, bool isDark) const {
    const uint64_t gen = registryGeneration();
    QString cacheKey;
    cacheKey.reserve(4 + key.size());
    cacheKey.append(colorize ? QLatin1String("c:") : QLatin1String("m:"));
    cacheKey.append(isDark ? QLatin1String("d:") : QLatin1String("l:"));
    cacheKey.append(key);
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (m_cachedGeneration != gen) {
            m_cache.clear();
            m_cachedGeneration = gen;
        }
        if (auto it = m_cache.constFind(cacheKey); it != m_cache.constEnd()) return it.value();
    }

    auto descOpt = findIconDescriptor(key);
    if (!descOpt.has_value()) {
        descOpt = findIconDescriptor(u"file");
    }

    if (descOpt.has_value() && descOpt->kind == FileIconKind::ThemeRole) {
        const QString &hex = isDark ? descOpt->darkHex
                                    : (descOpt->lightHex.isEmpty() ? descOpt->darkHex : descOpt->lightHex);
        const QColor col = (colorize && !hex.isEmpty()) ? QColor(hex) : QColor();
        QIcon ic = gridlock::core::ThemeManager::iconForRole(descOpt->themeRole, col);
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (m_cachedGeneration == gen) m_cache.insert(cacheKey, ic);
        return ic;
    }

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
    auto pickColor = [&](const QString &darkHex, const QString &lightHex, const QColor &mono) {
        if (!colorize) return mono;
        const QString &chosen = isDark ? darkHex : (lightHex.isEmpty() ? darkHex : lightHex);
        const QColor c(chosen);
        return c.isValid() ? c : mono;
    };

    if (descOpt.has_value()) {
        const FileIconDescriptor &d = *descOpt;
        switch (d.kind) {
            case FileIconKind::FolderVector: {
                const QColor fill = pickColor(d.darkHex, d.lightHex, monoDir);
                const QColor acc = colorize && !d.folderAccentHex.isEmpty()
                                       ? QColor(d.folderAccentHex)
                                       : monoBg;
                drawFolderVector(p, fill, acc, d.badgeLabel);
                break;
            }
            case FileIconKind::Badge: {
                const QColor bg = pickColor(d.darkHex, d.lightHex, monoBg);
                const QColor fg = (colorize && !d.badgeFgHex.isEmpty())
                                      ? QColor(d.badgeFgHex)
                                      : QColor(Qt::white);
                drawBadgeVector(p, bg, fg, d.badgeLabel, d.badgeFontPixelSize);
                break;
            }
            case FileIconKind::DocVector: {
                const QColor acc = pickColor(d.darkHex, d.lightHex, monoBg);
                drawDocVector(p, acc, d.isMarkdownDoc);
                break;
            }
            case FileIconKind::BuildVector: {
                const QColor bg = pickColor(d.darkHex, d.lightHex, monoBg);
                const QColor fg = (colorize && !d.badgeFgHex.isEmpty())
                                      ? QColor(d.badgeFgHex)
                                      : QColor(Qt::white);
                drawBuildVector(p, bg, fg);
                break;
            }
            case FileIconKind::SvgVector: {
#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
                QSvgRenderer renderer(d.svgBytes);
                if (renderer.isValid()) {
                    renderer.render(&p, QRectF(1.0, 1.0, 14.0, 14.0));
                    break;
                }
#endif
                drawBadgeVector(p, pickColor(d.darkHex, d.lightHex, monoBg), QColor(Qt::white),
                                d.badgeLabel.isEmpty() ? QStringLiteral("SVG") : d.badgeLabel, 6);
                break;
            }
            case FileIconKind::ThemeRole:
                break;
        }
    } else {
        drawDocVector(p, colorize ? QColor(QStringLiteral("#94a3b8")) : monoBg, false);
    }

    p.end();
    QIcon icon(pix);
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (m_cachedGeneration == gen) m_cache.insert(cacheKey, icon);
    }
    return icon;
}

void FileIconProvider::refreshColorizeSetting() {
    m_colorize.store(isColorizeEnabled(), std::memory_order_relaxed);
    m_isDark.store(gridlock::core::managers::ThemeManager::instance().isDarkMode(),
                   std::memory_order_relaxed);
    clearCache();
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
