/// @file LibgompFallbackInspector.hpp
/// @brief Lightweight GCC `libgomp` symbol/DWARF fallback inspector (`gomp_thread`, `gomp_team`, `gomp_task`,
///        `gomp_icv`) and compiler-outlined `.omp_data_*` variable unpacker when `libompd.so` is absent.

#pragma once

#include <cstdint>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "OmpdInspector.hpp"

namespace gridlock::core::hpc {

/// @brief OpenMP data-sharing attribute tag for variables inside outlined parallel/task frames.
enum class OmpDataSharingKind {
    None,
    Shared,
    Private,
    Firstprivate,
    Threadprivate
};

/// @brief Single unpacked variable extracted from a compiler-outlined `.omp_data_i`/`.omp_data_s`/`.omp_data_o` struct.
struct UnpackedOmpVariable {
    QString name;
    QString value;
    QString type;
    QString watchExpression;
    OmpDataSharingKind sharing = OmpDataSharingKind::None;
    int variablesReference = 0;
    int numChildren = 0;
};

/// @brief Parsed GCC `libgomp` `struct gomp_task_icv` / global ICV state.
struct GompIcvState {
    unsigned long nthreadsVar = 0;
    QString nthreadsList;
    bool dynVar = false;
    bool nestVar = false;
    unsigned long maxActiveLevelsVar = 1;
    QString runSchedVar;
    QString bindVar;
    QString placePartitionVar;
};

/// @brief Parsed GCC `libgomp` `struct gomp_team` descriptor (`gomp_team*` + enclosing `prev_ts.team`).
struct GompTeamStateRecord {
    uint64_t teamAddress = 0;
    uint64_t prevTeamAddress = 0;
    uint32_t nthreads = 0;
    uint32_t level = 1;
    uint32_t activeLevel = 1;
    uint64_t fnAddress = 0;
    QString fnName;
    QString sourceLocation;
    bool hasIcvOverride = false;
    GompIcvState icv;
};

/// @brief Parsed GCC `libgomp` `struct gomp_task` descriptor (`gomp_task*` + `parent` + `icv`).
struct GompTaskRecord {
    uint64_t taskAddress = 0;
    uint64_t parentTaskAddress = 0;
    uint64_t teamAddress = 0;
    int ompThreadNum = -1;
    QString kind;
    QString label;
    bool hasIcv = false;
    GompIcvState icv;
};

/// @brief Parsed GCC `libgomp` TLS `struct gomp_thread` (`gomp_tls_data`) descriptor.
struct GompThreadRecord {
    int debuggerThreadId = 0;
    qint64 osTid = 0;
    uint64_t teamAddress = 0;
    uint64_t prevTeamAddress = 0;
    int teamIdNum = 0;
    int level = 1;
    int activeLevel = 1;
    uint64_t fnAddress = 0;
    uint64_t dataAddress = 0;
    uint64_t taskAddress = 0;
    int placeIndex = -1;
    QVector<StackFrameEntry> frames;
    bool hasIcv = false;
    GompIcvState icv;
};

/// @brief Aggregated GCC `libgomp` DWARF/symbol probe payload converted into an `OmpdSnapshot`.
struct GompProbeSnapshot {
    bool hasGlobalIcv = false;
    GompIcvState globalIcv;
    QVector<GompTeamStateRecord> teams;
    QVector<GompThreadRecord> threads;
    QVector<GompTaskRecord> tasks;
    QHash<uint64_t, QString> symbolByAddress;
};

/// @brief Lightweight GCC `libgomp` fallback inspector and `.omp_data_*` outlined-struct variable unpacker.
class LibgompFallbackInspector {
public:
    /// @brief Returns true when @p symbolsOrLibraries contains GCC `libgomp` runtime libraries or DWARF symbols.
    static bool hasLibgompSymbols(const QStringList& symbolsOrLibraries);

    /// @brief Returns canonical GDB expressions used to probe `gomp_global_icv`, `gomp_tls_data`, `gomp_team`, and `gomp_task`.
    static QStringList gdbProbeExpressions();

    /// @brief Formats a GCC `enum gomp_schedule_type` token (numeric or `GFS_*`) with optional chunk size.
    static QString formatScheduleEnum(const QString& rawToken, int chunkSize = 0);

    /// @brief Formats a GCC `omp_proc_bind_t` token (numeric or `omp_proc_bind_*`).
    static QString formatBindEnum(const QString& rawToken);

    /// @brief Parses GDB/DWARF printed text of GCC `struct gomp_task_icv` into @p outIcv.
    static bool parseGompIcvText(const QString& gdbStructText,
                                 GompIcvState* outIcv,
                                 unsigned long maxActiveLevels = 0);

    /// @brief Parses GDB/DWARF printed text of GCC `struct gomp_thread` (`gomp_tls_data`) into @p outThread.
    static bool parseGompThreadText(const QString& gdbStructText, GompThreadRecord* outThread);

    /// @brief Parses GDB/DWARF printed text of GCC `struct gomp_team` into @p outTeam.
    static bool parseGompTeamText(const QString& gdbStructText,
                                  uint64_t teamAddress,
                                  GompTeamStateRecord* outTeam);

    /// @brief Parses GDB/DWARF printed text of GCC `struct gomp_task` into @p outTask.
    static bool parseGompTaskText(const QString& gdbStructText,
                                  uint64_t taskAddress,
                                  GompTaskRecord* outTask);

    /// @brief Builds a complete `OmpdSnapshot` (nested teams, tasks, barriers, multi-scope ICVs) from `libgomp` probe state.
    static OmpdSnapshot buildSnapshot(const GompProbeSnapshot& probe,
                                      const QString& diagnosticNote = QString());

    /// @brief Returns true when @p varName or @p varType represents a compiler-outlined `.omp_data_i`/`.omp_data_s`/`.omp_data_o` struct.
    static bool isOutlinedOmpDataStruct(const QString& varName, const QString& varType = QString());

    /// @brief Returns the canonical tag string (`"shared"`, `"private"`, `"firstprivate"`, `"threadprivate"`, or empty).
    static QString sharingKindTag(OmpDataSharingKind kind);

    /// @brief Parses a textual OpenMP data-sharing tag into `OmpDataSharingKind`.
    static OmpDataSharingKind parseSharingTag(const QString& text);

    /// @brief Classifies a variable's OpenMP data-sharing clause from container/field name, type, value, or explicit hint.
    static OmpDataSharingKind classifyVariableSharing(const QString& containerName,
                                                      const QString& fieldName,
                                                      const QString& fieldType,
                                                      const QString& fieldValue,
                                                      const QString& explicitHint = QString());

    /// @brief Builds a GDB/C++-evaluable expression referencing @p fieldName inside @p containerName.
    static QString buildOutlinedWatchExpression(const QString& containerName,
                                                const QString& containerType,
                                                const QString& fieldName);

    /// @brief Parses inline GDB/MI `{field = value, ...}` struct text for `.omp_data_*` into unpacked top-level variables.
    static QVector<UnpackedOmpVariable> parseInlineStructMembers(const QString& containerName,
                                                                 const QString& containerType,
                                                                 const QString& rawStructValue);
};

}  // namespace gridlock::core::hpc
