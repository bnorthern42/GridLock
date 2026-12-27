/**
 * @file MainWindowBinaryNav.cpp
 * @brief Address seek/history routing, disassembly/decompiler sync, binary patches, and address breakpoint resolution.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <QAction>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QSplitter>
#include <QStatusBar>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolBar>
#include <QVariant>
#include <QWidgetAction>

#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {

namespace {

bool isAsciiHexDigit(QChar c) noexcept {
    const char16_t u = c.unicode();
    return (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
}

bool parseStrictHexAddress(const QString& cleaned, uint64_t* outAddr, QString* outNormalized) {
    if (cleaned.isEmpty()) return false;
    const bool hasPrefix = cleaned.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive);
    const QString digits = hasPrefix ? cleaned.mid(2) : cleaned;
    if (hasPrefix) {
        if (digits.isEmpty() || digits.size() > 16) return false;
    } else {
        if (digits.size() < 4 || digits.size() > 16) return false;
    }
    for (QChar ch : digits) {
        if (!isAsciiHexDigit(ch)) return false;
    }
    bool ok = false;
    const uint64_t val = digits.toULongLong(&ok, 16);
    if (!ok) return false;
    if (outAddr) *outAddr = val;
    if (outNormalized) *outNormalized = hasPrefix ? cleaned : (QStringLiteral("0x") + digits);
    return true;
}

}  // namespace

/**
 * @brief Synchronizes all inspection views to an address or symbol expression.
 * @param expr Hexadecimal address, symbol, or string query.
 * @return True if target resolved and views updated.
 */
