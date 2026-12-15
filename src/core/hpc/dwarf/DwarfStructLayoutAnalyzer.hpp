/// @file DwarfStructLayoutAnalyzer.hpp
/// @brief Core pahole-style DWARF struct layout, alignment padding-hole, and 64-byte cache-line analyzer.

#pragma once

#include <QByteArray>
#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gridlock::core::hpc {

/// @brief Layout metadata for one struct member, bitfield, vptr slot, or synthesized alignment padding hole.
struct StructFieldLayout {
    /// @brief Field identifier (or synthetic `"<padding>"` label for holes).
    QString name;
    /// @brief C/C++ member type string.
    QString typeName;
    /// @brief Byte offset from the start of the enclosing struct.
    size_t byteOffset = 0;
    /// @brief Byte width of the field or padding hole.
    size_t byteSize = 0;
    /// @brief Natural alignment requirement in bytes (`>= 1`).
    size_t alignment = 1;
    /// @brief 0-based 64-byte cache-line index containing the first byte of this field.
    size_t cacheLineStart = 0;
    /// @brief 0-based 64-byte cache-line index containing the last byte of this field.
    size_t cacheLineEnd = 0;
    /// @brief Bit offset within the storage unit when `isBitfield` is true.
    int bitOffset = 0;
    /// @brief Bit width when `isBitfield` is true.
    int bitWidth = 0;
    /// @brief True when this entry represents a C/C++ bitfield member.
    bool isBitfield = false;
    /// @brief True for compiler-synthesized virtual table pointer (`_vptr$`) slots.
    bool isVptr = false;
    /// @brief True for synthesized internal or tail alignment padding holes.
    bool isPaddingHole = false;
    /// @brief True when `cacheLineStart != cacheLineEnd` (cache-line split).
    bool straddlesCacheLine = false;
};

/// @brief Single field entry in the greedy alignment-sorted packing preview.
struct PackedFieldPreview {
    /// @brief Field identifier.
    QString name;
    /// @brief Field type string.
    QString typeName;
    /// @brief Proposed packed byte offset.
    size_t newOffset = 0;
    /// @brief Field byte width.
    size_t byteSize = 0;
    /// @brief Field alignment in bytes.
    size_t alignment = 1;
    /// @brief True for `_vptr$` slots pinned at offset `0`.
    bool isVptr = false;
};

/// @brief Complete struct layout, padding waste, 64-byte cache-line boundary, and packing savings report.
struct StructLayoutReport {
    /// @brief Analyzed struct, class, or union name.
    QString structName;
    /// @brief Total `sizeof(T)` in bytes.
    size_t totalSize = 0;
    /// @brief Struct natural alignment (`alignof(T)`).
    size_t naturalAlignment = 1;
    /// @brief Total internal and tail alignment padding bytes.
    size_t totalPaddingBytes = 0;
    /// @brief Percentage of `totalSize` consumed by alignment padding (`0.0..100.0`).
    double wastedPercent = 0.0;
    /// @brief Number of 64-byte cache lines spanned by `totalSize`.
    size_t cacheLineCount = 0;
    /// @brief True when multiple mutable fields share a cache line or straddle a 64-byte boundary.
    bool hasFalseSharingRisk = false;
    /// @brief Ordered fields interleaved with synthesized padding holes.
    std::vector<StructFieldLayout> entries;
    /// @brief Resulting size in bytes after greedy descending-alignment packing.
    size_t packedSize = 0;
    /// @brief Byte savings (`totalSize - packedSize`) achievable by reordering fields.
    size_t bytesSaved = 0;
    /// @brief Proposed packed member ordering (keeping `vptr` pinned at offset `0`).
    std::vector<PackedFieldPreview> packedOrder;
    /// @brief Diagnostic message when DWARF/GDB inspection failed or symbols were stripped.
    QString errorMessage;

    /// @brief Returns true when `totalSize > 0`, `entries` is non-empty, and `errorMessage` is empty.
    bool isValid() const { return totalSize > 0 && !entries.empty() && errorMessage.isEmpty(); }
};

/// @brief Analyzes DWARF and GDB struct layouts, alignment padding holes, 64-byte cache-line splits, greedy field packing, and typed pointer casts.
/// @par Threading & Fallback Strategy
/// `analyzeStructFromBinary()` prefers fast in-process `LibdwDwarfReader` DIE traversal when
/// `allowLibdw` is true and falls back to bounded-timeout batch `gdb -batch -nx -ex "ptype /o ..."`
/// when `libdw` is unavailable or DWARF sections are partial/unsupported. Safe to invoke on
/// `QtConcurrent` worker threads so slow GDB fallbacks never block the GUI thread.
class DwarfStructLayoutAnalyzer {
public:
    /// @brief Assumed CPU L1 cache-line size in bytes (`64`).
    static constexpr size_t kCacheLineBytes = 64;

    /// @brief Synthesizes internal and tail padding holes, waste percentage, 64-byte cache-line spans, and a greedy packed layout from non-padding `rawFields`.
    /// @param structName Qualified struct, class, or union name.
    /// @param rawFields Non-padding member fields ordered by offset.
    /// @param declaredTotalSize Explicit `sizeof(T)` (`0` infers from `rawFields`).
    /// @param declaredAlign Explicit `alignof(T)` (`0` infers from `rawFields`).
    /// @returns Populated `StructLayoutReport`.
    static StructLayoutReport analyzeFromFields(const QString& structName,
                                                const std::vector<StructFieldLayout>& rawFields,
                                                size_t declaredTotalSize = 0,
                                                size_t declaredAlign = 0);

    /// @brief Parses GDB `ptype /o <StructType>` text output into a `StructLayoutReport`.
    static StructLayoutReport parseGdbPtypeOutput(const QString& structName, const QString& ptypeOutput);

    /// @brief Inspects `typeName` inside `binaryPath` using in-process `libdw` when `allowLibdw` is true, falling back to `gdb -batch -nx` bounded by `timeout`.
    /// @param binaryPath Path to the ELF executable or shared library.
    /// @param typeName C/C++ struct, class, or union type name.
    /// @param timeout Maximum subprocess wait duration for GDB fallback.
    /// @param allowLibdw True to attempt in-process `LibdwDwarfReader` before GDB fallback.
    /// @returns Populated `StructLayoutReport` (or `errorMessage` on failure).
    static StructLayoutReport analyzeStructFromBinary(const QString& binaryPath,
                                                      const QString& typeName,
                                                      std::chrono::milliseconds timeout = std::chrono::milliseconds(4000),
                                                      bool allowLibdw = true);

    /// @brief Convenience wrapper invoking `analyzeStructFromBinary()` with `libdw` enabled.
    static StructLayoutReport inspectBinaryStruct(const QString& binaryPath,
                                                  const QString& structName,
                                                  std::chrono::milliseconds timeout = std::chrono::milliseconds(4000));

    /// @brief Decodes a scalar, pointer, or bitfield value for `field` from `rawBytes` starting at `baseOffset + field.byteOffset`.
    static QString decodeFieldValue(const StructFieldLayout& field,
                                    const QByteArray& rawBytes,
                                    size_t baseOffset = 0);

    /// @brief Parses a typed cast expression such as `(Particle*)0x7fff12340000` into `outTypeName` and `outAddress`.
    static bool parseTypedCastExpression(const QString& expr,
                                         QString* outTypeName,
                                         uint64_t* outAddress);
};

}  // namespace gridlock::core::hpc
