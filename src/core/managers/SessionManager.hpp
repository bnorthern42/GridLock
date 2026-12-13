/**
 * @file SessionManager.hpp
 * @brief TOML-backed debugging session serializer and Most-Recently-Used (MRU) tracker.
 *
 * Persists and restores user debugging state (watched variables, active breakpoints,
 * and selected MPI ranks) to `.toml` session files while maintaining a bounded MRU
 * session history list.
 */

#pragma once

#include <sys/types.h>

#include <optional>
#include <vector>

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

namespace gridlock::core::managers {

/**
 * @brief Rich per-breakpoint metadata persisted inside named and workspace session snapshots.
 */
struct SessionBreakpoint {
    QString file;                  ///< Source file path (empty for address-only breakpoints).
    int line = 0;                  ///< 1-based source line number (0 for address-only breakpoints).
    QString address;               ///< Optional 0x-prefixed hex address.
    bool enabled = true;           ///< Enabled/disabled state.
    QString condition;             ///< Conditional expression (empty if unconditional).
    int ignoreCount = 0;           ///< Hit ignore count (>= 0).
    std::vector<int> rankFilter;   ///< Target MPI rank IDs (empty = all ranks).
    QString logMessage;            ///< Non-suspending logpoint template (empty = standard breakpoint).
};

/**
 * @brief Serializable snapshot of workspace watches, breakpoints, graph roots, env, and launch config.
 */
struct SessionState {
    /** @brief Watched variable expressions pinned in the DifferentialGrid. */
    std::vector<QString> watchedVariables;

    /** @brief Legacy source breakpoints formatted as `file:line` strings. */
    std::vector<QString> activeBreakpoints;

    /** @brief Rich breakpoint metadata entries (conditions, ignore counts, rank filters, logpoints). */
    std::vector<SessionBreakpoint> breakpoints;

    /** @brief Selected MPI rank indices active in the session. */
    std::vector<int> selectedRanks;

    /** @brief Pinned PointerGraph root expressions or addresses. */
    std::vector<QString> pinnedGraphRoots;

    /** @brief Target launch environment variables (KEY -> VALUE). */
    QHash<QString, QString> targetEnvironment;

    /** @brief Target launch working directory. */
    QString workingDirectory;

    /** @brief Target executable path. */
    QString targetBinary;

    /** @brief Configured MPI rank count (0 = unspecified). */
    int rankCount = 0;
};

/// @brief Singleton serializer for TOML debug sessions, named workspace snapshots, and MRU history.
///
/// @par Persistence & Security
/// Writes session files atomically, validates named snapshot identifiers against path
/// traversal (`isValidSnapshotName`), and degrades cleanly to `std::nullopt` when a
/// session file is missing or contains malformed TOML.
class SessionManager : public QObject {
    Q_OBJECT
public:
    /** @brief Constructs a SessionManager and loads persisted MRU entries from debugger.conf. */
    explicit SessionManager(QObject* parent = nullptr);
    ~SessionManager() override = default;

    /** @brief Returns the process-wide SessionManager singleton instance. */
    static SessionManager& instance() {
        static SessionManager instance;
        return instance;
    }

    /**
     * @brief Serializes the given SessionState to a TOML file at filePath.
     * @param filePath Destination filesystem path.
     * @param state Session state snapshot to write.
     * @return True if the TOML file was written cleanly; false on I/O or serialization error.
     */
    bool saveSession(const QString& filePath, const SessionState& state);

    /**
     * @brief Parses a TOML session file and reconstructs its SessionState.
     * @param filePath Source TOML file path.
     * @return Populated SessionState on success, or std::nullopt if missing/malformed.
     */
    std::optional<SessionState> loadSession(const QString& filePath);

    /** @brief Validates a named snapshot identifier (rejects path traversal, slashes, or empty names). */
    static bool isValidSnapshotName(const QString& name);

    /** @brief Resolves `<workspaceRoot>/.gridlock/sessions/<name>.toml`, or empty string if @p name is invalid. */
    static QString namedSnapshotPath(const QString& workspaceRoot, const QString& name);

    /** @brief Saves a rich named snapshot to `<workspaceRoot>/.gridlock/sessions/<name>.toml`. */
    bool saveNamedSnapshot(const QString& workspaceRoot, const QString& name, const SessionState& state);

    /** @brief Loads a rich named snapshot from `<workspaceRoot>/.gridlock/sessions/<name>.toml`. */
    std::optional<SessionState> loadNamedSnapshot(const QString& workspaceRoot, const QString& name);

    /** @brief Lists sorted named snapshot identifiers in `<workspaceRoot>/.gridlock/sessions/`. */
    QStringList listNamedSnapshots(const QString& workspaceRoot) const;

    /** @brief Deletes `<workspaceRoot>/.gridlock/sessions/<name>.toml` if valid and present. */
    bool deleteNamedSnapshot(const QString& workspaceRoot, const QString& name);

    /** @brief Returns persisted Most-Recently-Used workspace and session paths (up to 10). */
    QStringList recentSessions() const;

    /** @brief Records @p path at the front of persisted MRU entries and syncs debugger.conf. */
    void addRecentSession(const QString& path);

    /** @brief Clears all persisted recent session entries and syncs debugger.conf. */
    void clearRecentSessions();

    /** @brief Returns legacy or persisted MRU session paths for backward-compatible callers. */
    QStringList mruSessions() const;

    /**
     * @brief Promotes or inserts filePath at the front of the MRU session list.
     * @param filePath Session file path to record.
     */
    void addMruSession(const QString& filePath);

signals:
    /** @brief Emitted after a session file has been successfully loaded. */
    void sessionLoaded(QString workspaceRoot);

private:
    SessionManager(const SessionManager&) = delete;
    SessionManager& operator=(const SessionManager&) = delete;

    void loadRecentSessionsFromDisk();
    void saveRecentSessionsToDisk() const;
    static QString normalizeRecentPath(const QString& rawPath);

    QStringList m_recentSessions;
    QStringList m_mruSessions;
    static constexpr int MAX_RECENT_SESSIONS = 10;
    static constexpr int MAX_MRU = 5;
};

} // namespace gridlock::core::managers
