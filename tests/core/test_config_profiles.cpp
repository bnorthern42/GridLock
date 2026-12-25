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
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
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

void TestConfig::testSchemaV1RoundTripAndUnknownTablePreservation() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    // Fresh config.toml must start at schema_version = 1.
    const auto seeded = toml::parse_file(cfg.configFilePath().toStdString());
    QCOMPARE(seeded["schema_version"].value_or(0), 1);

    // Inject unknown [treesitter] and [caliper] tables to verify preservation across rewrites.
    {
        QFile f(cfg.configFilePath());
        QVERIFY(f.open(QIODevice::Append | QIODevice::Text));
        f.write("\n[treesitter]\nenabled = true\nmax_file_bytes = 262144\n\n[caliper]\ndefault_view = \"flamegraph\"\n");
    }
    cfg.loadConfig();

    cfg.setThemeName(QStringLiteral("nord_dark"));
    cfg.setColorSchemeMode(QStringLiteral("dark"));
    cfg.setEditorInputMode(QStringLiteral("emacs"));
    cfg.setWhichKeyDelayMs(420);
    cfg.setRainbowBracketsEnabled(false);
    cfg.setInlayHintsEnabled(true);
    cfg.setHideInlayHintsInZenMode(false);
    cfg.setInlayHintBlockEnd(false);
    cfg.setInlayHintDefaultArguments(true);
    cfg.setInlayHintTypeNameLimit(18);
    cfg.setRelativeLineNumbersEnabled(true);
    cfg.setShowGitBlameGutter(true);
    cfg.setGutterWidthBoundsPx(52, 92);
    cfg.setToolbarLayout({QStringLiteral("run"), QStringLiteral("flex_spacer"),
                          QStringLiteral("spacer"), QStringLiteral("stop")});
    gridlock::core::TerminalSettings ts;
    ts.shellPath = QStringLiteral("/usr/bin/zsh");
    ts.fontFamily = QStringLiteral("JetBrains Mono");
    ts.fontSize = 11;
    ts.colorSchemeOverride = QStringLiteral("auto");
    cfg.saveTerminalSettings(ts);

    // Reload from disk and verify canonical v1 structure and unknown table preservation.
    cfg.loadConfig();
    QCOMPARE(cfg.themeName(), QStringLiteral("nord_dark"));
    QCOMPARE(cfg.colorSchemeMode(), QStringLiteral("dark"));
    QCOMPARE(cfg.editorInputMode(), QStringLiteral("emacs"));
    QVERIFY(!cfg.vimModeEnabled());
    QVERIFY(cfg.emacsModeEnabled());
    QCOMPARE(cfg.whichKeyDelayMs(), 420);
    QCOMPARE(cfg.whatKeyDelayMs(), 420);
    QVERIFY(!cfg.rainbowBracketsEnabled());
    QVERIFY(cfg.inlayHintsEnabled());
    QVERIFY(!cfg.hideInlayHintsInZenMode());
    QVERIFY(!cfg.inlayHintBlockEnd());
    QVERIFY(cfg.inlayHintDefaultArguments());
    QCOMPARE(cfg.inlayHintTypeNameLimit(), 18);
    QVERIFY(cfg.relativeLineNumbersEnabled());
    QVERIFY(cfg.showGitBlameGutter());
    QCOMPARE(cfg.gutterMinWidthPx(), 52);
    QCOMPARE(cfg.gutterMaxWidthPx(), 92);
    QCOMPARE(cfg.toolbarLayout(), (QStringList{QStringLiteral("run"), QStringLiteral("flex_spacer"), QStringLiteral("stop")}));

    const auto parsed = toml::parse_file(cfg.configFilePath().toStdString());
    QCOMPARE(parsed["schema_version"].value_or(0), 1);
    QCOMPARE(QString::fromStdString(parsed["appearance"]["theme"].value_or(std::string{})), QStringLiteral("nord_dark"));
    QCOMPARE(QString::fromStdString(parsed["appearance"]["color_scheme_mode"].value_or(std::string{})), QStringLiteral("dark"));
    QCOMPARE(QString::fromStdString(parsed["editor"]["input_mode"].value_or(std::string{})), QStringLiteral("emacs"));
    QCOMPARE(parsed["editor"]["which_key_delay_ms"].value_or(0), 420);
    QCOMPARE(parsed["editor"]["highlighting"]["rainbow_brackets"].value_or(true), false);
    QCOMPARE(parsed["editor"]["inlay_hints"]["hide_in_zen_mode"].value_or(true), false);
    QCOMPARE(parsed["editor"]["inlay_hints"]["block_end"].value_or(true), false);
    QCOMPARE(parsed["editor"]["inlay_hints"]["default_arguments"].value_or(false), true);
    QCOMPARE(parsed["editor"]["inlay_hints"]["type_name_limit"].value_or(0), 18);
    QCOMPARE(parsed["editor"]["gutter"]["relative_line_numbers"].value_or(false), true);
    QCOMPARE(parsed["editor"]["gutter"]["show_git_blame"].value_or(false), true);
    QVERIFY(!parsed["terminal"].as_table() || !parsed["terminal"].as_table()->contains("color_scheme"));
    QVERIFY(parsed["treesitter"].is_table());
    QCOMPARE(parsed["treesitter"]["enabled"].value_or(false), true);
    QCOMPARE(parsed["treesitter"]["max_file_bytes"].value_or(0), 262144);
    QVERIFY(parsed["caliper"].is_table());
    QCOMPARE(QString::fromStdString(parsed["caliper"]["default_view"].value_or(std::string{})), QStringLiteral("flamegraph"));
    QVERIFY2(!QFileInfo::exists(isoCfgDir.filePath(QStringLiteral("workstation.conf"))),
             "Fresh v1 writes must never create workstation.conf");
}

