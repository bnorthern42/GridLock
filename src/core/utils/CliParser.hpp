/**
 * @file CliParser.hpp
 * @brief Command-line option parser and headless platform detector for GridLock.
 *
 * Wraps QCommandLineParser to provide strongly-typed queries for --test-mode,
 * --tutorial-mode, --verbose, --headless, and --snapshot <file>, as well as a
 * pre-QApplication static helper to determine whether the offscreen QPA plugin
 * should be enabled.
 */

#pragma once

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>
#include <QStringList>

class QCoreApplication;

namespace gridlock {
namespace core {
namespace utils {

/**
 * @struct CliOptions
 * @brief Parsed command-line target path, inferior arguments (`-- <args...>`), and mode flags.
 */
struct CliOptions {
    QString targetPath;       ///< Positional binary, source file, or workspace directory path.
    QStringList programArgs;  ///< Trailing inferior arguments captured after `--` or `--args`.
    bool tutorialMode = false;///< True when `--tutorial-mode` is set.
    bool uiShowcase = false;  ///< True when `--ui-showcase` is set.
    bool testMode = false;    ///< True when `--test-mode` is set.
    bool verbose = false;     ///< True when `--verbose` is set.
    bool headless = false;    ///< True when `--headless`, `--snapshot`, or `--verify-plugin` is set.
    QString snapshotPath;     ///< Output PNG path when `--snapshot <file>` is set.
    QString verifyPluginPath; ///< Plugin shared library path when `--verify-plugin <path>` is set.
    QString exportMiTracePath;///< Output file path when `--export-mi-trace <file>` is set.
    int ranks = 0;            ///< Validated MPI rank count when `--ranks` / `-np` is set (1..4096).
    qint64 attachPid = 0;     ///< Validated positive OS PID when `--attach <pid>` is set.
    QString remoteEndpoint;   ///< Validated `host:port` when `--remote <host:port>` is set.
    QString coreFilePath;     ///< Validated readable core dump path when `--core <file>` is set.
    QString sessionName;      ///< Validated named snapshot identifier when `--session <name>` is set.
    QString configDir;        ///< Isolated configuration directory path when `--config-dir <path>` is set.
    QString errorMessage;     ///< Validation error detail populated when `parse()` fails.
};

/**
 * @brief Parses command-line arguments and exposes runtime launch mode flags.
 */
class CliParser {
public:
    /** @brief Initializes all supported CLI flags and positional arguments. */
    CliParser();

    /**
     * @brief Parses a list of command-line arguments without exiting on error.
     * @param args Argument list starting with the executable name at index 0.
     * @return True if all options were parsed validly; false otherwise.
     */
    bool parse(const QStringList& args);

    /**
     * @brief Processes command-line arguments bound to a live QCoreApplication instance.
     * @param app Active QCoreApplication or QApplication instance.
     */
    void process(const QCoreApplication& app);

    /** @brief Returns the structured CLI options snapshot populated by parse()/process(). */
    const CliOptions& options() const { return m_options; }

    /** @brief Returns true if --tutorial-mode was passed on the command line. */
    bool isTutorialMode() const;

    /** @brief Returns true if --ui-showcase was passed on the command line. */
    bool isUiShowcase() const;

    /** @brief Returns true if --test-mode was passed on the command line. */
    bool isTestMode() const;

    /** @brief Returns true if --verbose was passed on the command line. */
    bool isVerbose() const;

    /** @brief Returns true if --headless or --snapshot was passed on the command line. */
    bool isHeadless() const;

    /** @brief Returns the target output file path supplied to --snapshot, or empty if unset. */
    QString snapshotFilePath() const;

    /** @brief Returns the plugin shared library path supplied to `--verify-plugin`, or empty if unset. */
    QString verifyPluginPath() const;

    /** @brief Returns the output file path supplied to `--export-mi-trace`, or empty if unset. */
    QString exportMiTracePath() const;

    /** @brief Returns the validated rank count from `--ranks` / `-np` (0 if unset). */
    int ranks() const { return m_options.ranks; }

    /** @brief Returns the validated PID from `--attach <pid>` (0 if unset). */
    qint64 attachPid() const { return m_options.attachPid; }

    /** @brief Returns the validated `host:port` from `--remote <host:port>`, or empty if unset. */
    QString remoteEndpoint() const { return m_options.remoteEndpoint; }

    /** @brief Returns the validated readable core dump path from `--core <file>`, or empty if unset. */
    QString coreFilePath() const { return m_options.coreFilePath; }

    /** @brief Returns the sanitized session snapshot name from `--session <name>`, or empty if unset. */
    QString sessionName() const { return m_options.sessionName; }

    /** @brief Returns the isolated configuration directory path from `--config-dir <path>`, or empty if unset. */
    QString configDir() const { return m_options.configDir; }

    /** @brief Returns the last validation error message from `parse()`. */
    QString errorMessage() const { return m_options.errorMessage; }

    /** @brief Validates a `host:port` remote endpoint string (`1 <= port <= 65535`). */
    static bool isValidRemoteEndpoint(const QString& endpoint);

    /** @brief Returns the positional binary, source file, or workspace directory path. */
    QString targetPath() const;

    /** @brief Returns the first positional source/binary file argument, or empty if none. */
    QString getTestFilePath() const;

    /** @brief Returns inferior command-line arguments supplied after `--` (or extra positionals). */
    QStringList programArgs() const { return m_options.programArgs; }

    /** @brief Formats `programArgs()` as a shell-quoted argument string for `ProjectSettings`. */
    QString programArgsString() const;

    /**
     * @brief Inspects raw main() argv strings prior to QApplication construction.
     * @param argc Argument count passed to main().
     * @param argv Argument vector passed to main().
     * @return True ONLY when --headless or --snapshot is explicitly present in argv before `--`.
     */
    static bool shouldUseOffscreenPlatform(int argc, char* argv[]);

    /** @brief Returns a mutable reference to the underlying QCommandLineParser. */
    QCommandLineParser& getParser();

private:
    bool syncAndValidateOptions(const QStringList& explicitProgramArgs, bool hadArgSeparator);

    QCommandLineParser m_parser;
    QCommandLineOption m_testModeOption;
    QCommandLineOption m_tutorialModeOption;
    QCommandLineOption m_uiShowcaseOption;
    QCommandLineOption m_verboseOption;
    QCommandLineOption m_headlessOption;
    QCommandLineOption m_snapshotOption;
    QCommandLineOption m_verifyPluginOption;
    QCommandLineOption m_exportMiTraceOption;
    QCommandLineOption m_ranksOption;
    QCommandLineOption m_attachOption;
    QCommandLineOption m_remoteOption;
    QCommandLineOption m_coreOption;
    QCommandLineOption m_sessionOption;
    QCommandLineOption m_configDirOption;
    CliOptions m_options;
};

} // namespace utils
} // namespace core
} // namespace gridlock