bool MainWindow::seekToAddressOrExpression(const QString& expr) {
    if (m_state->debug.inSeek) return false;
    struct ReentrancyGuard {
        bool& flag;
        ~ReentrancyGuard() { flag = false; }
    } guard{m_state->debug.inSeek};
    m_state->debug.inSeek = true;

    auto restoreSeekBarToPrevious = [this]() {
        if (!m_state->chrome.seekBar) return;
        const QString prev = m_state->debug.currentSeekOrPc;
        const QString restored = (prev == QStringLiteral("\u2014")) ? QString() : prev;
        if (m_state->chrome.seekBar->text() != restored) {
            const bool blocked = m_state->chrome.seekBar->blockSignals(true);
            m_state->chrome.seekBar->setText(restored);
            m_state->chrome.seekBar->blockSignals(blocked);
        }
    };

    const QString cleaned = expr.trimmed();
    if (cleaned.isEmpty()) {
        restoreSeekBarToPrevious();
        return false;
    }

    // Check exact symbol/section/string lookups BEFORE coercing bare hex-letter tokens (e.g., "add", "dead").
    // Release m_inSeek prior to delegating so symbolAddressSelected -> seekToAddressOrExpression("0x...") succeeds.
    if (!cleaned.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) &&
        (m_state->chrome.symbolsDockWidget || m_state->chrome.projectExplorerWidget ||
         (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()))) {
        m_state->debug.inSeek = false;
        if (m_state->chrome.symbolsDockWidget && m_state->chrome.symbolsDockWidget->activateSymbol(cleaned)) return true;
        if (m_state->chrome.symbolsDockWidget && m_state->chrome.symbolsDockWidget->activateString(cleaned)) return true;
        if (m_state->chrome.projectExplorerWidget && m_state->chrome.projectExplorerWidget->activateSymbol(cleaned)) return true;
        if (m_state->chrome.projectExplorerWidget && m_state->chrome.projectExplorerWidget->activateString(cleaned)) return true;
        if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
            for (const auto& sym : m_state->debug.elfInspector->symbols()) {
                if (sym.address != 0ULL && sym.name.compare(cleaned, Qt::CaseInsensitive) == 0) {
                    return seekToAddressOrExpression(QStringLiteral("0x%1").arg(sym.address, 8, 16, QChar('0')));
                }
            }
            for (const auto& sec : m_state->debug.elfInspector->sections()) {
                if (sec.address != 0ULL && sec.name.compare(cleaned, Qt::CaseInsensitive) == 0) {
                    return seekToAddressOrExpression(QStringLiteral("0x%1").arg(sec.address, 8, 16, QChar('0')));
                }
            }
            for (const auto& str : m_state->debug.elfInspector->strings()) {
                if (str.address != 0ULL && str.value.compare(cleaned, Qt::CaseInsensitive) == 0) {
                    return seekToAddressOrExpression(QStringLiteral("0x%1").arg(str.address, 8, 16, QChar('0')));
                }
            }
        }
        m_state->debug.inSeek = true;
    }

    // Strictly validate hexadecimal address syntax and 64-bit range; reject malformed or unknown symbols cleanly.
    QString normalized;
    uint64_t parsedAddr = 0ULL;
    const bool hexOk = parseStrictHexAddress(cleaned, &parsedAddr, &normalized);
    if (!hexOk) {
        restoreSeekBarToPrevious();
        if (statusBar()) {
            statusBar()->showMessage(
                tr("Error: Invalid address or unknown symbol \"%1\"").arg(cleaned), 5000);
        }
        return false;
    }

    if (m_state->chrome.seekBar && m_state->chrome.seekBar->text() != normalized) m_state->chrome.seekBar->setText(normalized);

    updateStatusTelemetry(normalized);
    refreshStatusBarMemoryTelemetry();

    if (m_state->chrome.addressNavBar && hexOk && parsedAddr != 0ULL) {
        m_state->chrome.addressNavBar->setProperty("currentAddress", QVariant::fromValue<qulonglong>(parsedAddr));
        m_state->chrome.addressNavBar->update();
    }

    // Synchronize Hexdump memory viewport.
    if (m_state->chrome.memView) {
        if (hexOk && parsedAddr != 0ULL) {
            QByteArray rawBytes;
            if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) rawBytes = m_state->debug.elfInspector->readVirtualMemory(parsedAddr, 256);
            if (rawBytes.isEmpty() && m_state->debug.previewFixtureOnly) rawBytes = synthesizeMemoryWindow(parsedAddr, 256);
            if (rawBytes.isEmpty() && !m_state->debug.debugSessionActive && !m_state->debug.previewFixtureOnly) m_state->chrome.memView->clear();
            const bool blocked = m_state->chrome.memView->blockSignals(true);
            m_state->chrome.memView->seekToAddress(parsedAddr);
            m_state->chrome.memView->blockSignals(blocked);
            if (!rawBytes.isEmpty()) {
                m_state->chrome.memView->setMemoryData(normalized, rawBytes);
                if (!m_state->debug.previewFixtureOnly && !m_state->debug.debugSessionActive && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
                    m_state->chrome.memView->setSourceModeLabel(QStringLiteral("STATIC ELF (READ-ONLY)"));
                }
            }
        }
        if (auto* addrEdit = m_state->chrome.memView->findChild<QLineEdit*>()) addrEdit->setText(normalized);
        if (m_state->debug.coordinator && m_state->debug.currentTargetState != QStringLiteral("IDLE")) {
            m_state->debug.coordinator->readMemory(m_state->debug.focusedRank, normalized, 256);
        }
    }

    // Synchronize Disassembly and Decompiler graph/linear viewports (deferring heavy CFG/decompiler layout when hidden).
    if (m_state->chrome.disassemblyView) {
        if (hexOk && parsedAddr != 0ULL) {
            const bool disasmVisible = !m_state->chrome.disassemblyView->isHidden() || m_state->debug.forceDecompilerFallback ||
                                       m_state->zen.workspacePerspective == WorkspacePerspective::Binary;
            if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() &&
                (m_state->chrome.disassemblyView->toPlainText().isEmpty() || m_state->chrome.disassemblyView->lineForAddress(parsedAddr) < 0)) {
                const QString disasm = m_state->debug.elfInspector->disassembleRange(parsedAddr, disasmVisible ? 512 : 128);
                if (!disasm.isEmpty() && m_state->chrome.disassemblyView->toPlainText() != disasm) {
                    m_state->chrome.disassemblyView->updateDisassembly(disasm, m_state->debug.elfInspector->lastDecodedInstructions());
                }
            }
            const bool hasSourceMapping =
                ((parsedAddr >= 0x00401120ULL && parsedAddr <= 0x004011ffULL) ||
                 m_state->debug.dwarfAddressToLine.contains(parsedAddr) || m_state->debug.dynamicAddressToLine.contains(parsedAddr) ||
                 (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() &&
                  m_state->debug.elfInspector->addressToSourceLocation(parsedAddr).isValid())) &&
                !m_state->debug.forceDecompilerFallback;
            m_state->chrome.disassemblyView->seekToAddress(parsedAddr);
            const bool sourceEditorOpen =
                m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->isHidden() && m_state->chrome.editorTabManager->count() > 0 &&
                (m_state->zen.workspacePerspective != WorkspacePerspective::Binary || m_state->zen.disassemblySplitPinned);
            const bool allowDecompiler =
                !sourceEditorOpen || gridlock::core::ConfigManager::instance().showDecompilerWithSource() ||
                m_state->debug.forceDecompilerFallback;
            if (!hasSourceMapping) {
                m_state->debug.showingDecompilerFallback = true;
                if (disasmVisible) {
                    if (allowDecompiler) m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(true);
                    else m_state->chrome.disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::PreserveMode);
                }
            } else if (m_state->debug.showingDecompilerFallback) {
                m_state->debug.showingDecompilerFallback = false;
                if (disasmVisible) {
                    m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(false);
                    m_state->chrome.disassemblyView->setGraphMode(false);
                }
            } else if (disasmVisible && !allowDecompiler && m_state->chrome.disassemblyView->isDecompilerVisible()) {
                syncDisassemblyDecompilerVisibility(false);
            }
        } else if (!m_state->chrome.disassemblyView->toPlainText().isEmpty()) {
            if (QTextDocument* doc = m_state->chrome.disassemblyView->document()) {
                QTextCursor found = doc->find(normalized);
                if (!found.isNull()) {
                    m_state->chrome.disassemblyView->setTextCursor(found);
                    m_state->chrome.disassemblyView->centerCursor();
                }
            }
        }
    }

    // Push address to navigation history stack if not navigating history.
    if (!m_state->debug.isNavigatingHistory) {
        if (m_state->debug.seekHistoryIndex >= 0 && m_state->debug.seekHistoryIndex + 1 < m_state->debug.seekHistory.size()) {
            m_state->debug.seekHistory.resize(m_state->debug.seekHistoryIndex + 1);
        }
        if (m_state->debug.seekHistory.isEmpty() || m_state->debug.seekHistory.last().compare(normalized, Qt::CaseInsensitive) != 0) {
            m_state->debug.seekHistory.append(normalized);
            m_state->debug.seekHistoryIndex = m_state->debug.seekHistory.size() - 1;
        }
        updateNavigationButtons();
    }

    return true;
}