void TestConfig::testCleanBreakLegacyConfigAndXdgIsolation() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
        gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        gridlock::core::ConfigManager::instance().loadConfig();
    });

    const QString cfgPath = isoCfgDir.filePath(QStringLiteral("config.toml"));
    const QString wsConfPath = isoCfgDir.filePath(QStringLiteral("workstation.conf"));
    const QString legacyHistPath = isoCfgDir.filePath(QStringLiteral("gdb_history"));

    // Write an unversioned legacy config.toml with old renamed keys plus security tables and [treesitter].
    {
        QFile f(cfgPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(
            "[appearance]\n"
            "theme_id = \"tokyo_night\"\n"
            "dark_mode = false\n"
            "\n"
            "[editing]\n"
            "rainbow_brackets = false\n"
            "\n"
            "[editor]\n"
            "vim_mode = true\n"
            "what_key_delay_ms = 900\n"
            "inlay_hint_block_end = true\n"
            "\n"
            "[global]\n"
            "clangd_path = \"/opt/legacy/clangd\"\n"
            "gdb_path = \"/opt/legacy/gdb\"\n"
            "\n"
            "[ui]\n"
            "toolbar_layout = [\"run\", \"stop\"]\n"
            "\n"
            "[plugins]\n"
            "disabled_ids = [\"sample.disabled\"]\n"
            "trusted_workspaces = [\"/srv/hpc/solver\"]\n"
            "\n"
            "[plugins.trusted_workspace_binaries]\n"
            "\"/srv/hpc/solver/.gridlock/plugins/demo.so\" = \"deadbeef01234567\"\n"
            "\n"
            "[treesitter]\n"
            "enabled = true\n");
    }

    // Write a legacy workstation.conf and legacy config-dir gdb_history; neither should be imported or mutated.
    {
        QSettings ws(wsConfPath, QSettings::IniFormat);
        ws.setValue(QStringLiteral("appearance/theme_id"), QStringLiteral("dracula"));
        ws.setValue(QStringLiteral("session/recent_sessions"), QStringList{QStringLiteral("/tmp/ws_legacy")});
        ws.sync();
    }
    const QByteArray wsConfBefore = [&]() {
        QFile f(wsConfPath);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }();
    {
        QFile hf(legacyHistPath);
        QVERIFY(hf.open(QIODevice::WriteOnly | QIODevice::Text));
        hf.write("break main\n");
    }

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    // 1. Clean-break load: no config.toml.v0.bak created, legacy renamed keys fall back to v1 defaults.
    QVERIFY2(!QFileInfo::exists(cfgPath + QStringLiteral(".v0.bak")),
             "Clean-break load must not create config.toml.v0.bak");
    QCOMPARE(cfg.themeName(), QStringLiteral("gridlock_slate"));
    QCOMPARE(cfg.colorSchemeMode(), QStringLiteral("auto"));
    QCOMPARE(cfg.editorInputMode(), QStringLiteral("default"));
    QCOMPARE(cfg.whichKeyDelayMs(), 350);
    QCOMPARE(cfg.rainbowBracketsEnabled(), true);
    QCOMPARE(cfg.inlayHintBlockEnd(), false);
    QCOMPARE(cfg.globalClangdPath(), QStringLiteral("clangd"));
    QCOMPARE(cfg.globalGdbPath(), QStringLiteral("gdb"));
    QCOMPARE(cfg.toolbarLayout(), gridlock::core::ConfigManager::defaultToolbarLayout());
    QVERIFY(cfg.recentSessions().isEmpty());

    // 2. Security trust tables and unknown [treesitter] survive load and subsequent v1 save verbatim.
    QVERIFY(cfg.isWorkspacePluginTrusted(QStringLiteral("/srv/hpc/solver/.gridlock/plugins/demo.so"),
                                         QStringLiteral("deadbeef01234567")));
    QVERIFY(cfg.disabledPluginIds().contains(QStringLiteral("sample.disabled")));

    cfg.setThemeName(QStringLiteral("nord_dark"));
    cfg.loadConfig();
    QCOMPARE(cfg.themeName(), QStringLiteral("nord_dark"));
    QVERIFY(cfg.isWorkspacePluginTrusted(QStringLiteral("/srv/hpc/solver/.gridlock/plugins/demo.so"),
                                         QStringLiteral("deadbeef01234567")));
    const auto savedToml = toml::parse_file(cfgPath.toStdString());
    QCOMPARE(savedToml["schema_version"].value_or(0), 1);
    const auto* trustedWsArr = savedToml["plugins"]["trusted_workspaces"].as_array();
    QVERIFY(trustedWsArr && trustedWsArr->size() == 1);
    QCOMPARE(QString::fromStdString((*trustedWsArr)[0].value_or(std::string{})),
             QStringLiteral("/srv/hpc/solver"));
    QVERIFY(savedToml["treesitter"].is_table());
    QCOMPARE(savedToml["treesitter"]["enabled"].value_or(false), true);

    // 3. workstation.conf is left completely untouched.
    {
        QFile f(wsConfPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), wsConfBefore);
    }

    // 4. Runtime state persists to state.toml under stateDirectory(); gdb_history lives directly in stateDirectory() without copying legacy file.
    QTemporaryDir wsSessionDir;
    QVERIFY(wsSessionDir.isValid());
    cfg.recordRecentSession(wsSessionDir.path());
    cfg.setUserGutterWidthPx(84);
    const QString customProfId = cfg.addLayoutProfile(
        QStringLiteral("HPC Layout"), QStringLiteral("V0lOU1RBVEU="),
        {QStringLiteral("Server Rack"), QStringLiteral("GDB / LLDB Console")});
    QVERIFY(!customProfId.isEmpty());
    QVERIFY(cfg.setActiveLayoutProfile(customProfId));

    QVERIFY(QFileInfo::exists(gridlock::core::ConfigManager::stateFilePath()));
    QVERIFY(gridlock::core::ConfigManager::stateFilePath().startsWith(gridlock::core::ConfigManager::stateDirectory()));
    const QString histPath = gridlock::core::ConfigManager::resolveGdbHistoryFilePath();
    QCOMPARE(histPath, gridlock::core::ConfigManager::stateDirectory() + QStringLiteral("/gdb_history"));
    QVERIFY2(!QFileInfo::exists(histPath), "Clean-break gdb_history path must not auto-copy legacy config-dir gdb_history");

    cfg.loadConfig();
    QCOMPARE(cfg.userGutterWidthPx(), 84);
    QCOMPARE(cfg.activeLayoutProfileId(), customProfId);
    QVERIFY(cfg.recentSessions().contains(QFileInfo(wsSessionDir.path()).canonicalFilePath()));

    // 5. plugin_cache.json lives under cacheDirectory().
    QCOMPARE(gridlock::core::ConfigManager::pluginCachePath(),
             gridlock::core::ConfigManager::cacheDirectory() + QStringLiteral("/plugin_cache.json"));

    // 6. --config-dir override isolates config, state, and cache under the override root;
    //    XDG env vars are respected independently when override and test mode are off.
    QTemporaryDir cliOverrideDir, xdgRoot;
    QVERIFY(cliOverrideDir.isValid() && xdgRoot.isValid());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(cliOverrideDir.path());
    QCOMPARE(gridlock::core::ConfigManager::configDirectory(), QDir::cleanPath(cliOverrideDir.path()));
    QCOMPARE(gridlock::core::ConfigManager::stateDirectory(), QDir::cleanPath(cliOverrideDir.path() + QStringLiteral("/state")));
    QCOMPARE(gridlock::core::ConfigManager::cacheDirectory(), QDir::cleanPath(cliOverrideDir.path() + QStringLiteral("/cache")));
    gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());

    {
        const bool prevTestMode = QStandardPaths::isTestModeEnabled();
        const QByteArray prevXdgCfg = qgetenv("XDG_CONFIG_HOME");
        const QByteArray prevXdgState = qgetenv("XDG_STATE_HOME");
        const QByteArray prevXdgCache = qgetenv("XDG_CACHE_HOME");
        auto xdgRestore = qScopeGuard([&]() {
            QStandardPaths::setTestModeEnabled(prevTestMode);
            if (prevXdgCfg.isEmpty()) qunsetenv("XDG_CONFIG_HOME"); else qputenv("XDG_CONFIG_HOME", prevXdgCfg);
            if (prevXdgState.isEmpty()) qunsetenv("XDG_STATE_HOME"); else qputenv("XDG_STATE_HOME", prevXdgState);
            if (prevXdgCache.isEmpty()) qunsetenv("XDG_CACHE_HOME"); else qputenv("XDG_CACHE_HOME", prevXdgCache);
            qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
        });
        QStandardPaths::setTestModeEnabled(false);
        qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        qputenv("XDG_CONFIG_HOME", xdgRoot.filePath(QStringLiteral("cfg")).toUtf8());
        qputenv("XDG_STATE_HOME", xdgRoot.filePath(QStringLiteral("st")).toUtf8());
        qputenv("XDG_CACHE_HOME", xdgRoot.filePath(QStringLiteral("ca")).toUtf8());
        QCOMPARE(gridlock::core::ConfigManager::configDirectory(), QDir::cleanPath(xdgRoot.filePath(QStringLiteral("cfg/gridlock"))));
        QCOMPARE(gridlock::core::ConfigManager::stateDirectory(), QDir::cleanPath(xdgRoot.filePath(QStringLiteral("st/gridlock"))));
        QCOMPARE(gridlock::core::ConfigManager::cacheDirectory(), QDir::cleanPath(xdgRoot.filePath(QStringLiteral("ca/gridlock"))));
    }
}

