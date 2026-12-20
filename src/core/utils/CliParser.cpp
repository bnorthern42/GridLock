/**
 * @file CliParser.cpp
 * @brief Implementation of command-line flag registration and offscreen detection.
 *
 * Registers GridLock's CLI options (--test-mode, --tutorial-mode, --verbose,
 * --headless, --snapshot) on QCommandLineParser and provides a pre-QApplication
 * raw argv scanner so normal launches never enter offscreen mode unintentionally.
 */

#include "CliParser.hpp"

#include <cstdio>
#include <cstdlib>

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#include "../Version.hpp"
#include "../managers/SessionManager.hpp"
#include "../mpi/MpiLimits.hpp"

namespace gridlock {
namespace core {
namespace utils {

namespace {
bool hasBatchFlagBeforeSeparator(const QStringList& args) {
    for (int i = 1; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == QLatin1String("--")) break;
        if (a == QLatin1String("--batch")) return true;
        if (a == QLatin1String("--args")) return false;
    }
    return false;
}

void preprocessCliArgs(const QStringList& args, QStringList* outBefore,
                       QStringList* outAfter, bool* outHadSeparator,
                       QString* outBatchArgsRaw, bool* outHasBatchArgs) {
    outBefore->clear();
    outAfter->clear();
    *outHadSeparator = false;
    outBatchArgsRaw->clear();
    *outHasBatchArgs = false;
    if (args.isEmpty()) return;
    const bool batchMode = hasBatchFlagBeforeSeparator(args);
    outBefore->append(args.first());
    for (int i = 1; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == QLatin1String("--")) {
            *outAfter = args.mid(i + 1);
            *outHadSeparator = true;
            return;
        }
        if (a == QLatin1String("--args")) {
            if (batchMode) {
                if (i + 1 < args.size()) {
                    *outBatchArgsRaw = args[++i];
                    *outHasBatchArgs = true;
                    continue;
                }
                // Let QCommandLineParser report missing value for --args.
                outBefore->append(a);
                continue;
            }
            *outAfter = args.mid(i + 1);
            *outHadSeparator = true;
            return;
        }
        if (a.startsWith(QLatin1String("--args="))) {
            *outBatchArgsRaw = a.mid(7);
            *outHasBatchArgs = true;
            continue;
        }
        if (a == QLatin1String("-np")) {
            outBefore->append(QStringLiteral("--ranks"));
        } else if (a.startsWith(QLatin1String("-np="))) {
            outBefore->append(QStringLiteral("--ranks=") + a.mid(4));
        } else {
            outBefore->append(a);
        }
    }
}
}  // namespace

/**
 * @brief Constructs CliParser and registers all supported GridLock CLI flags.
 */
CliParser::CliParser()
    : m_testModeOption("test-mode", "Run interactive visual simulation tests")
    , m_tutorialModeOption("tutorial-mode", "Launch the GridLock interactive tutorial suite")
    , m_uiShowcaseOption("ui-showcase", "Open the UI Control Showcase inspection dialog")
    , m_verboseOption("verbose", "Enable verbose debug output")
    , m_headlessOption("headless", "Run using the offscreen platform without mapping a visible desktop window")
    , m_snapshotOption("snapshot", "Render the main window workspace and save a PNG snapshot to <file>, then exit.", "file")
    , m_verifyPluginOption("verify-plugin", "Verify a compiled C99 ABI plugin shared library in an isolated sandbox and exit.", "path")
    , m_exportMiTraceOption("export-mi-trace", "Export a sanitized GDB/MI session trace to <file> on exit.", "file")
    , m_ranksOption("ranks", "Number of MPI ranks to launch (1..4096; alias: -np).", "N")
    , m_attachOption("attach", "Attach to a running local process by positive PID.", "pid")
    , m_remoteOption("remote", "Connect to a remote gdbserver or QEMU stub at <host:port>.", "host:port")
    , m_coreOption("core", "Load a readable core dump file for post-mortem inspection.", "file")
    , m_sessionOption("session", "Load a named session snapshot from .gridlock/sessions/<name>.toml.", "name")
    , m_configDirOption("config-dir", "Use an isolated configuration directory instead of ~/.config/gridlock.", "path")
    , m_batchOption("batch", "Run non-interactive headless batch verification and emit a SARIF, JUnit XML, or JSON report.")
    , m_batchScriptOption("batch-script", "Execute a Lua automation script in headless batch mode.", "script.lua")
    , m_targetOption("target", "Target executable binary path for --batch verification.", "bin")
    , m_argsValueOption("args", "Target inferior command-line arguments string (when used with --batch).", "args")
    , m_timeoutOption("timeout", "Batch execution timeout in seconds (1..86400; default: 30).", "sec")
    , m_pipelineOption("pipeline", "EventPoint TOML preset file for --batch execution.", "eventpoints.toml")
    , m_checksOption("checks", "Comma-separated batch check list (deadlock,mpi,openmp,fp,leaks).", "list")
    , m_formatOption("format", "Batch report output format (sarif, junit, json; default: json).", "fmt")
    , m_outputOption("output", "Write batch report to <path> instead of stdout.", "path")
    , m_mcpStdioOption("mcp-stdio", "Run headless Model Context Protocol (MCP) JSON-RPC 2.0 server over stdin/stdout.")
    , m_mcpAllowWriteOption("mcp-allow-write", "Explicitly opt into mutating MCP tools (breakpoints, stepping, side-effecting evals).")
    , m_logLevelOption("log-level", "Override terminal logging threshold (off, warn, info, trace).", "level")
    , m_perfHudOption("perf-hud", "Display real-time frame-time and render-stats developer HUD overlay.")
    , m_capturePerfHudOption("capture-perf-hud", "Override screenshot/offscreen suppression to capture the developer Perf HUD.")
    , m_perfLogOption("perf-log", "Append frame-time CSV telemetry (timestamp_ms,frame_ms,paint_ms,backend) to <path>.", "path")
    , m_noInitLuaOption("no-init-lua", "Skip loading global <config_dir>/init.lua on startup (safe mode).")
{
    // Configure the CLI help banner with the current semantic version string.
    m_parser.setApplicationDescription(
        QString("GridLock MPI Debugger - v%1\nFeaturing the new Zero-Copy Multi-Rank "
                "Domain Heatmap!").arg(gridlock::core::Version::string()));
    m_parser.addHelpOption();
    m_parser.addVersionOption();

    // Register optional positional target binary/workspace/source argument and `-- <args...>` / `--args <args...>`.
    m_parser.addPositionalArgument("target", "Target binary, source file, or workspace directory", "[target] [--|--args <program_args...>]");

    // Register all boolean and value-taking CLI options.
    m_uiShowcaseOption.setFlags(QCommandLineOption::HiddenFromHelp);
    m_parser.addOption(m_testModeOption);
    m_parser.addOption(m_tutorialModeOption);
    m_parser.addOption(m_uiShowcaseOption);
    m_parser.addOption(m_verboseOption);
    m_parser.addOption(m_headlessOption);
    m_parser.addOption(m_snapshotOption);
    m_parser.addOption(m_verifyPluginOption);
    m_parser.addOption(m_exportMiTraceOption);
    m_parser.addOption(m_ranksOption);
    m_parser.addOption(m_attachOption);
    m_parser.addOption(m_remoteOption);
    m_parser.addOption(m_coreOption);
    m_parser.addOption(m_sessionOption);
    m_parser.addOption(m_configDirOption);
    m_parser.addOption(m_batchOption);
    m_parser.addOption(m_batchScriptOption);
    m_parser.addOption(m_targetOption);
    m_parser.addOption(m_argsValueOption);
    m_parser.addOption(m_timeoutOption);
    m_parser.addOption(m_pipelineOption);
    m_parser.addOption(m_checksOption);
    m_parser.addOption(m_formatOption);
    m_parser.addOption(m_outputOption);
    m_parser.addOption(m_mcpStdioOption);
    m_parser.addOption(m_mcpAllowWriteOption);
    m_parser.addOption(m_logLevelOption);
    m_parser.addOption(m_perfHudOption);
    m_parser.addOption(m_capturePerfHudOption);
    m_parser.addOption(m_perfLogOption);
    m_parser.addOption(m_noInitLuaOption);
}

bool CliParser::isValidRemoteEndpoint(const QString& endpoint) {
    const QString s = endpoint.trimmed();
    if (s.isEmpty() || s.contains(QLatin1Char(' ')) || s.contains(QLatin1Char('\t'))) return false;
    QString host;
    QString portStr;
    if (s.startsWith(QLatin1Char('['))) {
        const int closeBracket = s.indexOf(QLatin1Char(']'));
        if (closeBracket <= 1 || closeBracket + 2 >= s.size() || s[closeBracket + 1] != QLatin1Char(':')) return false;
        host = s.mid(1, closeBracket - 1).trimmed();
        portStr = s.mid(closeBracket + 2).trimmed();
    } else {
        const int colon = s.lastIndexOf(QLatin1Char(':'));
        if (colon <= 0 || colon + 1 >= s.size()) return false;
        host = s.left(colon).trimmed();
        portStr = s.mid(colon + 1).trimmed();
        if (host.contains(QLatin1Char(':'))) return false;
    }
    if (host.isEmpty()) return false;
    bool ok = false;
    const int port = portStr.toInt(&ok);
    return ok && port >= 1 && port <= 65535;
}

/** @brief Synchronizes and validates `m_options` after `m_parser.parse()` or `m_parser.process()`. */
bool CliParser::syncAndValidateOptions(const QStringList& explicitProgramArgs,
                                       bool hadArgSeparator,
                                       const QString& batchArgsRaw,
                                       bool hasBatchArgs) {
    m_options = CliOptions{};
    const QStringList posArgs = m_parser.positionalArguments();
    m_options.targetPath = posArgs.isEmpty() ? QString() : posArgs.first();
    QStringList parsedArgs;
    if (hasBatchArgs) {
        parsedArgs = batchArgsRaw.trimmed().isEmpty() ? QStringList{} : QProcess::splitCommand(batchArgsRaw);
    } else if (m_parser.isSet(m_argsValueOption)) {
        const QString v = m_parser.value(m_argsValueOption);
        parsedArgs = v.trimmed().isEmpty() ? QStringList{} : QProcess::splitCommand(v);
    }
    if (hadArgSeparator) {
        parsedArgs.append(explicitProgramArgs);
    } else if (!hasBatchArgs && !m_parser.isSet(m_argsValueOption) && posArgs.size() > 1) {
        parsedArgs = posArgs.mid(1);
    }
    m_options.programArgs = parsedArgs;
    m_options.tutorialMode = isTutorialMode();
    m_options.uiShowcase = isUiShowcase();
    m_options.testMode = isTestMode();
    m_options.verbose = isVerbose();
    m_options.batchMode = isBatchMode();
    m_options.mcpStdio = isMcpStdio();
    m_options.mcpAllowWrite = isMcpAllowWrite();
    m_options.headless = isHeadless();
    m_options.snapshotPath = snapshotFilePath();
    m_options.verifyPluginPath = verifyPluginPath();
    m_options.exportMiTracePath = exportMiTracePath();
    m_options.perfHud = isPerfHudEnabled();
    m_options.capturePerfHud = isCapturePerfHudEnabled();
    m_options.perfLogPath = perfLogPath();
    m_options.noInitLua = isNoInitLua();

    if (m_parser.isSet(m_batchScriptOption)) {
        const QString rawScript = m_parser.value(m_batchScriptOption).trimmed();
        if (rawScript.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --batch-script path (must not be empty).");
            return false;
        }
        m_options.batchScriptPath = QFileInfo(rawScript).absoluteFilePath();
    }
    if (m_parser.isSet(m_targetOption)) {
        const QString flagTarget = m_parser.value(m_targetOption).trimmed();
        if (flagTarget.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --target path (must not be empty).");
            return false;
        }
        if (!m_options.targetPath.isEmpty() && m_options.targetPath != flagTarget) {
            m_options.errorMessage = QStringLiteral("Conflicting target paths provided via positional argument and --target.");
            return false;
        }
        m_options.targetPath = flagTarget;
    }

    if (m_parser.isSet(m_ranksOption)) {
        bool ok = false;
        const int n = m_parser.value(m_ranksOption).trimmed().toInt(&ok);
        const bool singleHostCap = m_options.batchMode || m_options.mcpStdio;
        const int maxRanks = singleHostCap ? gridlock::core::mpi::kMaxMpiRanks : 4096;
        if (!ok || n < 1 || n > maxRanks) {
            m_options.errorMessage = singleHostCap
                ? QStringLiteral("Invalid --ranks / -np value for headless mode (expected integer 1..256).")
                : QStringLiteral("Invalid --ranks / -np value (expected integer 1..4096).");
            return false;
        }
        m_options.ranks = n;
    } else if (m_options.batchMode || m_options.mcpStdio) {
        m_options.ranks = 1;
    }
    if (m_parser.isSet(m_attachOption)) {
        bool ok = false;
        const qint64 pid = m_parser.value(m_attachOption).trimmed().toLongLong(&ok);
        if (!ok || pid <= 0) {
            m_options.errorMessage = QStringLiteral("Invalid --attach PID (expected positive integer > 0).");
            return false;
        }
        m_options.attachPid = pid;
    }
    if (m_parser.isSet(m_remoteOption)) {
        const QString ep = m_parser.value(m_remoteOption).trimmed();
        if (!isValidRemoteEndpoint(ep)) {
            m_options.errorMessage = QStringLiteral("Invalid --remote endpoint (expected <host:port> with port 1..65535).");
            return false;
        }
        m_options.remoteEndpoint = ep;
    }
    if (m_parser.isSet(m_coreOption)) {
        const QString corePath = m_parser.value(m_coreOption).trimmed();
        const QFileInfo fi(corePath);
        if (corePath.isEmpty() || !fi.exists() || !fi.isFile() || !fi.isReadable()) {
            m_options.errorMessage = QStringLiteral("Invalid --core path (file does not exist or is not readable).");
            return false;
        }
        m_options.coreFilePath = fi.absoluteFilePath();
    }
    if (m_parser.isSet(m_sessionOption)) {
        const QString name = m_parser.value(m_sessionOption).trimmed();
        if (!gridlock::core::managers::SessionManager::isValidSnapshotName(name)) {
            m_options.errorMessage = QStringLiteral("Invalid --session name (disallowed characters or path traversal).");
            return false;
        }
        m_options.sessionName = name;
    }
    if (m_parser.isSet(m_configDirOption)) {
        const QString rawCfg = m_parser.value(m_configDirOption).trimmed();
        if (rawCfg.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --config-dir path (must not be empty).");
            return false;
        }
        m_options.configDir = QFileInfo(rawCfg).absoluteFilePath();
    }
    if (m_parser.isSet(m_timeoutOption)) {
        bool ok = false;
        const int sec = m_parser.value(m_timeoutOption).trimmed().toInt(&ok);
        if (!ok || sec < 1 || sec > 86400) {
            m_options.errorMessage = QStringLiteral("Invalid --timeout value (expected integer seconds 1..86400).");
            return false;
        }
        m_options.timeoutSeconds = sec;
    }
    if (m_parser.isSet(m_pipelineOption)) {
        const QString rawPipe = m_parser.value(m_pipelineOption).trimmed();
        if (rawPipe.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --pipeline path (must not be empty).");
            return false;
        }
        m_options.pipelinePath = QFileInfo(rawPipe).absoluteFilePath();
    }
    static const QStringList kDefaultChecks = {
        QStringLiteral("deadlock"), QStringLiteral("mpi"),
        QStringLiteral("openmp"), QStringLiteral("fp"), QStringLiteral("leaks")};
    if (m_parser.isSet(m_checksOption)) {
        const QString rawChecks = m_parser.value(m_checksOption).trimmed();
        if (rawChecks.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --checks list (must not be empty).");
            return false;
        }
        QStringList parsedChecks;
        for (const QString& part : rawChecks.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString tok = part.trimmed().toLower();
            if (tok == QLatin1String("all")) {
                for (const QString& dc : kDefaultChecks) {
                    if (!parsedChecks.contains(dc)) parsedChecks.append(dc);
                }
                continue;
            }
            if (!kDefaultChecks.contains(tok)) {
                m_options.errorMessage = QStringLiteral("Unknown --checks entry '%1' (expected deadlock,mpi,openmp,fp,leaks).").arg(tok);
                return false;
            }
            if (!parsedChecks.contains(tok)) parsedChecks.append(tok);
        }
        if (parsedChecks.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --checks list (no valid check specified).");
            return false;
        }
        m_options.checks = parsedChecks;
    } else if (m_options.batchMode) {
        m_options.checks = kDefaultChecks;
    }
    if (m_parser.isSet(m_formatOption)) {
        QString fmt = m_parser.value(m_formatOption).trimmed().toLower();
        if (fmt == QLatin1String("junit-xml")) fmt = QStringLiteral("junit");
        if (fmt != QLatin1String("sarif") && fmt != QLatin1String("junit") && fmt != QLatin1String("json")) {
            m_options.errorMessage = QStringLiteral("Invalid --format '%1' (expected sarif, junit, or json).").arg(fmt);
            return false;
        }
        m_options.reportFormat = fmt;
    }
    if (m_parser.isSet(m_outputOption)) {
        const QString rawOut = m_parser.value(m_outputOption).trimmed();
        if (rawOut.isEmpty()) {
            m_options.errorMessage = QStringLiteral("Invalid --output path (must not be empty).");
            return false;
        }
        m_options.outputPath = rawOut;
    }
    if (m_parser.isSet(m_logLevelOption)) {
        const QString lvl = m_parser.value(m_logLevelOption).trimmed().toLower();
        if (lvl != QLatin1String("off") && lvl != QLatin1String("warn") &&
            lvl != QLatin1String("info") && lvl != QLatin1String("trace")) {
            m_options.errorMessage = QStringLiteral("Invalid --log-level '%1' (expected off, warn, info, or trace).").arg(lvl);
            return false;
        }
        m_options.logLevel = lvl;
    }
    return true;
}

/**
 * @brief Parses @p args without exiting on error (used by unit test suites).
 */
bool CliParser::parse(const QStringList& args) {
    QStringList beforeSep, afterSep;
    bool hadSep = false;
    QString batchArgsRaw;
    bool hasBatchArgs = false;
    preprocessCliArgs(args, &beforeSep, &afterSep, &hadSep, &batchArgsRaw, &hasBatchArgs);
    if (!m_parser.parse(beforeSep)) {
        m_options = CliOptions{};
        m_options.errorMessage = m_parser.errorText();
        return false;
    }
    return syncAndValidateOptions(afterSep, hadSep, batchArgsRaw, hasBatchArgs);
}

/**
 * @brief Processes CLI arguments from @p app and handles `--help` / `--version`.
 */
void CliParser::process(const QCoreApplication& app) {
    QStringList beforeSep, afterSep;
    bool hadSep = false;
    QString batchArgsRaw;
    bool hasBatchArgs = false;
    preprocessCliArgs(app.arguments(), &beforeSep, &afterSep, &hadSep, &batchArgsRaw, &hasBatchArgs);
    m_parser.process(beforeSep);
    if (!syncAndValidateOptions(afterSep, hadSep, batchArgsRaw, hasBatchArgs)) {
        std::fprintf(stderr, "gridlock: %s\n", m_options.errorMessage.toUtf8().constData());
        std::exit(1);
    }
}

/** @brief Returns `true` if `--tutorial-mode` was passed. */
bool CliParser::isTutorialMode() const { return m_parser.isSet(m_tutorialModeOption); }

/** @brief Returns `true` if `--test-mode` was passed. */
bool CliParser::isTestMode() const { return m_parser.isSet(m_testModeOption); }

/** @brief Returns `true` if `--verbose` was passed. */
bool CliParser::isVerbose() const { return m_parser.isSet(m_verboseOption); }

/** @brief Returns `true` if `--headless`, `--snapshot`, or `--verify-plugin` was passed. */
bool CliParser::isUiShowcase() const { return m_parser.isSet(m_uiShowcaseOption); }

bool CliParser::isBatchMode() const { return m_parser.isSet(m_batchOption); }

bool CliParser::isMcpStdio() const { return m_parser.isSet(m_mcpStdioOption); }

bool CliParser::isMcpAllowWrite() const { return m_parser.isSet(m_mcpAllowWriteOption); }

bool CliParser::isHeadless() const {
    return m_parser.isSet(m_headlessOption) || m_parser.isSet(m_snapshotOption) ||
           m_parser.isSet(m_verifyPluginOption) || m_parser.isSet(m_batchOption) ||
           m_parser.isSet(m_batchScriptOption) || m_parser.isSet(m_mcpStdioOption);
}

/** @brief Returns the output PNG path passed to `--snapshot <file>`. */
QString CliParser::snapshotFilePath() const { return m_parser.value(m_snapshotOption); }

/** @brief Returns the plugin binary path passed to `--verify-plugin <path>`. */
QString CliParser::verifyPluginPath() const { return m_parser.value(m_verifyPluginOption); }

/** @brief Returns the output file path passed to `--export-mi-trace <file>`. */
QString CliParser::exportMiTracePath() const { return m_parser.value(m_exportMiTraceOption); }

/** @brief Returns `true` if `--perf-hud` was passed. */
bool CliParser::isPerfHudEnabled() const { return m_parser.isSet(m_perfHudOption); }

/** @brief Returns `true` if `--capture-perf-hud` was passed. */
bool CliParser::isCapturePerfHudEnabled() const { return m_parser.isSet(m_capturePerfHudOption); }

/** @brief Returns the optional CSV output path passed to `--perf-log <path>`. */
QString CliParser::perfLogPath() const { return m_parser.value(m_perfLogOption).trimmed(); }

/** @brief Returns `true` if `--no-init-lua` was passed. */
bool CliParser::isNoInitLua() const { return m_parser.isSet(m_noInitLuaOption); }

/**
 * @brief Inspects raw `argv` prior to `QApplication` creation for `--headless`, `--snapshot`, or `--verify-plugin`.
 */
bool CliParser::shouldUseOffscreenPlatform(int argc, char* argv[]) {
    if (!argv) return false;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QLatin1String("--") || arg == QLatin1String("--args")) break;
        if (arg == QLatin1String("--headless") || arg == QLatin1String("--batch") ||
            arg == QLatin1String("--batch-script") || arg.startsWith(QLatin1String("--batch-script=")) ||
            arg == QLatin1String("--mcp-stdio") || arg == QLatin1String("--snapshot") ||
            arg.startsWith(QLatin1String("--snapshot=")) || arg == QLatin1String("--verify-plugin") ||
            arg.startsWith(QLatin1String("--verify-plugin="))) {
            return true;
        }
    }
    return false;
}

/** @brief Returns the optional positional target binary/workspace/source path. */
QString CliParser::targetPath() const {
    if (!m_options.targetPath.isEmpty()) return m_options.targetPath;
    const QStringList posArgs = m_parser.positionalArguments();
    return posArgs.isEmpty() ? QString() : posArgs.first();
}

/** @brief Returns the optional positional target file path, or an empty string. */

/** @brief Formats `programArgs()` as a shell-safe argument string preserving spaces/quotes. */
QString CliParser::programArgsString() const {
    QStringList formatted;
    formatted.reserve(m_options.programArgs.size());
    for (const QString& tok : m_options.programArgs) {
        if (tok.isEmpty() || tok.contains(QLatin1Char(' ')) || tok.contains(QLatin1Char('\t')) || tok.contains(QLatin1Char('"'))) {
            QString esc = tok;
            esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
            formatted.append(QStringLiteral("\"%1\"").arg(esc));
        } else {
            formatted.append(tok);
        }
    }
    return formatted.join(QLatin1Char(' '));
}

/** @brief Returns a mutable reference to the underlying `QCommandLineParser`. */
QCommandLineParser& CliParser::getParser() { return m_parser; }

}  // namespace utils
}  // namespace core
}  // namespace gridlock