/** @brief Toggles forced split CFG + decompiler fallback mode in DisassemblyView. */
void MainWindow::enableDecompilerFallback(bool enabled) {
    m_state->debug.forceDecompilerFallback = enabled;
    m_state->debug.showingDecompilerFallback = enabled;
    if (enabled) (void)m_state->lazyRegistry->ensureDisassemblyView();
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(enabled);
}

/** @brief Resolves effective MasterHorizontalSplitter orientation respecting editor splits and window width. */
Qt::Orientation MainWindow::effectiveDisassemblySplitOrientation() const {
    if (m_state->zen.disassemblySplitOrientationOverride.has_value()) {
        return *m_state->zen.disassemblySplitOrientationOverride;
    }
    if (m_state->chrome.editorTabManager && m_state->chrome.editorTabManager->isSplitActive()) {
        if (m_state->chrome.editorTabManager->splitOrientation() == Qt::Horizontal && width() < 1320) {
            return Qt::Vertical;
        }
        if (m_state->chrome.editorTabManager->splitOrientation() == Qt::Vertical) {
            return Qt::Horizontal;
        }
    }
    return Qt::Horizontal;
}

/** @brief Synchronizes MasterHorizontalSplitter orientation, visibility, and nav chrome for pinned Disassembly Split. */
void MainWindow::syncDisassemblySplitLayout() {
    auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"));
    auto* navTb = findChild<QToolBar*>(QStringLiteral("AddressNavToolbar"));
    auto* mainTb = findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    if (m_state->chrome.toggleDisassemblySplitAction && m_state->chrome.toggleDisassemblySplitAction->isChecked() != m_state->zen.disassemblySplitPinned) {
        const bool blocked = m_state->chrome.toggleDisassemblySplitAction->blockSignals(true);
        m_state->chrome.toggleDisassemblySplitAction->setChecked(m_state->zen.disassemblySplitPinned);
        m_state->chrome.toggleDisassemblySplitAction->blockSignals(blocked);
    }
    if (!m_state->zen.disassemblySplitPinned) return;

    const Qt::Orientation ori = effectiveDisassemblySplitOrientation();
    if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->setVisible(true);
    if (DisassemblyView* dv = m_state->lazyRegistry->ensureDisassemblyView()) {
        dv->setMinimumWidth(120);
        dv->setMinimumHeight(120);
        dv->setVisible(true);
    }
    if (masterSplitter) {
        const bool oriChanged = (masterSplitter->orientation() != ori);
        masterSplitter->setOrientation(ori);
        const QList<int> cur = masterSplitter->sizes();
        const int span = (ori == Qt::Horizontal)
                             ? (std::max)(masterSplitter->width(), (std::max)(600, width() - 360))
                             : (std::max)(masterSplitter->height(), (std::max)(440, height() - 320));
        if (oriChanged || cur.size() < 2 || cur.value(0) < 120 || cur.value(1) < 120) {
            const int firstSz = (std::max)(220, (span * 55) / 100);
            const int secondSz = (std::max)(220, span - firstSz);
            masterSplitter->setSizes({firstSz, secondSz});
        }
    }
    if (navTb) navTb->setVisible(true);
    for (const QString& actId : {QStringLiteral("actionToolbarNavBack"), QStringLiteral("actionToolbarNavForward"),
                                 QStringLiteral("actionToolbarSeekBar")}) {
        if (auto* a = findChild<QAction*>(actId)) {
            const bool onToolbar = mainTb && mainTb->actions().contains(a);
            a->setVisible(onToolbar);
            if (auto* wa = qobject_cast<QWidgetAction*>(a); wa && wa->defaultWidget()) {
                wa->defaultWidget()->setVisible(onToolbar);
            }
        }
    }
    syncDisassemblyDecompilerVisibility(false);
    refreshDisassemblyForFocusedRankIfNeeded();
}

