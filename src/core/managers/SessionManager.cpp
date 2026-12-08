/**
 * @file SessionManager.cpp
 * @brief Implementation of TOML session serialization, deserialization, and MRU history.
 *
 * Uses `toml++` to encode and decode the `[workspace]` table containing
 * `watched_variables`, `active_breakpoints`, and `selected_ranks`.
 */

#include "SessionManager.hpp"
#include "ConfigManager.hpp"

#include <algorithm>
#include <sstream>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <toml++/toml.hpp>

namespace gridlock::core::managers {

/**
 * @brief Constructs SessionManager and loads persisted recent sessions from debugger.conf.
 */
SessionManager::SessionManager(QObject* parent) : QObject(parent) {
    loadRecentSessionsFromDisk();
}

/**
 * @brief Writes the `[workspace]` TOML table containing watches, breakpoints, and ranks to disk.
 */
bool SessionManager::saveSession(const QString& filePath, const SessionState& state) {
    try {
        // Parse any existing TOML document first so [breakpoints], [appearance], [debugger], [ui], and user sections survive.
        toml::table tbl;
        const QFileInfo targetInfo(filePath);
        if (targetInfo.exists() && targetInfo.size() > 0) {
            try {
                tbl = toml::parse_file(filePath.toStdString());
            } catch (const toml::parse_error& err) {
                qWarning() << "Existing workspace TOML was malformed; backing up before rewrite:" << err.what();
                const QString bakPath = filePath + QStringLiteral(".bak");
                QFile::remove(bakPath);
                QFile::copy(filePath, bakPath);
                tbl = toml::table();
            }
        }

        // Populate session arrays from the snapshot.
        toml::array watches;
        for (const auto& w : state.watchedVariables) watches.push_back(w.toStdString());

        toml::array breakpoints;
        for (const auto& b : state.activeBreakpoints) breakpoints.push_back(b.toStdString());

        toml::array ranks;
        for (int r : state.selectedRanks) ranks.push_back(r);

        // Merge session keys into the [workspace] table without erasing sibling keys or top-level sections.
        if (!tbl.contains("workspace") || !tbl["workspace"].is_table()) {
            tbl.insert_or_assign("workspace", toml::table{});
        }
        auto* wsTbl = tbl["workspace"].as_table();
        wsTbl->insert_or_assign("watched_variables", std::move(watches));
        wsTbl->insert_or_assign("active_breakpoints", std::move(breakpoints));
        wsTbl->insert_or_assign("selected_ranks", std::move(ranks));

        toml::array pinnedRoots;
        for (const auto& root : state.pinnedGraphRoots) pinnedRoots.push_back(root.toStdString());
        wsTbl->insert_or_assign("pinned_graph_roots", std::move(pinnedRoots));
        if (!state.workingDirectory.isEmpty()) {
            wsTbl->insert_or_assign("working_directory", state.workingDirectory.toStdString());
        } else {
            wsTbl->erase("working_directory");
        }
        if (!state.targetBinary.isEmpty()) {
            wsTbl->insert_or_assign("target_binary", state.targetBinary.toStdString());
        } else {
            wsTbl->erase("target_binary");
        }
        if (state.rankCount > 0) {
            wsTbl->insert_or_assign("rank_count", std::clamp(state.rankCount, 1, 4096));
        } else {
            wsTbl->erase("rank_count");
        }

        if (!state.breakpoints.empty()) {
            toml::array richBps;
            for (const auto& bp : state.breakpoints) {
                toml::table b;
                if (!bp.file.isEmpty()) b.insert_or_assign("file", bp.file.toStdString());
                if (bp.line > 0) b.insert_or_assign("line", bp.line);
                if (!bp.address.isEmpty()) b.insert_or_assign("address", bp.address.toStdString());
                b.insert_or_assign("enabled", bp.enabled);
                if (!bp.condition.isEmpty()) b.insert_or_assign("condition", bp.condition.toStdString());
                if (bp.ignoreCount > 0) b.insert_or_assign("ignore_count", bp.ignoreCount);
                if (!bp.rankFilter.empty()) {
                    toml::array rf;
                    for (int r : bp.rankFilter) rf.push_back(r);
                    b.insert_or_assign("rank_filter", std::move(rf));
                }
                if (!bp.logMessage.isEmpty()) b.insert_or_assign("log_message", bp.logMessage.toStdString());
                richBps.push_back(std::move(b));
            }
            tbl.insert_or_assign("session_breakpoints", std::move(richBps));
        } else {
            tbl.erase("session_breakpoints");
        }

        if (!state.targetEnvironment.isEmpty()) {
            toml::table envTbl;
            for (auto it = state.targetEnvironment.constBegin(); it != state.targetEnvironment.constEnd(); ++it) {
                if (!it.key().trimmed().isEmpty()) {
                    envTbl.insert_or_assign(it.key().toStdString(), it.value().toStdString());
                }
            }
            tbl.insert_or_assign("environment", std::move(envTbl));
        } else {
            tbl.erase("environment");
        }

        std::ostringstream oss;
        oss << tbl << "\n";
        const QByteArray payload = QByteArray::fromStdString(oss.str());

        if (!targetInfo.dir().exists()) {
            targetInfo.dir().mkpath(QStringLiteral("."));
        }

        // Atomic write via temp file + rename so quota exhaustion or crashes never truncate workspace.toml.
        QSaveFile saveFile(filePath);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            qWarning() << "Failed to open session file for atomic write:" << filePath << saveFile.errorString();
            return false;
        }
        if (saveFile.write(payload) != payload.size() || !saveFile.commit()) {
            qWarning() << "Failed to commit session file:" << filePath << saveFile.errorString();
            return false;
        }

        // Record saved session/workspace in persisted MRU history immediately.
        addRecentSession(filePath);
        return true;
    } catch (const std::exception& e) {
        qWarning() << "Exception while saving session:" << e.what();
        return false;
    }
}