void TestConfig::testTreeSitterConfigRoundTripPrecedenceAndPreservation() {
    using gridlock::core::ConfigManager;
    using gridlock::core::TreeSitterConfig;
    using gridlock::core::TreeSitterHighlightMode;
    using gridlock::core::TreeSitterLanguageConfig;

    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restore = qScopeGuard([hadPrevCfg, prevCfg]() {
        if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg); else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        ConfigManager::instance().loadConfig();
    });

    auto& cfg = ConfigManager::instance();
    cfg.loadConfig();

    // 1. Defaults & built-in language list.
    const TreeSitterConfig def = cfg.treeSitterConfig();
    QVERIFY(def.enabled);
    QVERIFY(def.highlight);
    QVERIFY(def.injections);
    QVERIFY(def.folds);
    QVERIFY(!def.indents);
    QCOMPARE(def.maxFileSizeKb, 1024);
    QCOMPARE(def.onMissingGrammar, QStringLiteral("fallback"));
    QVERIFY(def.preferLspSemantic);
    QVERIFY(def.grammarDirs.isEmpty());
    QVERIFY(def.languageOverrides.isEmpty());
    QVERIFY(TreeSitterConfig::builtInLanguage(QStringLiteral("odin")).has_value());
    QVERIFY(TreeSitterConfig::builtInLanguage(QStringLiteral("zig")).has_value());
    QVERIFY(TreeSitterConfig::builtInLanguage(QStringLiteral("rust")).has_value());
    QVERIFY(TreeSitterConfig::builtInLanguage(QStringLiteral("cpp")).has_value());
    QVERIFY(TreeSitterConfig::builtInLanguage(QStringLiteral("fortran")).has_value());

    // 2. Round-trip with sparse overrides for odin, zig, rust, cpp, fortran, and custom wgsl,
    //    plus an unmodified built-in (lua) that must be pruned from TOML.
    TreeSitterConfig custom;
    custom.enabled = true;
    custom.highlight = true;
    custom.injections = true;
    custom.folds = true;
    custom.indents = true;
    custom.maxFileSizeKb = 512;
    custom.onMissingGrammar = QStringLiteral("plain");
    custom.preferLspSemantic = false;
    custom.grammarDirs = {QStringLiteral("/opt/ts/grammars"), QStringLiteral("/opt/ts/grammars")};

    TreeSitterLanguageConfig odin;
    odin.id = QStringLiteral("odin");
    odin.enabled = true;
    odin.highlight = false;
    odin.extensions = {QStringLiteral("ODIN"), QStringLiteral(".odin")};
    odin.grammarPath = QStringLiteral("/opt/ts/libtree-sitter-odin.so");
    odin.queryDir = QStringLiteral("/opt/ts/queries/odin");
    custom.languageOverrides.insert(QStringLiteral("odin"), odin);

    TreeSitterLanguageConfig zig;
    zig.id = QStringLiteral("zig");
    zig.enabled = false;
    zig.highlight = true;
    zig.folds = false;
    zig.extensions = {QStringLiteral("ZIG"), QStringLiteral(".zon"), QStringLiteral("zig")};
    custom.languageOverrides.insert(QStringLiteral("zig"), zig);

    TreeSitterLanguageConfig rust;
    rust.id = QStringLiteral("rust");
    rust.enabled = true;
    rust.highlight = true;
    rust.indents = false;
    rust.extensions = {QStringLiteral("rs")};
    custom.languageOverrides.insert(QStringLiteral("rust"), rust);

    TreeSitterLanguageConfig cpp = *TreeSitterConfig::builtInLanguage(QStringLiteral("cpp"));
    cpp.injections = false;
    custom.languageOverrides.insert(QStringLiteral("cpp"), cpp);

    TreeSitterLanguageConfig fortran = *TreeSitterConfig::builtInLanguage(QStringLiteral("fortran"));
    fortran.highlight = false;
    custom.languageOverrides.insert(QStringLiteral("fortran"), fortran);

    // Unmodified built-in must be omitted from config.toml.
    custom.languageOverrides.insert(QStringLiteral("lua"), *TreeSitterConfig::builtInLanguage(QStringLiteral("lua")));

    // Unknown custom language ID must round-trip cleanly.
    TreeSitterLanguageConfig wgsl;
    wgsl.id = QStringLiteral("wgsl");
    wgsl.enabled = true;
    wgsl.highlight = true;
    wgsl.extensions = {QStringLiteral("WGSL")};
    wgsl.grammarPath = QStringLiteral("/opt/ts/libtree-sitter-wgsl.so");
    custom.languageOverrides.insert(QStringLiteral("wgsl"), wgsl);

    int listenerHits = 0;
    TreeSitterConfig notifiedCfg;
    QObject listenerCtx;
    cfg.registerTreeSitterConfigListener(&listenerCtx, [&](const TreeSitterConfig& c) {
        ++listenerHits;
        notifiedCfg = c;
    });

    cfg.saveTreeSitterConfig(custom);
    QCOMPARE(listenerHits, 1);
    QCOMPARE(notifiedCfg.preferLspSemantic, false);

    // Unrelated save must preserve [treesitter] verbatim (even when GRIDLOCK_HAS_TREESITTER == 0).
    cfg.setThemeName(QStringLiteral("nord_dark"));
    cfg.loadConfig();

    const TreeSitterConfig loaded = cfg.treeSitterConfig();
    QCOMPARE(loaded.enabled, true);
    QCOMPARE(loaded.indents, true);
    QCOMPARE(loaded.maxFileSizeKb, 512);
    QCOMPARE(loaded.onMissingGrammar, QStringLiteral("plain"));
    QCOMPARE(loaded.preferLspSemantic, false);
    QCOMPARE(loaded.grammarDirs, QStringList{QStringLiteral("/opt/ts/grammars")});
    QVERIFY(!loaded.languageOverrides.contains(QStringLiteral("lua")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("odin")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("zig")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("rust")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("cpp")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("fortran")));
    QVERIFY(loaded.languageOverrides.contains(QStringLiteral("wgsl")));

    const auto loadedOdin = loaded.effectiveLanguageConfig(QStringLiteral("odin"));
    QCOMPARE(loadedOdin.extensions, QStringList{QStringLiteral(".odin")});
    QCOMPARE(loadedOdin.grammarPath, QStringLiteral("/opt/ts/libtree-sitter-odin.so"));
    QCOMPARE(loadedOdin.queryDir, QStringLiteral("/opt/ts/queries/odin"));
    QVERIFY(!loadedOdin.injections.has_value());
    QVERIFY(!loadedOdin.folds.has_value());
    QVERIFY(!loadedOdin.indents.has_value());

    const auto loadedZig = loaded.effectiveLanguageConfig(QStringLiteral("zig"));
    QCOMPARE(loadedZig.extensions, (QStringList{QStringLiteral(".zig"), QStringLiteral(".zon")}));
    QCOMPARE(loadedZig.folds, std::optional<bool>(false));

    const auto loadedWgsl = loaded.effectiveLanguageConfig(QStringLiteral("wgsl"));
    QCOMPARE(loadedWgsl.extensions, QStringList{QStringLiteral(".wgsl")});
    QCOMPARE(loaded.languageIdForPath(QStringLiteral("/tmp/shader.WGSL")), QStringLiteral("wgsl"));

    // Verify TOML omitted unmodified lua and unset optional fields on odin.
    const auto parsed = toml::parse_file(cfg.configFilePath().toStdString());
    const auto* langsTbl = parsed["treesitter"]["languages"].as_table();
    QVERIFY(langsTbl != nullptr);
    QVERIFY(!langsTbl->contains("lua"));
    const auto* odinTbl = (*langsTbl)["odin"].as_table();
    QVERIFY(odinTbl != nullptr);
    QVERIFY(!odinTbl->contains("injections"));
    QVERIFY(!odinTbl->contains("folds"));
    QVERIFY(!odinTbl->contains("indents"));

    // 3. Effective precedence checks.
    // odin: enabled=true, highlight=false -> parsing & folds stay true, highlight false -> Plain.
    QVERIFY(loaded.effectiveParsingEnabled(QStringLiteral("odin")));
    QVERIFY(loaded.effectiveFoldsEnabled(QStringLiteral("odin")));
    QVERIFY(!loaded.effectiveHighlightEnabled(QStringLiteral("odin")));
    QCOMPARE(loaded.resolveHighlightMode(QStringLiteral("odin"), 128, true), TreeSitterHighlightMode::Plain);

    // zig: enabled=false -> parsing, folds, and highlight all false.
    QVERIFY(!loaded.effectiveParsingEnabled(QStringLiteral("zig")));
    QVERIFY(!loaded.effectiveFoldsEnabled(QStringLiteral("zig")));
    QVERIFY(!loaded.effectiveHighlightEnabled(QStringLiteral("zig")));

    // Global enabled=false overrides per-language enabled=true (rust).
    TreeSitterConfig disabledGlobal = loaded;
    disabledGlobal.enabled = false;
    QVERIFY(!disabledGlobal.effectiveParsingEnabled(QStringLiteral("rust")));
    QVERIFY(!disabledGlobal.effectiveHighlightEnabled(QStringLiteral("rust")));

    // Global highlight=false keeps parsing/folds enabled while disabling highlighting.
    TreeSitterConfig noHlGlobal;
    noHlGlobal.enabled = true;
    noHlGlobal.highlight = false;
    noHlGlobal.folds = true;
    QVERIFY(noHlGlobal.effectiveParsingEnabled(QStringLiteral("rust")));
    QVERIFY(noHlGlobal.effectiveFoldsEnabled(QStringLiteral("rust")));
    QVERIFY(!noHlGlobal.effectiveHighlightEnabled(QStringLiteral("rust")));
    QCOMPARE(noHlGlobal.resolveHighlightMode(QStringLiteral("rust"), 64, true), TreeSitterHighlightMode::Plain);

    // on_missing_grammar ('fallback' vs 'plain') and max_file_size_kb threshold.
    TreeSitterConfig threshCfg;
    threshCfg.maxFileSizeKb = 2;
    threshCfg.onMissingGrammar = QStringLiteral("fallback");
    QVERIFY(!threshCfg.exceedsMaxFileSize(2048));
    QVERIFY(threshCfg.exceedsMaxFileSize(2049));
    QCOMPARE(threshCfg.resolveHighlightMode(QStringLiteral("cpp"), 100, false),
             TreeSitterHighlightMode::LexicalFallback);
    QCOMPARE(threshCfg.resolveHighlightMode(QStringLiteral("cpp"), 2049, true),
             TreeSitterHighlightMode::LexicalFallback);
    threshCfg.onMissingGrammar = QStringLiteral("plain");
    QCOMPARE(threshCfg.resolveHighlightMode(QStringLiteral("cpp"), 100, false),
             TreeSitterHighlightMode::Plain);
    QCOMPARE(threshCfg.resolveHighlightMode(QStringLiteral("cpp"), 2049, true),
             TreeSitterHighlightMode::Plain);
    QCOMPARE(threshCfg.resolveHighlightMode(QStringLiteral("cpp"), 100, true),
             TreeSitterHighlightMode::TreeSitter);
}
