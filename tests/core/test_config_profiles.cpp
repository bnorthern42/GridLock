/**
 * @file test_config_profiles.cpp
 * @brief Additional TestConfig slots covering session breakpoints, symbolic preservation,
 *        source substitutions, execution toolbar settings, terminal shell, and log-level persistence.
 */

#include "test_config.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/utils/GridlockLog.hpp"
#include "../../src/core/utils/SearchEverywhereEngine.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTextStream>
#include <iostream>
#include <sstream>
#include <toml++/toml.h>

void TestConfig::testSessionBreakpointsIniLogpointsTerminalRecoveryAndDeepPreview() {
    // 1. SessionManager stores rich breakpoints under [[session_breakpoints]] without clobbering [breakpoints] table.
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString wsToml = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(QDir(wsDir.path()).mkpath(QStringLiteral(".gridlock")));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("[breakpoints]\nsolver = [10, 20]\n");
    }
    gridlock::core::managers::SessionState st;
    gridlock::core::managers::SessionBreakpoint sbp;
    sbp.file = QStringLiteral("/tmp/solver.cpp");
    sbp.line = 42;
    sbp.condition = QStringLiteral("iter > 5");
    sbp.logMessage = QStringLiteral("iter={iter}");
    st.breakpoints.push_back(sbp);
    QVERIFY(gridlock::core::managers::SessionManager::instance().saveSession(wsToml, st));

    const auto parsedToml = toml::parse_file(wsToml.toStdString());
    QVERIFY(parsedToml["breakpoints"].is_table());
    QVERIFY(parsedToml["session_breakpoints"].is_array());
    const auto reloaded = gridlock::core::managers::SessionManager::instance().loadSession(wsToml);
    QVERIFY(reloaded.has_value());
    QCOMPARE(reloaded->breakpoints.size(), static_cast<size_t>(1));
    QCOMPARE(reloaded->breakpoints[0].line, 42);
    QCOMPARE(reloaded->breakpoints[0].condition, QStringLiteral("iter > 5"));

    // 2. No-workspace INI saveBreakpointConfigs round-trips logTemplate, isLogpoint, and autoContinue.
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(QString());
    gridlock::core::BreakpointConfig lp;
    lp.file = QStringLiteral("/tmp/halo.cpp");
    lp.line = 88;
    lp.isLogpoint = true;
    lp.logTemplate = QStringLiteral("rank={rank} step={step}");
    lp.autoContinue = true;
    cfg.saveBreakpointConfigs({lp}, QStringLiteral("ini_lp_target"));
    const auto restoredLps = cfg.breakpointConfigs(QStringLiteral("ini_lp_target"));
    QCOMPARE(restoredLps.size(), 1);
    QCOMPARE(restoredLps[0].logTemplate, QStringLiteral("rank={rank} step={step}"));
    QVERIFY(restoredLps[0].isLogpoint);
    QVERIFY(restoredLps[0].autoContinue);

    // 3. saveTerminalSettings recovers cleanly if `terminal` in config.toml was a non-table scalar.
    QTemporaryDir termIsoCfgDir;
    QVERIFY(termIsoCfgDir.isValid());
    const bool hadPrevTermCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevTermCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", termIsoCfgDir.path().toUtf8());
    auto restoreTermCfg = qScopeGuard([&]() {
        if (hadPrevTermCfg) {
            qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTermCfg);
        } else {
            qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        }
        cfg.loadConfig();
    });
    const QString cfgPath = QDir(gridlock::core::ConfigManager::configDirectory()).filePath(QStringLiteral("config.toml"));
    {
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("terminal = \"corrupt_scalar\"\n");
    }
    cfg.loadConfig();
    gridlock::core::TerminalSettings ts;
    ts.shellPath = QStringLiteral("/bin/sh");
    ts.fontFamily = QStringLiteral("Monospace");
    ts.fontSize = 11;
    cfg.saveTerminalSettings(ts);
    QCOMPARE(cfg.terminalSettings().shellPath, QStringLiteral("/bin/sh"));
    QCOMPARE(cfg.terminalSettings().fontSize, 11);

    // 4. SearchEverywhereEngine::loadFilePreviewSnippet returns non-empty snippets past line 300.
    const QString deepFile = wsDir.filePath(QStringLiteral("deep_source.cpp"));
    {
        QFile f(deepFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream out(&f);
        for (int i = 1; i <= 400; ++i) {
            out << "int line_marker_" << i << " = " << i << "; // padding text to exceed 32KB over 400 lines ____________________\n";
        }
    }
    int startLine = 0;
    int highlightedBlock = -1;
    const QString snippet = gridlock::core::utils::SearchEverywhereEngine::loadFilePreviewSnippet(
        deepFile, 350, 15, &startLine, &highlightedBlock);
    QVERIFY(!snippet.isEmpty());
    QCOMPARE(startLine, 335);
    QCOMPARE(highlightedBlock, 15);
    QVERIFY(snippet.contains(QStringLiteral("> 350 | int line_marker_350")));
}