/**
 * @brief Parses a TOML session file, updates the MRU list, and emits sessionLoaded().
 */
std::optional<SessionState> SessionManager::loadSession(const QString& filePath) {
    try {
        // Parse the TOML file from disk and verify the `[workspace]` table exists.
        auto tbl = toml::parse_file(filePath.toStdString());
        auto* workspace = tbl["workspace"].as_table();
        if (!workspace) {
            qWarning() << "No [workspace] table found in session file.";
            return std::nullopt;
        }

        SessionState state;

        // Extract watched_variables string entries.
        if (auto* watches = workspace->get_as<toml::array>("watched_variables")) {
            for (const auto& elem : *watches) {
                if (auto str = elem.value<std::string>()) {
                    state.watchedVariables.push_back(QString::fromStdString(*str));
                }
            }
        }

        // Extract active_breakpoints string entries.
        if (auto* breakpoints = workspace->get_as<toml::array>("active_breakpoints")) {
            for (const auto& elem : *breakpoints) {
                if (auto str = elem.value<std::string>()) {
                    state.activeBreakpoints.push_back(QString::fromStdString(*str));
                }
            }
        }

        // Extract selected_ranks integer entries.
        if (auto* ranks = workspace->get_as<toml::array>("selected_ranks")) {
            for (const auto& elem : *ranks) {
                if (auto val = elem.value<int>()) {
                    state.selectedRanks.push_back(*val);
                }
            }
        }

        // Extract pinned pointer-graph roots and target launch metadata.
        if (auto* roots = workspace->get_as<toml::array>("pinned_graph_roots")) {
            for (const auto& elem : *roots) {
                if (auto str = elem.value<std::string>()) {
                    state.pinnedGraphRoots.push_back(QString::fromStdString(*str));
                }
            }
        }
        if (auto wd = workspace->get("working_directory"); wd && wd->is_string()) {
            state.workingDirectory = QString::fromStdString(wd->as_string()->get());
        }
        if (auto tb = workspace->get("target_binary"); tb && tb->is_string()) {
            state.targetBinary = QString::fromStdString(tb->as_string()->get());
        }
        if (auto rc = workspace->get("rank_count"); rc && rc->is_integer()) {
            const int rawRc = static_cast<int>(rc->as_integer()->get());
            if (rawRc >= 1 && rawRc <= 4096) state.rankCount = rawRc;
        }

        // Extract rich [[session_breakpoints]] metadata entries (with legacy [[breakpoints]] array fallback).
        const toml::array* richBps = tbl["session_breakpoints"].as_array();
        if (!richBps) richBps = tbl["breakpoints"].as_array();
        if (richBps) {
            for (const auto& node : *richBps) {
                if (const auto* b = node.as_table()) {
                    SessionBreakpoint bp;
                    if (auto v = b->get("file"); v && v->is_string()) bp.file = QString::fromStdString(v->as_string()->get());
                    if (auto v = b->get("line"); v && v->is_integer()) bp.line = static_cast<int>(v->as_integer()->get());
                    if (auto v = b->get("address"); v && v->is_string()) bp.address = QString::fromStdString(v->as_string()->get());
                    if (auto v = b->get("enabled"); v && v->is_boolean()) bp.enabled = v->as_boolean()->get();
                    if (auto v = b->get("condition"); v && v->is_string()) bp.condition = QString::fromStdString(v->as_string()->get());
                    if (auto v = b->get("ignore_count"); v && v->is_integer()) bp.ignoreCount = (std::max)(0, static_cast<int>(v->as_integer()->get()));
                    if (auto* rf = b->get_as<toml::array>("rank_filter")) {
                        for (const auto& rElem : *rf) {
                            if (auto rv = rElem.value<int>(); rv && *rv >= 0) bp.rankFilter.push_back(*rv);
                        }
                    }
                    if (auto v = b->get("log_message"); v && v->is_string()) bp.logMessage = QString::fromStdString(v->as_string()->get());
                    if (!bp.file.isEmpty() || !bp.address.isEmpty()) state.breakpoints.push_back(std::move(bp));
                }
            }
        }

        // Extract [environment] target launch variables.
        if (const auto* envTbl = tbl["environment"].as_table()) {
            for (const auto& [k, v] : *envTbl) {
                if (v.is_string()) {
                    state.targetEnvironment.insert(QString::fromUtf8(k.str().data(), static_cast<int>(k.str().size())),
                                                   QString::fromStdString(v.as_string()->get()));
                }
            }
        }

        // Resolve the enclosing workspace root directory (stepping out of `.gridlock/sessions/` or `.gridlock/`).
        const QFileInfo sessionInfo(filePath);
        QDir wsDir = sessionInfo.isDir() ? QDir(sessionInfo.absoluteFilePath()) : sessionInfo.dir();
        if (wsDir.dirName() == QStringLiteral("sessions")) {
            wsDir.cdUp();
        }
        if (wsDir.dirName() == QStringLiteral(".gridlock")) {
            wsDir.cdUp();
        }
        const QFileInfo wsInfo(wsDir.absolutePath());
        const QString workspaceRoot =
            !wsInfo.canonicalFilePath().isEmpty() ? wsInfo.canonicalFilePath() : wsInfo.absoluteFilePath();

        // Record the loaded file at the front of the MRU list and notify listeners with workspaceRoot.
        addRecentSession(filePath);
        emit sessionLoaded(workspaceRoot);
        return state;
    } catch (const std::exception& e) {
        qWarning() << "Exception while loading session:" << e.what();
        return std::nullopt;
    }
}

