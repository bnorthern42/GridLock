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

/**
 * @brief Snapshot of live debugger state needed to build `[Registers & ELF Symbols]`.
 */
struct AssemblyInspectionContext {
    using MemoryReader = std::function<QByteArray(int rankId, uint64_t address, int length)>;

    int rankId = 0;
    bool isAssemblyFrame = false;
    core::hpc::CpuArch arch = core::hpc::CpuArch::Unknown;
    QList<std::pair<QString, QString>> registers;
    const core::ElfBinaryInspector* elfInspector = nullptr;
    MemoryReader memoryReader;
};

/**
 * @brief Builds and caches the `[Registers & ELF Symbols]` synthetic tree root for `VariableTreeModel`.
 */
class AssemblyVariableProvider {
public:
    static constexpr const char* kSyntheticRootName = "[Registers & ELF Symbols]";
    static constexpr const char* kRegistersGroupName = "Registers";
    static constexpr const char* kElfSymbolsGroupName = "ELF Symbols";
    static constexpr int kMaxDisplayedElfDataSymbols = 128;
    static constexpr int kStackWordCount = 8;

    /**
     * @brief Returns cached filtered ELF data symbols for @p inspector keyed by `(filePath, binaryMtimeMs)`.
     * @param inspector Active ELF inspector (may be null or invalid).
     * @param totalCountOut Optional total symbol count prior to UI display capping.
     */
    const QVector<core::ElfSymbolInfo>& cachedDataSymbols(const core::ElfBinaryInspector* inspector,
                                                          int* totalCountOut = nullptr);

    /** @brief Clears the cached ELF data symbol list. */
    void invalidateCache();

    /** @brief Returns number of cache hits served without re-copying ELF symbol tables (diagnostic/testing). */
    int cacheHits() const noexcept { return m_cacheHits; }

    /** @brief Returns number of cache misses that populated the ELF data symbol cache (diagnostic/testing). */
    int cacheMisses() const noexcept { return m_cacheMisses; }

    /**
     * @brief Constructs the `[Registers & ELF Symbols]` tree node with `Registers`, `ELF Symbols`,
     *        and `Stack [$rsp / $esp / $sp]` child groups.
     * @return Unique pointer to the populated root group, or nullptr if all three groups are empty.
     */
    std::unique_ptr<VariableNode> buildSyntheticRoot(const AssemblyInspectionContext& ctx,
                                                     VariableNode* modelRoot);

    /** @brief Returns the canonical ordered list of core GPR/flag register names for @p arch. */
    static QStringList coreRegistersForArch(core::hpc::CpuArch arch);

    /** @brief Formats a register integer value into hex + signed/unsigned decimal display text. */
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
