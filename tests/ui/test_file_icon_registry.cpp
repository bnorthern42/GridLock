/**
 * @file test_file_icon_registry.cpp
 * @brief Offscreen Qt6 tests for `FileIconProvider`'s declarative icon registry,
 *        precedence tiers (exact filename > longest compound suffix > single extension > fallback),
 *        priority tie-breaking, unregister cleanup, and theme/cache invalidation.
 */

#include <QColor>
#include <QImage>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include "ScopedEnvGuard.hpp"

#include <array>

using gridlock::ui::FileIconDescriptor;
using gridlock::ui::FileIconKind;
using gridlock::ui::FileIconProvider;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

QColor dominantOpaqueColor(const QImage &img) {
    if (img.isNull()) return {};
    const QImage rgba = img.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < rgba.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(rgba.constScanLine(y));
        for (int x = 0; x < rgba.width(); ++x) {
            if (qAlpha(row[x]) >= 128) {
                return QColor::fromRgba(row[x]);
            }
        }
    }
    return {};
}

}  // namespace

class TestFileIconRegistry final : public QObject {
    Q_OBJECT

private slots:
    void testSnapshotParityAcrossBuiltInLanguagesAndThemes() {
        QTemporaryDir cfgDir;
        QVERIFY(cfgDir.isValid());
        ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

        // Built-in semantic keys: C/C++, Fortran, Rust, Zig/ZON, NASM, ASM, Odin, uppercase, exact filenames, fallback.
        QCOMPARE(FileIconProvider::iconKeyForName(u"main.c", false), QStringLiteral("c"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"solver.cpp", false), QStringLiteral("cpp"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"solver.hpp", false), QStringLiteral("hpp"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"kernel.f90", false), QStringLiteral("fortran"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"main.rs", false), QStringLiteral("rust"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"MAIN.RS", false), QStringLiteral("rust"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"main.zig", false), QStringLiteral("zig"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"build.zig.zon", false), QStringLiteral("zig"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"kernel.nasm", false), QStringLiteral("nasm"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"KERNEL.NASM", false), QStringLiteral("nasm"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"entry.s", false), QStringLiteral("asm"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"entry.S", false), QStringLiteral("asm"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"kernel.odin", false), QStringLiteral("odin"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"CMakeLists.txt", false), QStringLiteral("build"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"Makefile", false), QStringLiteral("build"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"meson.build", false), QStringLiteral("build"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"unknown.xyzunknown", false), QStringLiteral("file"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"src", true), QStringLiteral("dir_src"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"build-cmake", true), QStringLiteral("dir_build"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"misc", true), QStringLiteral("dir"));

        auto &tm = gridlock::core::ThemeManager::instance();
        const QString prevTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&]() {
            tm.setTheme(prevTheme,
                        gridlock::core::ThemeManager::polarityForTheme(prevTheme),
                        gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
        });
        tm.initialize();
        {
            QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
            s.setValue(QStringLiteral("appearance/colorize_icons"), true);
            s.sync();
        }

        FileIconProvider provider;
        provider.refreshColorizeSetting();

