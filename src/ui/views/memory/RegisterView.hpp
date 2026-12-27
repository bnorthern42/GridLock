#pragma once

/**
 * @file RegisterView.hpp
 * @brief CPU register inspector widget displaying hardware state and mutations.
 *
 * Provides a tabular view of architecture registers (e.g., x86_64 general purpose,
 * instruction pointer, stack pointer, and flags), tracking mutations between steps
 * and providing interactive navigation when double-clicking or activating addresses.
 */

#include <QComboBox>
#include <QHash>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QString>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>
#include <cstdint>
#include "../../../RankState.hpp"
#include "../../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../../core/hpc/analysis/RegisterCatalog.hpp"
#include <QCheckBox>
#include <algorithm>
#include <utility>

namespace gridlock::ui {

/**
 * @class RegisterView
 * @brief Tabular visualizer for CPU registers across debugged MPI ranks.
 *
 * Displays register names and their current values in hexadecimal format.
 * Mutated values are visually highlighted in red, and registers holding memory
 * addresses can be activated to dispatch address seeks to disassembly or hex views.
 */
class RegisterView : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructs a new RegisterView widget.
     * @param parent Optional parent QWidget.
     */
    explicit RegisterView(QWidget* parent = nullptr);

    /**
     * @brief Destructor.
     */
    ~RegisterView() override = default;

    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] QSize sizeHint() const override;

    /**
     * @brief Returns the count of registers modified during the last step.
     * @return Number of modified registers.
     */
    int changedRegisterCount() const { return m_modifiedRegisters.size(); }

    /**
     * @brief Checks if a specific register was modified during the last execution step.
     * @param name Register identifier (e.g. "RAX", "RIP").
     * @return True if register mutated, false otherwise.
     */
    bool isRegisterModified(const QString& name) const;

    /**
     * @brief Simulates clicking or activating a register row by name.
     * @param name Register identifier.
     * @return True if register was found and activated, false otherwise.
     */
    bool activateRegister(const QString& name);

    /** @brief Sets the 0-based MPI rank associated with in-place register edits. */
    void setFocusedRank(int rankId) { m_focusedRank = (std::max)(0, rankId); }

    /** @brief Returns the 0-based MPI rank associated with this register view. */
    int focusedRank() const { return m_focusedRank; }

    /** @brief Edits register @p regName to @p newValue and emits `registerEditRequested(focusedRank(), regName, newValue)`. */
    bool setRegisterValue(const QString& regName, const QString& newValue);

    /** @brief Opens the non-modal monospace Full-Value Inspection popover dialog for @p title and @p fullText. */
    QDialog* inspectFullValue(const QString& title, const QString& fullText);

    /** @brief Returns the most recent full-value text shown in the `Inspect Full Value...` popover. */
    QString lastInspectedFullValue() const { return m_lastInspectedFullValue; }

    /** @brief Marks whether the active frame has DWARF source info; auto-highlights the ABI section when false. */
    void setFrameHasSourceInfo(bool hasSource);

    /** @brief Returns true when the ABI Entry Arguments section is highlighted for a stripped/sourceless frame. */
    bool isAbiSectionHighlighted() const noexcept { return m_abiHighlighted; }

    /** @brief Returns the ABI Entry Arguments table (`#abiArgsTable`). */
    QTableWidget* abiArgumentsTable() const noexcept { return m_abiTable; }

    /** @brief Returns the one-click "Cast Address as Type..." button (`#castRegisterTypeBtn`). */
    QPushButton* castTypeButton() const noexcept { return m_castTypeBtn; }

    /** @brief Formats `*(<typeName>*)$<regName>` and emits `castRegisterAsTypeRequested`. */
    bool castRegisterAsType(const QString& regName, const QString& typeName);

    /** @brief Prompts for a C++ type and casts @p regName via `castRegisterAsType`. */
    void promptCastRegisterAsType(const QString& regName);

    /// @name Dynamic Multi-Arch, SIMD Vector Lanes, AVX-512 Masks & Decoded Bitfields
    /// @{
    [[nodiscard]] QTreeWidget* registerTree() const noexcept { return m_tree; }
    [[nodiscard]] QComboBox* laneFormatCombo() const noexcept { return m_laneFormatCombo; }
    [[nodiscard]] QComboBox* opmaskCombo() const noexcept { return m_opmaskCombo; }
    [[nodiscard]] QLabel* archBadgeLabel() const noexcept { return m_archBadgeLabel; }
    [[nodiscard]] core::hpc::CpuArch detectedArchitecture() const noexcept { return m_detectedArch; }
    [[nodiscard]] const QList<std::pair<QString, QString>>& orderedRegisters() const noexcept {
        return m_lastOrderedRegs;
    }
    [[nodiscard]] core::hpc::CpuArch effectiveArchitecture() const noexcept {
        return (m_detectedArch != core::hpc::CpuArch::Unknown) ? m_detectedArch : m_preferredArch;
    }
    void setTargetElfMachine(uint16_t eMachine);
    void setPreferredArchitecture(core::hpc::CpuArch arch);
    [[nodiscard]] uint64_t stackPointerValue(bool* okOut = nullptr) const;
    void expandPrimaryCpuGroups();
    [[nodiscard]] bool isGroupExpanded(core::hpc::RegisterGroup group) const;
    [[nodiscard]] core::hpc::SimdLaneFormat simdLaneFormat() const noexcept { return m_laneFormat; }
    void setSimdLaneFormat(core::hpc::SimdLaneFormat format);
    void setActiveOpmaskRegister(const QString& maskRegName);
    [[nodiscard]] QString activeOpmaskRegister() const { return m_activeOpmaskReg; }
    bool toggleOpmaskBit(const QString& maskRegName, int bitIndex);
    void updateFromMiPayloads(const QString& namesMiPayload,
                              const QString& valuesMiPayload,
                              const QString& changedMiPayload = QString());
    [[nodiscard]] QMenu* createRegisterContextMenu(const QString& regName,
                                                   uint64_t effectiveAddr,
                                                   bool hasAddr,
                                                   QWidget* menuParent = nullptr);
    /// @}

    /// @name Hardware Floating-Point Trap Controls & FTZ/DAZ Subnormal Audit
    /// @{
    [[nodiscard]] uint32_t fpTrapMask() const noexcept;
    void setFpTrapMask(uint32_t trapMask, bool emitSignal = false);
    void recordFtzDazSample(int rankId,
                            const QString& contextLabel,
                            uint64_t statusRegValue,
                            core::hpc::CpuArch arch);
    void clearFtzDazSamples();
    [[nodiscard]] core::analyzers::FtzDazAuditReport ftzDazAuditReport() const {
        return m_lastFtzDazReport;
    }
    [[nodiscard]] QLabel* ftzDazBannerLabel() const noexcept { return m_ftzDazBanner; }
    void highlightFaultingSimdLane(const QString& regName, int laneIndex, const QString& reason = QString());
    /// @}