bool SessionManager::isValidSnapshotName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > 64 || trimmed == QLatin1String(".") || trimmed == QLatin1String("..")) {
        return false;
    }
    if (trimmed.contains(QStringLiteral("..")) || trimmed.contains(QLatin1Char('/')) ||
        trimmed.contains(QLatin1Char('\\')) || trimmed.contains(QChar('\0'))) {
        return false;
    }
    static const QRegularExpression kValidRe(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    return kValidRe.match(trimmed).hasMatch();
}

QString SessionManager::namedSnapshotPath(const QString& workspaceRoot, const QString& name) {
    if (workspaceRoot.trimmed().isEmpty() || !isValidSnapshotName(name)) {
        return {};
    }
    const QDir sessionsDir(QDir(workspaceRoot).filePath(QStringLiteral(".gridlock/sessions")));
    return sessionsDir.filePath(name.trimmed() + QStringLiteral(".toml"));
}

bool SessionManager::saveNamedSnapshot(const QString& workspaceRoot, const QString& name, const SessionState& state) {
    const QString path = namedSnapshotPath(workspaceRoot, name);
    if (path.isEmpty()) return false;
    return saveSession(path, state);
}

std::optional<SessionState> SessionManager::loadNamedSnapshot(const QString& workspaceRoot, const QString& name) {
    const QString path = namedSnapshotPath(workspaceRoot, name);
    if (path.isEmpty() || !QFileInfo::exists(path)) return std::nullopt;
    return loadSession(path);
}