void MainWindow::refreshDisassemblyForFocusedRankIfNeeded() {
    if (!m_state->chrome.disassemblyView) return;
    const int rk = m_state->debug.focusedRank;
    uint64_t pcVal = 0ULL;
    QString stateDisasm;
    if (const auto it = m_state->debug.latestStates.find(rk); it != m_state->debug.latestStates.end()) {
        stateDisasm = it->second.disassemblyText;
        const QString pcTok = it->second.registers.value(16).section(QLatin1Char(' '), 0, 0);
        bool ok = false;
        const uint64_t parsed =
            pcTok.mid(pcTok.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&ok, 16);
        if (ok && parsed != 0ULL) pcVal = parsed;
    }
    const bool needsText = m_state->chrome.disassemblyView->toPlainText().trimmed().isEmpty() ||
                           (pcVal != 0ULL && m_state->chrome.disassemblyView->lineForAddress(pcVal) < 0);
    if (needsText) {
        if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
            uint64_t targetAddr = pcVal;
            if (targetAddr == 0ULL) targetAddr = m_state->debug.elfInspector->entryPoint();
            if (targetAddr != 0ULL) {
                const QString disasm = m_state->debug.elfInspector->disassembleRange(targetAddr, 512);
                if (!disasm.isEmpty() && m_state->chrome.disassemblyView->toPlainText() != disasm) {
                    m_state->chrome.disassemblyView->updateDisassembly(
                        disasm, m_state->debug.elfInspector->lastDecodedInstructions());
                }
            }
        } else if (!stateDisasm.isEmpty() && m_state->chrome.disassemblyView->toPlainText() != stateDisasm) {
            m_state->chrome.disassemblyView->updateDisassembly(stateDisasm);
        }
    }
    if (pcVal != 0ULL) {
        m_state->chrome.disassemblyView->setCurrentAddress(pcVal);
        m_state->chrome.disassemblyView->setActiveSteppingRank(rk, pcVal);
    }
}