void TestConfig::testSaveBreakpointsPreservesSymbolicConfigs() {
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsTmp.path());
    const QString target = QStringLiteral("sym_preserve_target");
    const QString srcFile = QDir(wsTmp.path()).filePath(QStringLiteral("main.cpp"));
    {
        QFile f(srcFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("int main() { return 0; }\n");
    }

    gridlock::core::BreakpointConfig lineBp;
    lineBp.file = srcFile;
    lineBp.line = 1;
    lineBp.condition = QStringLiteral("x == 1");
    gridlock::core::BreakpointConfig symBp;
    symBp.symbol = QStringLiteral("MPI_Barrier");
    symBp.condition = QStringLiteral("rank == 0");
    cfg.saveBreakpointConfigs({lineBp, symBp}, target);

    // Updating source-line breakpoints (even removing all file:line entries) must NOT prune symbolic rows.
    QHash<QString, QSet<int>> emptyLineBps;
    cfg.saveBreakpoints(emptyLineBps, target);
    const auto remaining = cfg.breakpointConfigs(target);
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining[0].symbol, QStringLiteral("MPI_Barrier"));
    QCOMPARE(remaining[0].condition, QStringLiteral("rank == 0"));

    cfg.setWorkspace(prevWs);
}

void TestConfig::testSaveSourceSubstitutionsPreservesTomlAndRejectsCorrupt() {
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsTmp.path());

    const QString wsToml = wsTmp.filePath(QStringLiteral(".gridlock/workspace.toml"));
    QVERIFY(QDir(wsTmp.path()).mkpath(QStringLiteral(".gridlock")));
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("[appearance]\ntheme = \"nord_dark\"\n\n[breakpoints]\nmain = [12]\n");
    }

    cfg.saveSourceSubstitutions({{QStringLiteral("/build/src"), QStringLiteral("/local/src")}});
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString body = QString::fromUtf8(f.readAll());
        QVERIFY(body.contains(QStringLiteral("[appearance]")) && body.contains(QStringLiteral("nord_dark")));
        QVERIFY(body.contains(QStringLiteral("[breakpoints]")));
        QVERIFY(body.contains(QStringLiteral("/build/src")) && body.contains(QStringLiteral("/local/src")));
    }

    // Corrupt TOML must NOT be wiped by saveSourceSubstitutions(), and a .bak backup must be preserved.
    const QByteArray corruptBytes = "[appearance\ntheme = broken\n";
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(corruptBytes);
    }
    cfg.saveSourceSubstitutions({{QStringLiteral("/a"), QStringLiteral("/b")}});
    {
        QFile f(wsToml);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        QCOMPARE(f.readAll(), corruptBytes);
    }
    QVERIFY(QFileInfo::exists(wsToml + QStringLiteral(".bak")));

    cfg.setWorkspace(prevWs);
}

void TestConfig::testExecutionToolbarSettingsTomlRoundTrip() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const QByteArray prevEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
        gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
        if (hadEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevEnv);
        else qunsetenv("GRIDLOCK_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    QCOMPARE(cfg.showExecutionButtonLabels(), false);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("standard"));

    int notifyCount = 0;
    QObject listenerCtx;
    cfg.registerExecutionToolbarStyleListener(&listenerCtx, [&]() { ++notifyCount; });

    cfg.setShowExecutionButtonLabels(true);
    cfg.setExecutionButtonSize(QStringLiteral("Large"));
    QCOMPARE(notifyCount, 2);
    QCOMPARE(cfg.showExecutionButtonLabels(), true);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("large"));

    const QString tomlPath = cfg.configFilePath();
    QFile f(tomlPath);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString rawToml = QString::fromUtf8(f.readAll());
    QVERIFY(rawToml.contains(QStringLiteral("[toolbar]")));
    QVERIFY(rawToml.contains(QStringLiteral("show_execution_button_labels = true")));
    QVERIFY(rawToml.contains(QStringLiteral("execution_button_size = 'large'")) ||
            rawToml.contains(QStringLiteral("execution_button_size = \"large\"")));

    // Reload from disk to verify TOML deserialization round-trip.
    cfg.loadConfig();
    QCOMPARE(cfg.showExecutionButtonLabels(), true);
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("large"));

    // Verify Compact, Standard, and invalid fallback normalization.
    cfg.setExecutionButtonSize(QStringLiteral("Compact"));
    cfg.loadConfig();
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("compact"));

    cfg.setExecutionButtonSize(QStringLiteral("unexpected_size"));
    cfg.loadConfig();
    QCOMPARE(cfg.executionButtonSize(), QStringLiteral("standard"));

    cfg.setShowExecutionButtonLabels(false);
    cfg.loadConfig();
    QCOMPARE(cfg.showExecutionButtonLabels(), false);
}