QStringList SessionManager::listNamedSnapshots(const QString& workspaceRoot) const {
    if (workspaceRoot.trimmed().isEmpty()) return {};
    const QDir sessionsDir(QDir(workspaceRoot).filePath(QStringLiteral(".gridlock/sessions")));
    if (!sessionsDir.exists()) return {};
    QStringList names;
    const QFileInfoList entries = sessionsDir.entryInfoList(
        {QStringLiteral("*.toml")}, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& fi : entries) {
        const QString base = fi.completeBaseName();
        if (isValidSnapshotName(base)) names.append(base);
    }
    return names;
}

bool SessionManager::deleteNamedSnapshot(const QString& workspaceRoot, const QString& name) {
    const QString path = namedSnapshotPath(workspaceRoot, name);
    if (path.isEmpty() || !QFileInfo::exists(path)) return false;
    return QFile::remove(path);
}

/**
 * @brief Canonicalizes @p rawPath, collapsing `.gridlock/workspace.toml` to its workspace root.
 */
QString SessionManager::normalizeRecentPath(const QString& rawPath) {
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        return {};
    }
    const QFileInfo fi(trimmed);
    // Map `<ws>/.gridlock/workspace.toml` to `<ws>` so workspace switches and saves never duplicate.
    if (fi.isFile() && fi.fileName() == QStringLiteral("workspace.toml") &&
        fi.dir().dirName() == QStringLiteral(".gridlock")) {
        QDir wsDir = fi.dir();
        if (wsDir.cdUp()) {
            const QFileInfo wsInfo(wsDir.absolutePath());
            return !wsInfo.canonicalFilePath().isEmpty()
                       ? wsInfo.canonicalFilePath()
                       : QDir::cleanPath(wsInfo.absoluteFilePath());
        }
    }
    return !fi.canonicalFilePath().isEmpty() ? fi.canonicalFilePath() : QDir::cleanPath(fi.absoluteFilePath());
}

/**
 * @brief Loads recent sessions from `QSettings("gridlock", "debugger")`, merging legacy stores and TOMLs.
 */