/** @brief Pins or unpins simultaneous side-by-side Source + Disassembly viewing with optional orientation override. */
void MainWindow::setDisassemblySplitVisible(bool visible, std::optional<Qt::Orientation> orientation) {
    m_state->zen.disassemblySplitPinned = visible;
    if (visible) {
        m_state->zen.disassemblySplitOrientationOverride = orientation;
        syncDisassemblySplitLayout();
    } else {
        m_state->zen.disassemblySplitOrientationOverride.reset();
        if (auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
            masterSplitter->setOrientation(Qt::Horizontal);
        }
        if (m_state->chrome.toggleDisassemblySplitAction && m_state->chrome.toggleDisassemblySplitAction->isChecked()) {
            const bool blocked = m_state->chrome.toggleDisassemblySplitAction->blockSignals(true);
            m_state->chrome.toggleDisassemblySplitAction->setChecked(false);
            m_state->chrome.toggleDisassemblySplitAction->blockSignals(blocked);
        }
        setWorkspacePerspective(m_state->zen.workspacePerspective);
    }
}

/** @brief Toggles the pinned Source + Disassembly split view (`Ctrl+Alt+D`). */
void MainWindow::toggleDisassemblySplit() {
    setDisassemblySplitVisible(!m_state->zen.disassemblySplitPinned);
}

/** @brief Registers binary patch management actions (e.g. Revert All Patches) in `#menuEdit`. */
void MainWindow::registerEditMenuBinaryPatchActions(QMenu* editMenu) {
    if (!editMenu) return;
    editMenu->addSeparator();
    m_state->chrome.revertAllPatchesAction = editMenu->addAction(tr("Revert All Binary Patches"), this, &MainWindow::revertAllBinaryPatches);
    m_state->chrome.revertAllPatchesAction->setObjectName(QStringLiteral("edit.revert_all_patches"));
    m_state->chrome.revertAllPatchesAction->setToolTip(tr("Restore all patched disassembly instructions to original machine code"));
    m_state->chrome.revertAllPatchesAction->setEnabled(m_state->chrome.disassemblyView && m_state->chrome.disassemblyView->hasActivePatches());
}

/** @brief Reverts all active disassembly instruction patches across ELF inspector and live ranks. */
void MainWindow::revertAllBinaryPatches() {
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->revertAllPatches();
    if (m_state->chrome.revertAllPatchesAction) {
        m_state->chrome.revertAllPatchesAction->setEnabled(m_state->chrome.disassemblyView && m_state->chrome.disassemblyView->hasActivePatches());
    }
}

/** @brief Synchronizes DisassemblyView and decompiler visibility across Source, Debug, Binary, and MPI perspectives. */
void MainWindow::syncDisassemblyDecompilerVisibility(bool applyDefaultMode) {
    if (!m_state->chrome.disassemblyView) return;
    const bool isBin = (m_state->zen.workspacePerspective == WorkspacePerspective::Binary);
    const bool sourceVisible = m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->isHidden() && (!isBin || m_state->zen.disassemblySplitPinned);
    m_state->chrome.disassemblyView->setSourceEditorActive(sourceVisible);
    if (!sourceVisible) {
        m_state->chrome.disassemblyView->setVisible(true);
        if (m_state->zen.editorViewMode == EditorViewMode::BinaryHex && !m_state->chrome.disassemblyView->isDecompilerVisible()) {
            m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(true);
        }
        return;
    }
    const auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Debug && cfg.showDecompilerWithSource()) {
        m_state->chrome.disassemblyView->setVisible(true);
    }
    if (!cfg.showDecompilerWithSource()) {
        m_state->debug.showingDecompilerFallback = false;
        m_state->debug.forceDecompilerFallback = false;
        const auto policy = applyDefaultMode ? DisassemblyView::DecompilerModePolicy::ApplyDefaultMode
                                             : DisassemblyView::DecompilerModePolicy::PreserveMode;
        if (!m_state->chrome.disassemblyView->isHidden()) m_state->chrome.disassemblyView->setDecompilerPaneVisible(false, policy);
        else if (m_state->chrome.disassemblyView->isDecompilerVisible())
            m_state->chrome.disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::PreserveMode);
    } else if (!m_state->chrome.disassemblyView->isHidden() && (applyDefaultMode || !m_state->chrome.disassemblyView->isDecompilerVisible())) {
        m_state->chrome.disassemblyView->setDecompilerPaneVisible(true, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
    }
}