signals:
    /** @brief Emitted when a register value is edited in-place or via `Edit Register Value...`. */
    void registerEditRequested(int rankId, const QString& regName, const QString& newValue);

    /**
     * @brief Emitted when a register holding a valid memory pointer is activated.
     * @param address 64-bit target address.
     */
    void addressActivated(uint64_t address);

    /** @brief Emitted when the user invokes "Cast Address as Type..." on a register. */
    void castRegisterAsTypeRequested(const QString& regName, const QString& typeName, const QString& castExpr);

    /** @brief Emitted when the user invokes "Open in Memory View" on a register address. */
    void openMemoryAtAddressRequested(uint64_t address);

    /** @brief Emitted when the user chooses a typed `x/FMT` memory jump (`x/16gx`, `x/16fx`, `x/8gf`, `x/16i`, etc.). */
    void openTypedMemoryAtAddressRequested(uint64_t address, const QString& xFormat);

    /** @brief Emitted when the user triggers a one-click hardware address watchpoint (`write`/`read`/`readwrite`). */
    void setAddressWatchpointRequested(int rankId, uint64_t address, const QString& accessMode);

    /**
     * @brief Emitted when the user chooses "Open Register in Programmer's Calculator".
     * @param text Formatted hex/integer register value string.
     */
    void sendToCalculatorRequested(const QString& text);

    /**
     * @brief Emitted when the user toggles hardware FP exception traps (`FE_INVALID`, `FE_DIVBYZERO`, `FE_OVERFLOW`, `FE_UNDERFLOW`).
     */
    void fpTrapMaskChanged(int rankId, uint32_t trapMask);

