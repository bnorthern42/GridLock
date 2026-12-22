/**
 * @file MainWindowTypes.hpp
 * @brief Standalone enum and helper value types exposed or used by `MainWindow`.
 */

#pragma once

#include <QAction>
#include <QPointer>

#include <cstdint>
#include <functional>

namespace gridlock::ui {

/** @brief Strongly typed workstation layout perspectives. */
enum class WorkspacePerspective { Source, Debug, Binary };

/** @brief Deterministic central editor / disassembly view-mode state machine. */
enum class EditorViewMode : uint8_t {
    SourceOnly = 0,
    SplitSourceAsm = 1,
    AsmCfgOnly = 2,
    DecompilerOnly = 3,
    BinaryHex = 4,
};

/** @brief Binds a View-menu checkable QAction to its live visibility predicate. */
struct ViewMenuCheckBinding {
    QPointer<QAction> action;
    std::function<bool()> isChecked;
};

}  // namespace gridlock::ui
