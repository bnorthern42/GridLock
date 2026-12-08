/**
 * @file DwarfStructLayoutAnalyzer.hpp
 * @brief Core pahole-style DWARF struct layout, padding hole, and 64-byte cache-line analyzer.
 */

#pragma once

#include <QByteArray>
#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gridlock::core::hpc {

/** @brief Layout metadata for one field, bitfield, vptr slot, or alignment padding hole. */
struct StructFieldLayout {
    QString name;
    QString typeName;
    size_t byteOffset = 0;
    size_t byteSize = 0;
    size_t alignment = 1;
    bool isBitfield = false;
    int bitOffset = 0;
    int bitWidth = 0;
    bool isVptr = false;
    bool isPaddingHole = false;
    size_t cacheLineStart = 0;
    size_t cacheLineEnd = 0;
    bool straddlesCacheLine = false;
};

/** @brief Greedy packed field-reordering preview entry. */
struct PackedFieldPreview {
    QString name;
    QString typeName;
    size_t newOffset = 0;
    size_t byteSize = 0;
    size_t alignment = 1;
    bool isVptr = false;
};

/** @brief Full struct layout, padding waste, cache-line boundary, and packing report. */
struct StructLayoutReport {
    QString structName;
    size_t totalSize = 0;
    size_t naturalAlignment = 1;
    size_t totalPaddingBytes = 0;
    double wastedPercent = 0.0;
    size_t cacheLineCount = 0;
    bool hasFalseSharingRisk = false;
    std::vector<StructFieldLayout> entries;
    size_t packedSize = 0;
    size_t bytesSaved = 0;
    std::vector<PackedFieldPreview> packedOrder;
    QString errorMessage;

    bool isValid() const { return totalSize > 0 && !entries.empty() && errorMessage.isEmpty(); }
};

/**
 * @brief Analyzes DWARF/GDB struct layouts, alignment padding holes, 64-byte cache lines, and typed casts.
 */
class DwarfStructLayoutAnalyzer {
public:
    static constexpr size_t kCacheLineBytes = 64;

    /**
     * @brief Computes padding holes, waste %, 64-byte cache-line spans, and optimal packing from raw fields.
     * @param structName Struct or class name.
     * @param rawFields Non-padding field descriptors with `byteOffset` and `byteSize` populated.
     * @param declaredTotalSize Optional declared `sizeof(T)` (inferred from fields + alignment if 0).
     * @param declaredAlign Optional declared `alignof(T)` (inferred from max field alignment if 0).
     */
    static StructLayoutReport analyzeFromFields(const QString& structName,
                                                const std::vector<StructFieldLayout>& rawFields,
                                                size_t declaredTotalSize = 0,
                                                size_t declaredAlign = 0);

    /** @brief Parses GDB `ptype /o <StructType>` output into a full `StructLayoutReport`. */
    static StructLayoutReport parseGdbPtypeOutput(const QString& structName, const QString& ptypeOutput);

    /** @brief Inspects @p typeName in @p binaryPath directly via libdw when available, falling back to GDB `ptype /o`. */
    static StructLayoutReport analyzeStructFromBinary(const QString& binaryPath,
                                                      const QString& typeName,
                                                      std::chrono::milliseconds timeout = std::chrono::milliseconds(4000),
                                                      bool allowLibdw = true);

    /** @brief Inspects @p structName in @p binaryPath via libdw or `gdb -batch -nx -ex "ptype /o ..."`. */
    static StructLayoutReport inspectBinaryStruct(const QString& binaryPath,
                                                  const QString& structName,
                                                  std::chrono::milliseconds timeout = std::chrono::milliseconds(4000));

    /** @brief Decodes a scalar/pointer/bitfield value from @p rawBytes at `field.byteOffset + baseOffset`. */
    static QString decodeFieldValue(const StructFieldLayout& field,
                                    const QByteArray& rawBytes,
                                    size_t baseOffset = 0);

    /** @brief Parses a `(StructType*)0x...` cast expression into type name and 64-bit address. */
    static bool parseTypedCastExpression(const QString& expr,
                                         QString* outTypeName,
                                         uint64_t* outAddress);
};

}  // namespace gridlock::core::hpc
