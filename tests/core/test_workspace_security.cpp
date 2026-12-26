/**
 * @file test_workspace_security.cpp
 * @brief Headless QTest suite verifying WorkspaceSecurityGuard command/argument isolation,
 *        Trojan Source bidi detection, and ANSI/OSC process output sanitization.
 */

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/project/BuildProfileManager.hpp"
#include "../../src/core/utils/WorkspaceSecurityGuard.hpp"

using gridlock::core::BuildProfile;
using gridlock::core::BuildProfileManager;
using gridlock::core::BuildToolKind;
using gridlock::core::utils::WorkspaceSecurityGuard;

class TestWorkspaceSecurity : public QObject {
    Q_OBJECT

private slots:
    void testCommandAndArgumentIsolation() {
        QTemporaryDir cfgTmp;
        QTemporaryDir wsDir;
        QVERIFY(cfgTmp.isValid() && wsDir.isValid());
        const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
        const auto restoreCfg = qScopeGuard([&]() {
            gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
            if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
            else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
            gridlock::core::ConfigManager::instance().loadConfig();
        });
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
        gridlock::core::ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
        gridlock::core::ConfigManager::instance().loadConfig();

        // Craft malicious directory and filename containing shell metacharacters.
        const QString trickyDir = wsDir.filePath(QStringLiteral("proj; $(whoami) `id` \"quoted\""));
        QVERIFY(QDir().mkpath(trickyDir));
        gridlock::core::ConfigManager::instance().trustWorkspace(trickyDir);
        const QString srcFile = trickyDir + QStringLiteral("/main's $(id).cpp");
        {
            QFile f(srcFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("int main() { return 0; }\n");
            f.close();
        }

        // 1. Direct QProcess program+arguments build command keeps metacharacters isolated as argv elements.
        const auto spec = BuildProfileManager::buildCommand(srcFile, trickyDir, BuildProfile::Debug);
        QVERIFY(!spec.program.isEmpty());
        QVERIFY(spec.program != QStringLiteral("/bin/sh"));
        QVERIFY(spec.arguments.contains(srcFile));

        // 2. shellCommand uses POSIX single-quote escaping so $(whoami) and `id` cannot expand in /bin/sh.
        const QString quoted = WorkspaceSecurityGuard::shellQuotePosix(QStringLiteral("foo; rm -rf /tmp/x $(whoami) `id` 'q'"));
        QVERIFY(quoted.startsWith(QLatin1Char('\'')));
        QVERIFY(quoted.endsWith(QLatin1Char('\'')));
        QVERIFY(quoted.contains(QStringLiteral("'\\''")));
        QVERIFY(spec.shellCommand.contains(WorkspaceSecurityGuard::shellQuotePosix(srcFile)));
    }

    void testTrojanSourceBidiDetection() {
        // Clean international UTF-8 comments/strings without bidi override controls pass cleanly.
        const QString cleanSource = QStringLiteral(
            "// 日本語コメント / Привет мир / مرحبا\n"
            "const char* msg = \"café naïve\";\n");
        QVERIFY(WorkspaceSecurityGuard::detectBidiControls(cleanSource).isEmpty());

        // Trojan Source RLO (U+202E) and LRI (U+2066) / PDI (U+2069) return exact 1-based line & 0-based col.
        const QString trojanSource = QStringLiteral("int access = 0;\n"
                                                    "if (role != \"user\" ")
                                     + QChar(0x202E)
                                     + QStringLiteral(" /* ")
                                     + QChar(0x2066)
                                     + QStringLiteral("admin")
                                     + QChar(0x2069)
                                     + QStringLiteral(" */) {}\n");
        const auto hits = WorkspaceSecurityGuard::detectBidiControls(trojanSource);
        QCOMPARE(hits.size(), 3);
        QCOMPARE(hits[0].line, 2);
        QCOMPARE(hits[0].column, 19);
        QCOMPARE(hits[0].codePoint, static_cast<char32_t>(0x202E));
        QCOMPARE(hits[1].line, 2);
        QCOMPARE(hits[1].codePoint, static_cast<char32_t>(0x2066));
        QCOMPARE(hits[2].line, 2);
        QCOMPARE(hits[2].codePoint, static_cast<char32_t>(0x2069));
    }

    void testAnsiAndOscEscapeSanitization() {
        // Strip OSC 0 (title), OSC 52 (clipboard hijack), DCS, CSI colors, and BEL while keeping text/tabs/newlines.
        const QString hostile = QStringLiteral("Rank 0:\t")
                                + QStringLiteral("\x1b]0;PWNED_TITLE\x07")
                                + QStringLiteral("\x1b]52;c;SGVsbG8=\x1b\\")
                                + QStringLiteral("\x1bP1$r0m\x1b\\")
                                + QStringLiteral("\x1b[31mERROR\x1b[0m\x07\nLine 2\r\n");
        const QString clean = WorkspaceSecurityGuard::sanitizeProcessOutput(hostile);
        QCOMPARE(clean, QStringLiteral("Rank 0:\tERROR\nLine 2\r\n"));
        QVERIFY(!clean.contains(QStringLiteral("PWNED_TITLE")));
        QVERIFY(!clean.contains(QStringLiteral("SGVsbG8=")));
        QVERIFY(!clean.contains(QLatin1Char('\x1b')));
        QVERIFY(!clean.contains(QLatin1Char('\x07')));
    }
};

QTEST_GUILESS_MAIN(TestWorkspaceSecurity)
#include "test_workspace_security.moc"
