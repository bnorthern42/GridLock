/**
 * @file StructLayoutDialog.hpp
 * @brief Interactive DWARF struct layout, alignment padding, and 64-byte cache-line inspector dialog.
 */

#pragma once

#include <cstdint>
#include <functional>

#include <QDialog>
#include <QString>
#include <QStringList>

#include "../../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"

class QCompleter;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStringListModel;
class QTableWidget;

namespace gridlock::ui {

/**
 * @brief Workstation dialog displaying struct byte offsets, padding holes, 64-byte cache lines, and packed preview.
 */
class StructLayoutDialog : public QDialog {
    Q_OBJECT
public:
    using BinaryPathProvider = std::function<QString()>;
    using AnalyzerFn = std::function<gridlock::core::hpc::StructLayoutReport(const QString&, const QString&)>;

    explicit StructLayoutDialog(QWidget* parent = nullptr);
    ~StructLayoutDialog() override = default;

    /** @brief Sets callback returning the active ELF binary path for `Inspect` queries. */
    void setBinaryPathProvider(BinaryPathProvider provider) { m_binaryProvider = std::move(provider); }

    /** @brief Overrides the DWARF analyzer backend (primarily for headless async tests). */
    void setAnalyzerForTesting(AnalyzerFn fn) { m_analyzerFn = std::move(fn); }

    /** @brief Populates case-insensitive type autocomplete suggestions on the Struct / Class input. */
    void setAvailableTypes(const QStringList& types);

    /** @brief Populates the inspector table and packed preview directly from a computed report. */
    void displayReport(const gridlock::core::hpc::StructLayoutReport& report);

    /** @brief Starts asynchronous DWARF struct inspection for @p structName without blocking the GUI thread. */
    bool inspectStruct(const QString& structName, const QString& binaryPath = QString());

    /** @brief Returns true while a background DWARF layout analysis task is in flight. */
    bool isInspecting() const { return m_isInspecting; }

    /** @brief Returns the active report currently displayed in the dialog. */
    const gridlock::core::hpc::StructLayoutReport& currentReport() const { return m_report; }

    /** @brief Re-applies active ThemeManager colors across the dialog, table, and preview. */
    Q_INVOKABLE void reloadStyle();

signals:
    /** @brief Emitted on the GUI thread when an async `inspectStruct()` call completes. */
    void inspectionFinished(bool valid);

private:
    void updateInspectButtonState();

    QLineEdit* m_structNameEdit = nullptr;
    QCompleter* m_typeCompleter = nullptr;
    QStringListModel* m_typeModel = nullptr;
    QPushButton* m_inspectBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;
    QLabel* m_summaryLabel = nullptr;
    QTableWidget* m_table = nullptr;
    QPlainTextEdit* m_packedPreview = nullptr;
    BinaryPathProvider m_binaryProvider;
    AnalyzerFn m_analyzerFn;
    uint64_t m_inspectGeneration = 0;
    bool m_isInspecting = false;
    gridlock::core::hpc::StructLayoutReport m_report;
};

}  // namespace gridlock::ui