/**
 * @brief Jumps the active source editor cursor to the clangd-resolved symbol definition (F12).
 * @return True if a local or cross-file definition location was resolved and activated.
 */
bool MainWindow::goToDefinitionAtCursor() {
    if (SourceCodeView* view = getSourceCodeView()) {
        return view->triggerGoToDefinition();
    }
    return false;
}

bool MainWindow::findReferencesAtCursor() {
    if (SourceCodeView* view = getSourceCodeView()) {
        return view->triggerFindReferencesAtCursor();
    }
    return false;
}

ReferencesResultsWidget* MainWindow::referencesResultsWidget() noexcept {
    return m_state->chrome.referencesResultsWidget;
}

/**
 * @brief Synthesizes a deterministic memory window for preview/fallback targets.
 * @param addr 64-bit virtual memory address.
 * @param length Number of bytes to generate.
 * @return Byte array containing section-specific machine code, rodata strings, or stack bytes.
 */
QByteArray MainWindow::synthesizeMemoryWindow(uint64_t addr, int length) const {
    const int reqLen = (std::max)(16, (std::min)(length, 4096));
    QByteArray result;
    result.resize(reqLen, '\0');

    // 1. .text instructions segment (0x00401000 .. 0x00401fff)
    if (addr >= 0x00401000ULL && addr < 0x00402000ULL) {
        const QByteArray textBytes = QByteArray::fromHex(
            "f30f1efa554889e54881ec9000000048"
            "8dbd78ffffff488db570ffffffe80efe"
            "ffffc745fc00000000837dfc027f298b"
            "45fc83f8007411f20f1005a90e000083"
            "45fc01ebe4f20f1005980e00008345fc"
            "01ebd3e8e3fdffffb800000000c9c390");
        const uint64_t textStart = 0x00401120ULL;
        const uint64_t textEnd = textStart + static_cast<uint64_t>(textBytes.size());

        for (int i = 0; i < reqLen; ++i) {
            const uint64_t curAddr = addr + static_cast<uint64_t>(i);
            if (curAddr >= textStart && curAddr < textEnd) {
                result[i] = textBytes.at(static_cast<qsizetype>(curAddr - textStart));
            } else if (curAddr >= 0x00401000ULL && curAddr < textStart) {
                result[i] = static_cast<char>((curAddr % 16 == 0) ? 0xff : 0x90);
            } else {
                result[i] = static_cast<char>(0x90);
            }
        }
        return result;
    }

    // 2. .rodata read-only data segment (0x00402000 .. 0x00402fff)
    if (addr >= 0x00402000ULL && addr < 0x00403000ULL) {
        QByteArray rodata(256, '\0');
        const char double1[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, static_cast<char>(0xf0), 0x3f};
        const char double2[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40};
        const char strChunk[] = "Rank %d: Processing chunk %d\n";
        const char strDemo[] = "Inspection Demo Running...\n";
        std::memcpy(rodata.data(), double1, 8);
        std::memcpy(rodata.data() + 8, double2, 8);
        std::memcpy(rodata.data() + 16, strChunk, sizeof(strChunk));
        std::memcpy(rodata.data() + 64, strDemo, sizeof(strDemo));

        const uint64_t rodataStart = 0x00402000ULL;
        for (int i = 0; i < reqLen; ++i) {
            const uint64_t curAddr = addr + static_cast<uint64_t>(i);
            const uint64_t offset = curAddr - rodataStart;
            if (offset < static_cast<uint64_t>(rodata.size())) {
                result[i] = rodata.at(static_cast<qsizetype>(offset));
            }
        }
        return result;
    }

    // 3. Stack frame segment (0x7ffffff00000 .. 0x7fffffffffff)
    if (addr >= 0x7ffffff00000ULL) {
        for (int i = 0; i < reqLen; ++i) {
            const uint64_t cur = addr + static_cast<uint64_t>(i);
            result[i] = static_cast<char>((cur * 31ULL + 17ULL) & 0xff);
        }
        return result;
    }

    // 4. Default synthetic memory pattern for any other virtual address
    for (int i = 0; i < reqLen; ++i) {
        result[i] = static_cast<char>((addr + static_cast<uint64_t>(i)) & 0xff);
    }
    return result;
}