void SessionManager::loadRecentSessionsFromDisk() {
    m_recentSessions.clear();
    auto ingestList = [this](const QStringList& rawEntries) {
        for (const QString& raw : rawEntries) {
            const QString norm = normalizeRecentPath(raw);
            if (!norm.isEmpty() && !m_recentSessions.contains(norm) &&
                m_recentSessions.size() < MAX_RECENT_SESSIONS) {
                m_recentSessions.append(norm);
            }
        }
    };

    // 1. Primary store: debugger.conf inside ConfigManager::configDirectory().
    QSettings primary(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QStringList primaryRaw = primary.value(QStringLiteral("recentSessions")).toStringList();
    ingestList(primaryRaw);
    ingestList(primary.value(QStringLiteral("Session/recentSessions")).toStringList());

    // 2. Legacy default QSettings() store when application/organization metadata is configured.
    const QString org = QCoreApplication::organizationName();
    const QString app = QCoreApplication::applicationName();
    if ((!org.isEmpty() || !app.isEmpty()) && !(org == QStringLiteral("gridlock") && app == QStringLiteral("debugger"))) {
        QSettings legacy;
        ingestList(legacy.value(QStringLiteral("recentSessions")).toStringList());
    }

    // 3. Legacy *.toml session files or config.toml `recent_sessions` arrays.
    const QDir cfgDir(ConfigManager::configDirectory());
    if (cfgDir.exists()) {
        for (const QFileInfo& tf : cfgDir.entryInfoList(QStringList{QStringLiteral("*.toml")}, QDir::Files)) {
            try {
                auto tbl = toml::parse_file(tf.absoluteFilePath().toStdString());
                if (auto* arr = tbl["recent_sessions"].as_array()) {
                    QStringList legacyTomlEntries;
                    for (const auto& elem : *arr) {
                        if (auto str = elem.value<std::string>()) legacyTomlEntries.append(QString::fromStdString(*str));
                    }
                    ingestList(legacyTomlEntries);
                }
                if (tf.fileName() != QStringLiteral("config.toml") &&
                    tf.fileName() != QStringLiteral("settings.toml") && tbl["workspace"].as_table()) {
                    ingestList(QStringList{tf.absoluteFilePath()});
                }
            } catch (...) {
                // Skip unreadable or non-session TOML files safely.
            }
        }
    }

    // Persist normalized/pruned list back to debugger.conf when pruning or legacy migration occurred.
    if (m_recentSessions != primaryRaw && !m_recentSessions.isEmpty()) {
        saveRecentSessionsToDisk();
    }
}

/**
 * @brief Writes current MRU list to `QSettings("gridlock", "debugger")` and flushes immediately.
 */
void SessionManager::saveRecentSessionsToDisk() const {
    QSettings settings(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("recentSessions"), m_recentSessions);
    settings.sync();
}

/**
 * @brief Returns live persisted MRU workspace/session paths (pruning deleted entries).
 */
QStringList SessionManager::recentSessions() const {
    QStringList live;
    for (const QString& p : m_recentSessions) {
        if (QFileInfo::exists(p)) {
            live.append(p);
        }
    }
    return live;
}

/**
 * @brief Inserts @p path at index 0 of persisted MRU entries, caps at 10, and syncs debugger.conf.
 */
void SessionManager::addRecentSession(const QString& path) {
    const QString norm = normalizeRecentPath(path);
    if (norm.isEmpty()) {
        return;
    }
    // Prune deleted paths and deduplicate before prepending the active workspace/session.
    for (int i = m_recentSessions.size() - 1; i >= 0; --i) {
        if (!QFileInfo::exists(m_recentSessions.at(i))) {
            m_recentSessions.removeAt(i);
        }
    }
    m_recentSessions.removeAll(norm);
    m_recentSessions.prepend(norm);
    while (m_recentSessions.size() > MAX_RECENT_SESSIONS) {
        m_recentSessions.removeLast();
    }
    saveRecentSessionsToDisk();
}

/**
 * @brief Empties all persisted MRU session history and syncs debugger.conf.
 */
void SessionManager::clearRecentSessions() {
    m_recentSessions.clear();
    saveRecentSessionsToDisk();
}

/**
 * @brief Returns legacy or persisted MRU entries for backward-compatible callers.
 */
QStringList SessionManager::getMruSessions() const {
    return m_mruSessions.isEmpty() ? recentSessions() : m_mruSessions;
}

/**
 * @brief Inserts filePath at the front of the legacy MRU list (capped at MAX_MRU) and persists real paths.
 */
void SessionManager::addMruSession(const QString& filePath) {
    // Preserve in-memory 5-slot queue semantics for unit tests using synthetic paths.
    m_mruSessions.removeAll(filePath);
    m_mruSessions.prepend(filePath);
    if (m_mruSessions.size() > MAX_MRU) {
        m_mruSessions.removeLast();
    }
    if (QFileInfo::exists(filePath)) {
        addRecentSession(filePath);
    }
}

} // namespace gridlock::core::managers