void TestConfig::testTerminalShellPersistenceRoundTrip() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
        else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    // 1. Bare shell name "zsh" persists verbatim across full disk reload (never resets to /bin/sh).
    cfg.saveTerminalSettings({QStringLiteral("zsh"), QStringLiteral("JetBrains Mono"), 13});
    cfg.loadConfig();
    auto loaded = cfg.terminalSettings();
    QCOMPARE(loaded.shellPath, QStringLiteral("zsh"));
    QCOMPARE(loaded.fontFamily, QStringLiteral("JetBrains Mono"));
    QCOMPARE(loaded.fontSize, 13);

    // 2. Absolute shell path "/usr/bin/zsh" persists verbatim across full disk reload.
    cfg.saveTerminalSettings({QStringLiteral("/usr/bin/zsh"), QStringLiteral("FiraCode Nerd Font"), 12});
    cfg.loadConfig();
    loaded = cfg.terminalSettings();
    QCOMPARE(loaded.shellPath, QStringLiteral("/usr/bin/zsh"));
    QCOMPARE(loaded.fontFamily, QStringLiteral("FiraCode Nerd Font"));
    QCOMPARE(loaded.fontSize, 12);

    // 3. Clearing shell_path falls back cleanly to $SHELL or /bin/bash (never empty string).
    cfg.saveTerminalSettings({QString(), QStringLiteral("Monospace"), 11});
    cfg.loadConfig();
    loaded = cfg.terminalSettings();
    QVERIFY2(!loaded.shellPath.trimmed().isEmpty(),
             "Empty shell_path must fall back to $SHELL or /bin/bash");
}

void TestConfig::testKitppLoggerLevelFiltering() {
    using namespace gridlock::core::log;
    const LogLevel prevLevel = currentLogLevel();
    std::ostringstream capture;
    std::streambuf* prevClogBuf = std::clog.rdbuf(capture.rdbuf());
    auto restore = qScopeGuard([prevLevel, prevClogBuf]() { std::clog.rdbuf(prevClogBuf); setLogLevel(prevLevel); });
    auto emitAll = [&]() {
        capture.str(""); capture.clear();
        int evalCount = 0;
        auto mk = [&](const char* label) -> QString { ++evalCount; return QString::fromLatin1(label); };
        glLogError("test", mk("err_msg"));
        glLogWarn("test", mk("warn_msg"));
        glLogInfo("test", mk("info_msg"));
        glLogTrace("test", mk("trace_msg"));
        return std::pair<QString, int>(QString::fromStdString(capture.str()), evalCount);
    };

    setLogLevel(LogLevel::Off);
    const auto [offOut, offEval] = emitAll();
    QVERIFY(offOut.isEmpty());
    QCOMPARE(offEval, 0);

    setLogLevel(LogLevel::Warn);
    const auto [warnOut, warnEval] = emitAll();
    QCOMPARE(warnEval, 2);
    QVERIFY(warnOut.contains(QStringLiteral("[ERROR]")) && warnOut.contains(QStringLiteral("err_msg")));
    QVERIFY(warnOut.contains(QStringLiteral("[WARNING]")) && warnOut.contains(QStringLiteral("warn_msg")));
    QVERIFY(!warnOut.contains(QStringLiteral("info_msg")) && !warnOut.contains(QStringLiteral("trace_msg")));

    setLogLevel(LogLevel::Info);
    const auto [infoOut, infoEval] = emitAll();
    QCOMPARE(infoEval, 3);
    QVERIFY(infoOut.contains(QStringLiteral("[INFO]")) && infoOut.contains(QStringLiteral("info_msg")));
    QVERIFY(infoOut.contains(QStringLiteral("[WARNING]")) && !infoOut.contains(QStringLiteral("trace_msg")));

    setLogLevel(LogLevel::Trace);
    const auto [traceOut, traceEval] = emitAll();
    QCOMPARE(traceEval, 4);
    QVERIFY(traceOut.contains(QStringLiteral("[TRACE]")) && traceOut.contains(QStringLiteral("trace_msg")));
    QVERIFY(traceOut.contains(QStringLiteral("[gridlock][test]")));
}

void TestConfig::testTerminalLogLevelPersistenceAndRuntimeSync() {
    using namespace gridlock::core::log;
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const LogLevel prevLevel = currentLogLevel();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg, prevLevel]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
        setLogLevel(prevLevel);
    });
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    QCOMPARE(cfg.terminalLogLevel(), QStringLiteral("warn"));
    for (const QString& lvl : {QStringLiteral("off"), QStringLiteral("info"), QStringLiteral("trace"), QStringLiteral("warn")}) {
        cfg.setTerminalLogLevel(lvl);
        QCOMPARE(logLevelToString(currentLogLevel()), lvl);
        cfg.loadConfig();
        QCOMPARE(cfg.terminalLogLevel(), lvl);
    }
}