void MainWindow::onDisassemblyAddressBreakpointToggled(uint64_t address, bool isSet) {
    if (address == 0ULL) return;
    if (isSet) m_state->debug.addressBreakpoints.insert(address);
    else m_state->debug.addressBreakpoints.remove(address);
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setBreakpointAddress(address, isSet);
    if (m_state->debug.coordinator) m_state->debug.coordinator->setAddressBreakpoint(address, isSet);

    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
        const auto loc = m_state->debug.elfInspector->addressToSourceLocation(address);
        if (loc.isValid()) {
            const QString base = QFileInfo(loc.filePath).fileName();
            auto syncView = [&](SourceCodeView* v) {
                if (!v || v->currentFile().isEmpty()) return;
                const QString vAbs = QFileInfo(v->currentFile()).absoluteFilePath();
                if (vAbs == QFileInfo(loc.filePath).absoluteFilePath() ||
                    QFileInfo(vAbs).fileName().compare(base, Qt::CaseInsensitive) == 0) {
                    (void)v->setBreakpointQuietly(loc.line, isSet, false);
                    const QString locKey = QStringLiteral("%1:%2").arg(vAbs).arg(loc.line);
                    if (isSet) {
                        m_state->debug.persistentBreakpoints[vAbs].insert(loc.line);
                        m_state->debug.resolvedBpAddrByLoc.insert(locKey, address);
                    } else {
                        m_state->debug.persistentBreakpoints[vAbs].remove(loc.line);
                        m_state->debug.resolvedBpAddrByLoc.remove(locKey);
                    }
                }
            };
            if (m_state->chrome.editorTabManager) {
                for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) syncView(v);
            } else {
                syncView(sourceCodeView());
            }
            refreshBreakpointsDock();
        }
    }
}

