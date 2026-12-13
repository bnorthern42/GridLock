/**
 * @file AssemblyVariableProvider.hpp
 * @brief Synthetic `[Registers & ELF Symbols]` variable-tree builder and ELF data symbol cache.
 *
 * Populates collapsible Registers, ELF data symbols (`STT_OBJECT` and global `STT_NOTYPE`),
 * and top-of-stack word rows for assembly targets and frames without DWARF local variables.
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

#include <QByteArray>
#include <QList>
#include <QString>
#include <QVector>

#include "../binary/ElfBinaryInspector.hpp"
#include "../hpc/analysis/RegisterCatalog.hpp"
#include "VariableNode.hpp"

namespace gridlock::models {

/// @brief Snapshot of live debugger state needed to build `[Registers & ELF Symbols]`.
struct AssemblyInspectionContext {
    /// @brief Synchronous or cached memory-read callback returning up to `length` bytes from `address` on `rankId`.
    using MemoryReader = std::function<QByteArray(int rankId, uint64_t address, int length)>;

    /// @brief Active zero-based MPI rank index.
    int rankId = 0;
    /// @brief True when the active stop frame originates from an assembly source file or sourceless instruction view.
    bool isAssemblyFrame = false;
    /// @brief Target CPU architecture controlling GPR selection and pointer word width.
    core::hpc::CpuArch arch = core::hpc::CpuArch::Unknown;
    /// @brief Live `(registerName, formattedValue)` pairs from the stopped rank.
    QList<std::pair<QString, QString>> registers;
    /// @brief Optional parsed ELF inspector providing `.symtab` and `.dynsym` data symbols.
    const core::ElfBinaryInspector* elfInspector = nullptr;
    /// @brief Optional callback reading symbol payloads and top-of-stack words.
    MemoryReader memoryReader;
};

/// @brief Builds and caches the `[Registers & ELF Symbols]` synthetic tree root for @ref VariableTreeModel.
///
/// @par Caching Invariant
/// Filtered ELF data symbols are cached per `(filePath, binaryMtimeMs, rawSymbolCount)` so
/// single-stepping through assembly instructions never re-parses or re-copies `.symtab` on every stop.
class AssemblyVariableProvider {
public:
    /// @brief Top-level collapsible synthetic group label.
    static constexpr const char* kSyntheticRootName = "[Registers & ELF Symbols]";
    /// @brief Child group label holding core GPR and flag registers.
    static constexpr const char* kRegistersGroupName = "Registers";
    /// @brief Child group label holding filtered `.symtab`/`.dynsym` data symbols.
    static constexpr const char* kElfSymbolsGroupName = "ELF Symbols";
    /// @brief Maximum number of ELF data symbols shown in the tree before truncation.
    static constexpr int kMaxDisplayedElfDataSymbols = 128;
    /// @brief Number of stack words displayed beneath the `Stack [$rsp/$esp/$sp]` group.
    static constexpr int kStackWordCount = 8;

    /// @brief Returns cached filtered ELF data symbols for @p inspector.
    ///
    /// Keyed by `(filePath, binaryMtimeMs, rawSymbolCount)` and writes the uncapped symbol
    /// count to @p totalCountOut when non-null.
    const QVector<core::ElfSymbolInfo>& cachedDataSymbols(const core::ElfBinaryInspector* inspector,
                                                          int* totalCountOut = nullptr);

    /// @brief Clears the cached ELF data symbol table so the next query repopulates it.
    void invalidateCache();

    /// @brief Returns the number of cache hits served without re-filtering ELF symbols.
    int cacheHits() const noexcept { return m_cacheHits; }

    /// @brief Returns the number of cache misses that populated the symbol cache.
    int cacheMisses() const noexcept { return m_cacheMisses; }

    /// @brief Constructs the `[Registers & ELF Symbols]` tree node with `Registers`, `ELF Symbols`, and `Stack` child groups.
    /// @param ctx Snapshot of live debugger registers, architecture, ELF inspector, and memory reader.
    /// @param modelRoot Owning root @ref VariableNode.
    /// @returns Populated synthetic root node, or null when all three groups are empty.
    std::unique_ptr<VariableNode> buildSyntheticRoot(const AssemblyInspectionContext& ctx,
                                                     VariableNode* modelRoot);

    /// @brief Returns the canonical ordered list of core GPR and flag register names for @p arch (`x86_64`, `i386`, `AArch64`, `ARM`).
    static QStringList coreRegistersForArch(core::hpc::CpuArch arch);

    /// @brief Formats an integer register value into hex plus signed/unsigned decimal display text.
    /// @param value Raw register value.
    /// @param is32Bit True to format as 32-bit unsigned/signed; false for 64-bit.
    /// @param symbolized Optional target symbol label appended when non-empty.
    static QString formatRegisterValue(uint64_t value,
                                       bool is32Bit,
                                       const QString& symbolized = QString());

private:
    QString m_cachedBinaryPath;
    qint64 m_cachedBinaryMtimeMs = 0;
    const core::ElfBinaryInspector* m_cachedInspectorPtr = nullptr;
    int m_cachedRawSymbolCount = -1;
    QVector<core::ElfSymbolInfo> m_cachedDataSymbols;
    int m_cacheHits = 0;
    int m_cacheMisses = 0;
};

}  // namespace gridlock::models