        const std::array<std::pair<QString, gridlock::core::managers::ThemePolarity>, 2> themes = {{
            {QStringLiteral("solarized_dark"), gridlock::core::managers::ThemePolarity::Dark},
            {QStringLiteral("daylight_light"), gridlock::core::managers::ThemePolarity::Light},
        }};
        const QStringList samples = {
            QStringLiteral("main.c"),      QStringLiteral("solver.cpp"),
            QStringLiteral("kernel.f90"),  QStringLiteral("main.rs"),
            QStringLiteral("MAIN.RS"),     QStringLiteral("main.zig"),
            QStringLiteral("build.zig.zon"), QStringLiteral("kernel.nasm"),
            QStringLiteral("KERNEL.NASM"), QStringLiteral("entry.s"),
            QStringLiteral("entry.S"),     QStringLiteral("kernel.odin"),
            QStringLiteral("Makefile"),
        };
        for (const auto &[themeId, polarity] : themes) {
            tm.setTheme(themeId, polarity, gridlock::core::managers::ThemeManager::ThemePersistence::Transient);
            const QImage fallbackImg =
                provider.iconForName(QStringLiteral("unknown.xyzunknown"), false).pixmap(QSize(16, 16), 2.0).toImage();
            QVERIFY(!fallbackImg.isNull());
            for (const QString &name : samples) {
                const QIcon ic = provider.iconForName(name, false);
                QVERIFY2(!ic.isNull(), qPrintable(name));
                const QImage img = ic.pixmap(QSize(16, 16), 2.0).toImage();
                QVERIFY2(!img.isNull() && dominantOpaqueColor(img).isValid(), qPrintable(name));
                QVERIFY2(img != fallbackImg, qPrintable(name));
            }
        }
    }

    void testPrecedenceCompoundSuffixExactFilenamePriorityAndUnregister() {
        QTemporaryDir cfgDir;
        QVERIFY(cfgDir.isValid());
        ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

        FileIconProvider::registerBuiltInIcons();
        FileIconProvider provider;

        auto cleanup = qScopeGuard([]() {
            FileIconProvider::unregisterIcon(u"test_single_baz");
            FileIconProvider::unregisterIcon(u"test_compound_bar_baz");
            FileIconProvider::unregisterIcon(u"test_exact_special");
            FileIconProvider::unregisterIcon(u"test_high_prio_baz");
        });

        // 1. Register single `.baz` and compound `.bar.baz`: `foo.bar.baz` must prefer compound suffix.
        FileIconDescriptor singleBaz;
        singleBaz.id = QStringLiteral("test_single_baz");
        singleBaz.extensions = {QStringLiteral(".baz")};
        singleBaz.kind = FileIconKind::Badge;
        singleBaz.badgeLabel = QStringLiteral("BAZ");
        singleBaz.badgeFontPixelSize = 5;
        singleBaz.darkHex = QStringLiteral("#0284c7");
        singleBaz.lightHex = QStringLiteral("#0369a1");
        singleBaz.priority = 10;
        QVERIFY(FileIconProvider::registerIcon(singleBaz));

        FileIconDescriptor compoundBarBaz;
        compoundBarBaz.id = QStringLiteral("test_compound_bar_baz");
        compoundBarBaz.extensions = {QStringLiteral(".bar.baz")};
        compoundBarBaz.kind = FileIconKind::Badge;
        compoundBarBaz.badgeLabel = QStringLiteral("BBZ");
        compoundBarBaz.badgeFontPixelSize = 5;
        compoundBarBaz.darkHex = QStringLiteral("#16a34a");
        compoundBarBaz.lightHex = QStringLiteral("#15803d");
        compoundBarBaz.priority = 0;  // Lower priority than singleBaz, but compound suffix is longer!
        QVERIFY(FileIconProvider::registerIcon(compoundBarBaz));

        QCOMPARE(FileIconProvider::iconKeyForName(u"alpha.baz", false), QStringLiteral("test_single_baz"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"foo.bar.baz", false), QStringLiteral("test_compound_bar_baz"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"FOO.BAR.BAZ", false), QStringLiteral("test_compound_bar_baz"));
        // Non-dot boundary (`foobar.baz`) must NOT match `.bar.baz`.
        QCOMPARE(FileIconProvider::iconKeyForName(u"foobar.baz", false), QStringLiteral("test_single_baz"));

        // 2. Exact filename beats both compound and single extension matches even with lower priority.
        FileIconDescriptor exactSpecial;
        exactSpecial.id = QStringLiteral("test_exact_special");
        exactSpecial.exactFileNames = {QStringLiteral("special.bar.baz")};
        exactSpecial.kind = FileIconKind::Badge;
        exactSpecial.badgeLabel = QStringLiteral("SPC");
        exactSpecial.badgeFontPixelSize = 5;
        exactSpecial.darkHex = QStringLiteral("#9333ea");
        exactSpecial.lightHex = QStringLiteral("#7e22ce");
        exactSpecial.priority = -5;
        QVERIFY(FileIconProvider::registerIcon(exactSpecial));
        QCOMPARE(FileIconProvider::iconKeyForName(u"special.bar.baz", false), QStringLiteral("test_exact_special"));

        // 3. Higher priority wins on equal-length extension collision, and cache invalidates cleanly.
        const QImage beforeImg =
            provider.iconForName(QStringLiteral("alpha.baz"), false).pixmap(QSize(16, 16), 2.0).toImage();

        FileIconDescriptor highPrioBaz = singleBaz;
        highPrioBaz.id = QStringLiteral("test_high_prio_baz");
        highPrioBaz.badgeLabel = QStringLiteral("HI!");
        highPrioBaz.darkHex = QStringLiteral("#dc2626");
        highPrioBaz.lightHex = QStringLiteral("#b91c1c");
        highPrioBaz.priority = 50;
        QVERIFY(FileIconProvider::registerIcon(highPrioBaz));
        QCOMPARE(FileIconProvider::iconKeyForName(u"alpha.baz", false), QStringLiteral("test_high_prio_baz"));

        const QImage afterImg =
            provider.iconForName(QStringLiteral("alpha.baz"), false).pixmap(QSize(16, 16), 2.0).toImage();
        QVERIFY(!afterImg.isNull());
        QVERIFY(beforeImg != afterImg);

        // 4. Unregistering restores lower-priority match and then generic `"file"` fallback.
        QVERIFY(FileIconProvider::unregisterIcon(u"test_high_prio_baz"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"alpha.baz", false), QStringLiteral("test_single_baz"));

        QVERIFY(FileIconProvider::unregisterIcon(u"test_exact_special"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"special.bar.baz", false), QStringLiteral("test_compound_bar_baz"));

        QVERIFY(FileIconProvider::unregisterIcon(u"test_compound_bar_baz"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"foo.bar.baz", false), QStringLiteral("test_single_baz"));

        QVERIFY(FileIconProvider::unregisterIcon(u"test_single_baz"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"alpha.baz", false), QStringLiteral("file"));
        QCOMPARE(FileIconProvider::iconKeyForName(u"foo.bar.baz", false), QStringLiteral("file"));
        QVERIFY(!FileIconProvider::unregisterIcon(u"test_single_baz"));
    }
};

QTEST_MAIN(TestFileIconRegistry)
#include "test_file_icon_registry.moc"
