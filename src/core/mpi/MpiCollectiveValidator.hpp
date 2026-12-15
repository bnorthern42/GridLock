/// @file MpiCollectiveValidator.hpp
/// @brief Cross-rank semantic validator for blocking and non-blocking MPI collectives (`MPI_Op`,
///        datatype signature, element count, `root`, `MPI_IN_PLACE` buffer aliasing, NBC ordering,
///        and arrival skew / late-rank detection).

#pragma once

#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::mpi {

/// @brief Bitflags recorded in `MpiCollectiveCallRecord::inPlaceFlags`.
inline constexpr uint32_t kMpiCollFlagInPlaceUsed      = 1u << 0;
inline constexpr uint32_t kMpiCollFlagBufferAliasing   = 1u << 1;
inline constexpr uint32_t kMpiCollFlagInvalidInPlace   = 1u << 2;

/// @brief One rank's recorded invocation of a blocking or non-blocking MPI collective.
struct MpiCollectiveCallRecord {
    uint64_t requestPtr = 0;
    uint64_t enterNs = 0;
    QString communicator = QStringLiteral("MPI_COMM_WORLD");
    QString primitive;
    QString opName;
    QString datatypeSignature;
    QString callsiteFile;
    QString callsiteFunction;
    int rank = -1;
    int elementCount = 0;
    int root = -1;
    uint32_t seqOrder = 0;
    uint32_t inPlaceFlags = 0;
    int callsiteLine = 0;
    bool isNonBlocking = false;
};

/// @brief Category of semantic or performance anomaly detected across collective participants.
enum class MpiCollectiveIssueKind {
    OpMismatch,
    DatatypeMismatch,
    CountMismatch,
    RootMismatch,
    InPlaceAliasing,
    NonBlockingOrderMismatch,
    ArrivalSkew
};

/// @brief One semantic mismatch or skew warning discovered by `MpiCollectiveValidator`.
struct MpiCollectiveSemanticFinding {
    MpiCollectiveIssueKind kind = MpiCollectiveIssueKind::OpMismatch;
    bool isError = true;
    QString communicator;
    QString primitive;
    uint32_t seqOrder = 0;
    QVector<int> involvedRanks;
    QString summary;
    QString detail;
};

/// @brief Identifies the latest-arriving rank in a skewed collective for `"Jump to Late Rank"`.
struct MpiLateRankInfo {
    double skewMs = 0.0;
    QString communicator;
    QString primitive;
    QString callsiteFile;
    QString callsiteFunction;
    int rank = -1;
    int callsiteLine = 0;
};

/// @brief Aggregated result of validating all recorded collective calls across ranks.
struct MpiCollectiveValidationReport {
    QVector<MpiCollectiveSemanticFinding> findings;
    std::optional<MpiLateRankInfo> lateRank = std::nullopt;
};

/// @brief Stateless validator comparing per-rank MPI collective records for semantic & ordering bugs.
class MpiCollectiveValidator {
public:
    static MpiCollectiveValidationReport validate(const QVector<MpiCollectiveCallRecord>& calls,
                                                  double skewThresholdMs = 5.0);

    static QString issueKindLabel(MpiCollectiveIssueKind kind);
};

} // namespace gridlock::core::mpi
