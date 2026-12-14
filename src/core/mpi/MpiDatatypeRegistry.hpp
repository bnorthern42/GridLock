/// @file MpiDatatypeRegistry.hpp
/// @brief Tracks derived `MPI_Datatype` definitions (`MPI_Type_contiguous`, `MPI_Type_vector`,
///        `MPI_Type_indexed`, `MPI_Type_create_struct`, `MPI_Type_create_subarray`, `MPI_Type_commit`,
///        `MPI_Type_free`), decodes leading payload elements, and validates datatype signature compatibility.

#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>
#include <span>

struct gridlock_pmpi_rank_shm_t;

namespace gridlock::core::mpi {

/// @brief Constructor category for a tracked `MPI_Datatype`.
enum class MpiDatatypeKind {
    Predefined = 0,
    Contiguous = 1,
    Vector = 2,
    Indexed = 3,
    Struct = 4,
    Subarray = 5
};

/// @brief Primitive scalar encoding used for binary payload preview decoding and signature comparison.
enum class MpiPrimitiveScalar {
    Unknown = 0,
    I8 = 1,
    U8 = 2,
    I16 = 3,
    U16 = 4,
    I32 = 5,
    U32 = 6,
    I64 = 7,
    U64 = 8,
    F32 = 9,
    F64 = 10
};

/// @brief One byte-offset field or strided block inside a derived `MPI_Datatype`.
struct MpiTypeField {
    uint64_t offsetBytes = 0;
    MpiPrimitiveScalar scalar = MpiPrimitiveScalar::Unknown;
    int count = 1;
};

/// @brief Metadata describing one tracked `MPI_Datatype` on a specific MPI rank.
struct MpiDatatypeInfo {
    int rank = -1;
    uint64_t handle = 0;
    MpiDatatypeKind kind = MpiDatatypeKind::Predefined;
    MpiPrimitiveScalar baseScalar = MpiPrimitiveScalar::Unknown;
    bool committed = false;
    bool active = true;
    uint64_t sizeBytes = 0;
    uint64_t extentBytes = 0;
    int elementCount = 1;
    QString signature;
    QString name;
    QVector<MpiTypeField> fields;
};

/// @brief Flattened primitive type-map prefix plus exact total scalar count for signature comparison.
struct MpiFlattenedSignature {
    QVector<MpiPrimitiveScalar> prefix;
    qint64 totalScalars = 0;
    bool valid = false;
    bool overflowed = false;
};

/// @brief Per-session registry of derived `MPI_Datatype` handles, signature compatibility, and payload decoders.
class MpiDatatypeRegistry {
public:
    MpiDatatypeRegistry() = default;

    void clear();

    void registerContiguous(int rank,
                            uint64_t handle,
                            int count,
                            const QString& oldSig,
                            MpiPrimitiveScalar baseScalar,
                            uint64_t oldSizeBytes);

    void registerVector(int rank,
                        uint64_t handle,
                        int count,
                        int blocklength,
                        int stride,
                        const QString& oldSig,
                        MpiPrimitiveScalar baseScalar,
                        uint64_t oldExtentBytes);

    void registerIndexed(int rank,
                         uint64_t handle,
                         const QVector<int>& blocklengths,
                         const QVector<int>& displacements,
                         const QString& oldSig,
                         MpiPrimitiveScalar baseScalar,
                         uint64_t oldExtentBytes);

    void registerStruct(int rank,
                        uint64_t handle,
                        const QVector<MpiTypeField>& fields,
                        const QString& explicitSignature = {});

    void registerSubarray(int rank,
                          uint64_t handle,
                          const QVector<int>& sizes,
                          const QVector<int>& subsizes,
                          const QVector<int>& starts,
                          const QString& oldSig,
                          MpiPrimitiveScalar baseScalar,
                          uint64_t oldExtentBytes);

    bool commitDatatype(int rank,
                        uint64_t handle,
                        uint64_t sizeBytes = 0,
                        uint64_t extentBytes = 0);

    bool freeDatatype(int rank, uint64_t handle);

    void ingestRankShmDtypes(int rank, const gridlock_pmpi_rank_shm_t& shm);

    std::optional<MpiDatatypeInfo> lookup(int rank, uint64_t handle) const;
    std::optional<MpiDatatypeInfo> lookupBySignature(const QString& signature) const;
    QVector<MpiDatatypeInfo> activeDatatypes(int rank = -1) const;

    /// @brief Decodes leading elements from captured payload bytes using a registered handle or signature fallback.
    QString decodeLeadingElements(int rank,
                                  uint64_t handle,
                                  const QString& signature,
                                  int count,
                                  std::span<const uint8_t> previewBytes,
                                  int maxElements = 6) const;

    /// @brief Decodes leading elements directly from a known `MpiDatatypeInfo` descriptor.
    static QString decodeLeadingElements(const MpiDatatypeInfo& info,
                                         int count,
                                         std::span<const uint8_t> previewBytes,
                                         int maxElements = 6);

    static MpiPrimitiveScalar scalarFromName(const QString& name);
    static QString scalarName(MpiPrimitiveScalar scalar);
    static uint64_t scalarByteSize(MpiPrimitiveScalar scalar);
    static QString kindName(MpiDatatypeKind kind);

    static MpiFlattenedSignature flattenSignature(const QString& signature, int repeatCount = 1);

    /// @brief Checks whether sender and receiver datatype signatures are type-map compatible.
    static bool signaturesCompatible(const QString& sendSig,
                                     int sendCount,
                                     const QString& recvSig,
                                     int recvCount,
                                     bool exactCount = false,
                                     QString* mismatchReason = nullptr);

private:
    void upsertDatatype(const MpiDatatypeInfo& info);
    static QString formatScalarValue(MpiPrimitiveScalar scalar, std::span<const uint8_t> bytes);

    QHash<uint64_t, MpiDatatypeInfo> m_typesByKey;
    QVector<MpiDatatypeInfo> m_orderedTypes;

    static uint64_t makeKey(int rank, uint64_t handle) noexcept;
};

} // namespace gridlock::core::mpi
