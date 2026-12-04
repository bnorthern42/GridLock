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

#include "../Version.hpp"
#include "../managers/SessionManager.hpp"

namespace gridlock {
namespace core {
namespace utils {

namespace {
void preprocessCliArgs(const QStringList& args, QStringList* outBefore,
                       QStringList* outAfter, bool* outHadSeparator) {
    outBefore->clear();
    outAfter->clear();
    *outHadSeparator = false;
    if (args.isEmpty()) return;
    outBefore->append(args.first());
    for (int i = 1; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == QLatin1String("--") || a == QLatin1String("--args")) {
            *outAfter = args.mid(i + 1);
            *outHadSeparator = true;
            return;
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
bool CliParser::syncAndValidateOptions(const QStringList& explicitProgramArgs, bool hadArgSeparator) {
    m_options = CliOptions{};
    const QStringList posArgs = m_parser.positionalArguments();
    m_options.targetPath = posArgs.isEmpty() ? QString() : posArgs.first();
    m_options.programArgs = hadArgSeparator ? explicitProgramArgs
                                            : (posArgs.size() > 1 ? posArgs.mid(1) : QStringList{});
    m_options.tutorialMode = isTutorialMode();
    m_options.uiShowcase = isUiShowcase();
    m_options.testMode = isTestMode();
    m_options.verbose = isVerbose();
    m_options.headless = isHeadless();
    m_options.snapshotPath = snapshotFilePath();
    m_options.verifyPluginPath = verifyPluginPath();
    m_options.exportMiTracePath = exportMiTracePath();

    if (m_parser.isSet(m_ranksOption)) {
        bool ok = false;
        const int n = m_parser.value(m_ranksOption).trimmed().toInt(&ok);
        if (!ok || n < 1 || n > 4096) {
            m_options.errorMessage = QStringLiteral("Invalid --ranks / -np value (expected integer 1..4096).");
            return false;
        }
        m_options.ranks = n;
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
    return true;
}

/**
 * @brief Parses @p args without exiting on error (used by unit test suites).
 */
bool CliParser::parse(const QStringList& args) {
    QStringList beforeSep, afterSep;
    bool hadSep = false;
    preprocessCliArgs(args, &beforeSep, &afterSep, &hadSep);
    if (!m_parser.parse(beforeSep)) {
        m_options = CliOptions{};
        m_options.errorMessage = m_parser.errorText();
        return false;
    }
    return syncAndValidateOptions(afterSep, hadSep);
}

/**
 * @brief Processes CLI arguments from @p app and handles `--help` / `--version`.
 */
void CliParser::process(const QCoreApplication& app) {
    QStringList beforeSep, afterSep;
    bool hadSep = false;
    preprocessCliArgs(app.arguments(), &beforeSep, &afterSep, &hadSep);
    m_parser.process(beforeSep);
    if (!syncAndValidateOptions(afterSep, hadSep)) {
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

bool CliParser::isHeadless() const {
    return m_parser.isSet(m_headlessOption) || m_parser.isSet(m_snapshotOption) ||
           m_parser.isSet(m_verifyPluginOption);
}

/** @brief Returns the output PNG path passed to `--snapshot <file>`. */
QString CliParser::snapshotFilePath() const { return m_parser.value(m_snapshotOption); }

/** @brief Returns the plugin binary path passed to `--verify-plugin <path>`. */
QString CliParser::verifyPluginPath() const { return m_parser.value(m_verifyPluginOption); }

/** @brief Returns the output file path passed to `--export-mi-trace <file>`. */
QString CliParser::exportMiTracePath() const { return m_parser.value(m_exportMiTraceOption); }

/**
 * @brief Inspects raw `argv` prior to `QApplication` creation for `--headless`, `--snapshot`, or `--verify-plugin`.
 */
bool CliParser::shouldUseOffscreenPlatform(int argc, char* argv[]) {
    if (!argv) return false;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QLatin1String("--") || arg == QLatin1String("--args")) break;
        if (arg == QLatin1String("--headless") || arg == QLatin1String("--snapshot") ||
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
QString CliParser::getTestFilePath() const { return targetPath(); }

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