public slots:
    /**
     * @brief Updates register table from rank state telemetry.
     * @param state The current RankState snapshot.
     */
    void updateRegisters(const gridlock::RankState& state);

    /**
     * @brief Updates register table from a JSON array of register values.
     * @param registers Array containing register objects or value strings.
     */
    void updateRegisters(const QJsonArray& registers);

    /**
     * @brief Updates register table from a key-value mapping.
     * @param registers Map of register names to hexadecimal value strings.
     */
    void updateRegisters(const QHash<QString, QString>& registers);

    /**
     * @brief Clears all register rows and cached mutation state so the panel is empty while idle.
     */
    void clearRegisters();

    /**
     * @brief Populates synthetic x86_64 preview registers strictly for explicit test fixtures.
     */
    void seedPreviewRegisters();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    /**
     * @brief Populates the QTableWidget with ordered name/value pairs.
     * @param orderedRegs List of register name and value pairs.
     * @param extraChangedRegs Optional set of lower-cased register names reported modified by MI.
     */
    void applyRegisterMap(const QList<std::pair<QString, QString>>& orderedRegs,
                          const QSet<QString>& extraChangedRegs = {});

    /**
     * @brief Hides non-matching register rows based on name, hex value, or decimal value.
     * @param filterText Search query from #registerSearchEdit.
     */
    void filterRegisters(const QString& filterText);

    /**
     * @brief Formats a raw register string into canonical hex format.
     * @param val Raw value string.
     * @return Canonical hexadecimal representation (e.g. "0x0000000000401120").
     */
    static QString normalizeRegValue(const QString& val);

    /**
     * @brief Maps standard x86 register index to its conventional name.
     * @param idx Numeric index.
     * @return Conventional register name.
     */
    static QString x86RegisterNameForIndex(int idx);
    void buildSimdTreeToolbarAndTabs(QWidget* layoutHost);
    void rebuildRegisterTree(const QList<std::pair<QString, QString>>& orderedRegs);
    void filterRegisterTree(const QString& filterText);
    void refreshAbiArgumentsTable();
    void updateAbiSectionHighlightStyle();
    void setAbiTableExpanded(bool expanded, bool fromUser = false);
    void updateResponsiveLayout();
    void updateResponsiveColumnWidths();
    void applyResponsiveControlMetrics();
    void syncRegisterChromeTheme();
    QString selectedGprRegisterName() const;
    bool parseRegisterAddress(const QString& regName, uint64_t* outAddr) const;

    /// Live filter input for matching register names and hex/decimal values.
    QLineEdit* m_searchEdit = nullptr;
    QLabel* m_archBadgeLabel = nullptr;
    QComboBox* m_laneFormatCombo = nullptr;
    QComboBox* m_opmaskCombo = nullptr;
    QTabWidget* m_viewTabs = nullptr;
    QSplitter* m_contentSplitter = nullptr;
    QTreeWidget* m_tree = nullptr;

    // Hardware FP trap checkboxes & FTZ/DAZ subnormal audit strip.
    QCheckBox* m_trapInvalidCheck = nullptr;
    QCheckBox* m_trapDivZeroCheck = nullptr;
    QCheckBox* m_trapOverflowCheck = nullptr;
    QCheckBox* m_trapUnderflowCheck = nullptr;
    QLabel* m_ftzDazBanner = nullptr;
    QHash<QString, core::analyzers::FtzDazContextSample> m_ftzDazSamples;
    core::analyzers::FtzDazAuditReport m_lastFtzDazReport;
    QString m_faultingSimdReg;
    int m_faultingSimdLane = -1;
    QString m_faultingSimdReason;
    void refreshFtzDazAuditBanner();

    /// System V AMD64 ABI entry-arguments section (auto-highlighted on stripped frames).
    QWidget* m_abiSection = nullptr;
    QWidget* m_abiHeaderBar = nullptr;
    QToolButton* m_abiToggleBtn = nullptr;
    QLabel* m_abiHeaderLabel = nullptr;
    QPushButton* m_castTypeBtn = nullptr;
    QTableWidget* m_abiTable = nullptr;
    bool m_abiHighlighted = false;
    bool m_abiExpanded = false;
    bool m_abiUserToggled = false;
    QString m_lastCastType = QStringLiteral("mfem::Vector");

    /// Monospace tabular register display widget.
    QTableWidget* m_table = nullptr;
    bool m_userResizedTreeCol0 = false;
    bool m_userResizedTableCol0 = false;
    bool m_adjustingColumns = false;
    QString m_widestTreeCol0Text;
    QString m_widestTreeCol1Text;
    QString m_widestTableCol0Text;
    QString m_widestTableCol1Text;

    /// Previous register snapshot used for delta/mutation comparison.
    QHash<QString, QString> m_previousRegisters;

    /// Current register state.
    QHash<QString, QString> m_currentRegisters;
    QList<std::pair<QString, QString>> m_lastOrderedRegs;
    QHash<QString, QByteArray> m_previousVectorBytes;
    QHash<QString, QByteArray> m_currentVectorBytes;
    QHash<QString, uint64_t> m_opmaskValues;
    QString m_activeOpmaskReg;
    core::hpc::CpuArch m_detectedArch = core::hpc::CpuArch::Unknown;
    core::hpc::CpuArch m_preferredArch = core::hpc::RegisterCatalog::hostDefaultArchitecture();
    core::hpc::SimdLaneFormat m_laneFormat = core::hpc::SimdLaneFormat::Float32;

    /// Set of register names whose values changed in the most recent update.
    QSet<QString> m_modifiedRegisters;

    int m_focusedRank = 0;
    bool m_updatingTable = false;
    QString m_lastInspectedFullValue;
};

}  // namespace gridlock::ui