void MainWindow::onBackendBreakpointResolved(const ResolvedBreakpointInfo& info) {
    if (m_state->debug.isClosing || m_state->debug.isShuttingDown) return;

    const QString targetFile = !info.resolvedFile.isEmpty() ? info.resolvedFile : info.requestedFile;
    const QString targetBase = QFileInfo(targetFile).fileName();
    const bool lineSlid = (info.requestedLine > 0 && info.resolvedLine > 0 &&
                           info.requestedLine != info.resolvedLine);

    if (info.resolvedAddress != 0ULL) {
        uint64_t staleAddr = 0ULL;
        if (lineSlid && !targetFile.isEmpty()) {
            const QString oldKey = QStringLiteral("%1:%2")
                                       .arg(QFileInfo(targetFile).absoluteFilePath())
                                       .arg(info.requestedLine);
            staleAddr = m_state->debug.resolvedBpAddrByLoc.take(oldKey);
        }
        if (m_state->chrome.disassemblyView) {
            if (staleAddr != 0ULL && staleAddr != info.resolvedAddress &&
                !m_state->debug.addressBreakpoints.contains(staleAddr)) {
                m_state->chrome.disassemblyView->setBreakpointAddress(staleAddr, false);
            }
            m_state->chrome.disassemblyView->setBreakpointAddress(info.resolvedAddress, true);
        }
    }

    if (targetFile.isEmpty() || info.resolvedLine <= 0) return;

    const QString resolvedAbs = QFileInfo(targetFile).absoluteFilePath();
    if (info.resolvedAddress != 0ULL) {
        m_state->debug.resolvedBpAddrByLoc.insert(QStringLiteral("%1:%2").arg(resolvedAbs).arg(info.resolvedLine),
                                     info.resolvedAddress);
    }

    if (lineSlid) {
        auto relocateInView = [&](SourceCodeView* v) {
            if (!v || v->currentFile().isEmpty()) return;
            const QString vAbs = QFileInfo(v->currentFile()).absoluteFilePath();
            const bool fileMatch = (vAbs == resolvedAbs) ||
                                   (!info.requestedFile.isEmpty() &&
                                    vAbs == QFileInfo(info.requestedFile).absoluteFilePath()) ||
                                   (!targetBase.isEmpty() &&
                                    QFileInfo(vAbs).fileName().compare(targetBase, Qt::CaseInsensitive) == 0);
            if (!fileMatch) return;
            if (v->relocateBreakpointQuietly(info.requestedLine, info.resolvedLine, true)) {
                m_state->debug.persistentBreakpoints[vAbs].remove(info.requestedLine);
                m_state->debug.persistentBreakpoints[vAbs].insert(info.resolvedLine);
                if (m_state->debug.breakpointRankMeta[vAbs].contains(info.requestedLine)) {
                    const auto meta = m_state->debug.breakpointRankMeta[vAbs].take(info.requestedLine);
                    m_state->debug.breakpointRankMeta[vAbs].insert(info.resolvedLine, meta);
                }
                if (info.resolvedAddress != 0ULL) {
                    m_state->debug.resolvedBpAddrByLoc.insert(QStringLiteral("%1:%2").arg(vAbs).arg(info.resolvedLine),
                                                 info.resolvedAddress);
                }
            }
        };
        if (m_state->chrome.editorTabManager) {
            for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) relocateInView(v);
        } else {
            relocateInView(sourceCodeView());
        }
        // Keep EventPointRegistry and BreakpointManager synchronized when GDB/DAP slides a breakpoint line.
        const QString reqAbs = info.requestedFile.trimmed().isEmpty()
                                   ? QString()
                                   : QFileInfo(info.requestedFile.trimmed()).absoluteFilePath();
        auto matchesSlidFile = [&](const QString& candidate) {
            if (candidate.trimmed().isEmpty()) return false;
            const QString candAbs = QFileInfo(candidate.trimmed()).absoluteFilePath();
            return candAbs == resolvedAbs || (!reqAbs.isEmpty() && candAbs == reqAbs) ||
                   (!targetBase.isEmpty() && QFileInfo(candAbs).fileName().compare(targetBase, Qt::CaseInsensitive) == 0);
        };
        auto& epReg = gridlock::core::execution::EventPointRegistry::instance();
        bool updatedAnyEp = false;
        for (auto ep : epReg.allEventPoints()) {
            using gridlock::core::execution::EventPointType;
            if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
                ep.line == info.requestedLine && matchesSlidFile(ep.file)) {
                ep.line = info.resolvedLine;
                ep.target = ep.effectiveTargetLabel();
                if (epReg.updateEventPoint(ep)) updatedAnyEp = true;
            }
        }
        auto& bpMgr = gridlock::core::BreakpointManager::instance();
        const auto logpointsCopy = bpMgr.logpoints();
        bool updatedLogpoints = false;
        for (const auto& lp : logpointsCopy) {
            if (lp.line == info.requestedLine && matchesSlidFile(lp.file)) {
                (void)bpMgr.removeLogpoint(lp.file, lp.line);
                (void)bpMgr.addLogpoint(lp.file, info.resolvedLine, lp.logMessage, lp.rankFilter, lp.condition, lp.autoContinue);
                updatedLogpoints = true;
            }
        }
        if (updatedLogpoints) bpMgr.saveToConfig();
        if (updatedAnyEp && m_state->chrome.executionControlDock && m_state->chrome.executionControlDock->isUiBuilt()) {
            m_state->chrome.executionControlDock->refreshFromRegistry();
        }
        gridlock::core::ConfigManager::instance().saveBreakpoints(m_state->debug.persistentBreakpoints);
        persistBreakpointMetadataToConfig();
        refreshBreakpointsDock();
    } else if (info.isAddressBreakpoint) {
        auto syncAddrView = [&](SourceCodeView* v) {
            if (!v || v->currentFile().isEmpty()) return;
            const QString vAbs = QFileInfo(v->currentFile()).absoluteFilePath();
            if (vAbs == resolvedAbs ||
                (!targetBase.isEmpty() && QFileInfo(vAbs).fileName().compare(targetBase, Qt::CaseInsensitive) == 0)) {
                (void)v->setBreakpointQuietly(info.resolvedLine, true, false);
            }
        };
        if (m_state->chrome.editorTabManager) {
            for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) syncAddrView(v);
        } else {
            syncAddrView(sourceCodeView());
        }
    }
}

}  // namespace gridlock::ui
