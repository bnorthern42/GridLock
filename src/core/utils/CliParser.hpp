// Command-line option parser and pre-`QApplication` headless platform detector
// for GridLock.
//
// Wraps `QCommandLineParser` to validate target paths, inferior arguments
// (`-- <args...>`), MPI rank counts, remote endpoints, core dumps, plugin
// verification, and offscreen rendering flags before the GUI boots.

#pragma once

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>
#include <QStringList>

class QCoreApplication;

namespace gridlock {
namespace core {
namespace utils {

// Parsed command-line target path, inferior arguments, and launch mode flags.
struct CliOptions {
    // Positional binary, source file, or workspace directory path.
    QString targetPath;
    // Trailing inferior arguments captured after `--` or `--args`.
    QStringList programArgs;
    // True when `--tutorial-mode` is set.
    bool tutorialMode = false;
    // True when `--ui-showcase` is set.
    bool uiShowcase = false;
    // True when `--test-mode` is set.
    bool testMode = false;
    // True when `--verbose` is set.
    bool verbose = false;
    // True when `--headless`, `--snapshot`, or `--verify-plugin` is set.
    bool headless = false;
    // Output PNG path when `--snapshot <file>` is set.
    QString snapshotPath;
    // Plugin shared library path when `--verify-plugin <path>` is set.
    QString verifyPluginPath;
    // Output file path when `--export-mi-trace <file>` is set.
    QString exportMiTracePath;
    // Validated MPI rank count when `--ranks` / `-np` is set (`1..4096`).
    int ranks = 0;
    // Validated positive OS PID when `--attach <pid>` is set.
    qint64 attachPid = 0;
    // Validated `host:port` endpoint when `--remote <host:port>` is set.
    QString remoteEndpoint;
    // Validated readable core dump path when `--core <file>` is set.
    QString coreFilePath;
    // Validated named session snapshot identifier when `--session <name>` is
    // set.
    QString sessionName;
    // Isolated configuration directory path when `--config-dir <path>` is set.
    QString configDir;
    // Validation error detail populated when `CliParser::parse()` returns false.
    QString errorMessage;
};

// Parses and validates GridLock command-line arguments and exposes launch mode
// queries.
class CliParser {
public:
    // Initializes all supported CLI flags and positional argument definitions.
    CliParser();

    // Parses `args` (with executable name at index 0) without exiting the
    // process on error; returns true when all flags and constraints are valid.
    bool parse(const QStringList& args);

    // Processes arguments bound to a live `QCoreApplication`, exiting with
    // standard `--help`/`--version` handling when requested.
    void process(const QCoreApplication& app);

    // Returns the structured `CliOptions` snapshot populated by `parse()` or
    // `process()`.
    const CliOptions& options() const { return m_options; }

    // Returns true when `--tutorial-mode` was passed.
    bool isTutorialMode() const;
    // Returns true when `--ui-showcase` was passed.
    bool isUiShowcase() const;
    // Returns true when `--test-mode` was passed.
    bool isTestMode() const;
    // Returns true when `--verbose` was passed.
    bool isVerbose() const;
    // Returns true when `--headless`, `--snapshot`, or `--verify-plugin` was
    // passed.
    bool isHeadless() const;
    // Returns the `--snapshot` output PNG path, or empty if unset.
    QString snapshotFilePath() const;
    // Returns the `--verify-plugin` shared library path, or empty if unset.
    QString verifyPluginPath() const;
    // Returns the `--export-mi-trace` output file path, or empty if unset.
    QString exportMiTracePath() const;
    // Returns the validated MPI rank count (`0` if unset).
    int ranks() const { return m_options.ranks; }
    // Returns the validated target PID from `--attach` (`0` if unset).
    qint64 attachPid() const { return m_options.attachPid; }
    // Returns the validated `host:port` endpoint from `--remote`.
    QString remoteEndpoint() const { return m_options.remoteEndpoint; }
    // Returns the validated core dump path from `--core`.
    QString coreFilePath() const { return m_options.coreFilePath; }
    // Returns the sanitized session snapshot name from `--session`.
    QString sessionName() const { return m_options.sessionName; }
    // Returns the isolated configuration directory from `--config-dir`.
    QString configDir() const { return m_options.configDir; }
    // Returns the last validation error message recorded by `parse()`.
    QString errorMessage() const { return m_options.errorMessage; }

    // Validates a `host:port` remote endpoint string (`1 <= port <= 65535`).
    static bool isValidRemoteEndpoint(const QString& endpoint);

    // Returns the positional binary, source file, or workspace directory path.
    QString targetPath() const;

    // Returns inferior command-line arguments supplied after `--`.
    QStringList programArgs() const { return m_options.programArgs; }

    // Formats `programArgs()` as a shell-quoted string for `ProjectSettings`.
    QString programArgsString() const;

    // Inspects raw `main()` `argv` prior to `QApplication` construction; returns
    // true only when `--headless`, `--snapshot`, or `--verify-plugin` appears
    // before `--`.
    static bool shouldUseOffscreenPlatform(int argc, char* argv[]);

    // Returns a mutable reference to the underlying `QCommandLineParser`.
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
