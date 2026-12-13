// Synthetic `[Registers & ELF Symbols]` variable-tree builder and ELF data
// symbol cache.
//
// Populates collapsible Registers, ELF data symbols (`STT_OBJECT` and global
// `STT_NOTYPE`), and top-of-stack word rows for assembly targets and frames
// without DWARF local variables.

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

// Snapshot of live debugger state needed to build `[Registers & ELF Symbols]`.
struct AssemblyInspectionContext {
    // Synchronous or cached memory-read callback returning up to `length` bytes
    // from `address` on `rankId`.
    using MemoryReader = std::function<QByteArray(int rankId, uint64_t address, int length)>;

    // Active zero-based MPI rank index.
    int rankId = 0;
    // True when the active stop frame originates from an assembly source file
    // or sourceless instruction view.
    bool isAssemblyFrame = false;
    // Target CPU architecture controlling GPR selection and pointer word width.
    core::hpc::CpuArch arch = core::hpc::CpuArch::Unknown;
    // Live `(registerName, formattedValue)` pairs from the stopped rank.
    QList<std::pair<QString, QString>> registers;
    // Optional parsed ELF inspector providing `.symtab` and `.dynsym` data
    // symbols.
    const core::ElfBinaryInspector* elfInspector = nullptr;
    // Optional callback reading symbol payloads and top-of-stack words.
    MemoryReader memoryReader;
};

// Builds and caches the `[Registers & ELF Symbols]` synthetic tree root for
// `VariableTreeModel`.
//
// Filtered ELF data symbols are cached per `(filePath, binaryMtimeMs,
// rawSymbolCount)` so single-stepping through assembly instructions never
// re-parses or re-copies `.symtab` on every stop.
class AssemblyVariableProvider {
public:
    // Top-level collapsible synthetic group label.
    static constexpr const char* kSyntheticRootName = "[Registers & ELF Symbols]";
    // Child group label holding core GPR and flag registers.
    static constexpr const char* kRegistersGroupName = "Registers";
    // Child group label holding filtered `.symtab`/`.dynsym` data symbols.
    static constexpr const char* kElfSymbolsGroupName = "ELF Symbols";
    // Maximum number of ELF data symbols shown in the tree before truncation.
    static constexpr int kMaxDisplayedElfDataSymbols = 128;
    // Number of stack words displayed beneath the `Stack [$rsp/$esp/$sp]` group.
    static constexpr int kStackWordCount = 8;

    // Returns cached filtered ELF data symbols for `inspector`, keyed by
    // `(filePath, binaryMtimeMs, rawSymbolCount)` and writing the uncapped
    // symbol count to `totalCountOut` when non-null.
    const QVector<core::ElfSymbolInfo>& cachedDataSymbols(const core::ElfBinaryInspector* inspector,
                                                          int* totalCountOut = nullptr);

    // Clears the cached ELF data symbol table so the next query repopulates it.
    void invalidateCache();

    // Returns the number of cache hits served without re-filtering ELF symbols.
    int cacheHits() const noexcept { return m_cacheHits; }

    // Returns the number of cache misses that populated the symbol cache.
    int cacheMisses() const noexcept { return m_cacheMisses; }

    // Constructs the `[Registers & ELF Symbols]` tree node with `Registers`,
    // `ELF Symbols`, and `Stack [$rsp / $esp / $sp]` child groups attached to
    // `modelRoot`, or returns null when all three groups are empty.
    std::unique_ptr<VariableNode> buildSyntheticRoot(const AssemblyInspectionContext& ctx,
                                                     VariableNode* modelRoot);

    // Returns the canonical ordered list of core GPR and flag register names
    // for `arch` (`x86_64`, `i386`, `AArch64`, `ARM`).
    static QStringList coreRegistersForArch(core::hpc::CpuArch arch);

    // Formats an integer register value into hex plus signed/unsigned decimal
    // display text, optionally appending a `symbolized` target label.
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
