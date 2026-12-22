/**
 * @file MainWindowBinaryNav.cpp
 * @brief Address seek/history routing, disassembly/decompiler sync, binary patches, and address breakpoint resolution.
 */

#include "MainWindow.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <QAction>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QSplitter>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolBar>
#include <QVariant>
#include <QWidgetAction>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {

/**
 * @brief Synchronizes all inspection views to an address or symbol expression.
 * @param expr Hexadecimal address, symbol, or string query.
 * @return True if target resolved and views updated.
 */
bool MainWindow::seekToAddressOrExpression(const QString& expr) {
    if (m_inSeek) return false;
    struct ReentrancyGuard {
        bool& flag;
        ~ReentrancyGuard() { flag = false; }
    } guard{m_inSeek};
    m_inSeek = true;

    const QString cleaned = expr.trimmed();
    if (cleaned.isEmpty()) return false;

    // Check exact symbol/string table lookups BEFORE coercing bare hex-letter tokens (e.g., "add", "dead").
    // Release m_inSeek prior to delegating so symbolAddressSelected -> seekToAddressOrExpression("0x...") succeeds.
    if (!cleaned.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) && (m_symbolsDockWidget || m_projectExplorerWidget)) {
        m_inSeek = false;
        if (m_symbolsDockWidget && m_symbolsDockWidget->activateSymbol(cleaned)) return true;
        if (m_symbolsDockWidget && m_symbolsDockWidget->activateString(cleaned)) return true;
        if (m_projectExplorerWidget && m_projectExplorerWidget->activateSymbol(cleaned)) return true;
        if (m_projectExplorerWidget && m_projectExplorerWidget->activateString(cleaned)) return true;
        m_inSeek = true;
    }

    // Auto-prefix hexadecimal values missing the "0x" notation.
    QString normalized = cleaned;
    bool isHexWithoutPrefix = false;
    if (!normalized.startsWith("0x", Qt::CaseInsensitive)) {
        (void)normalized.toULongLong(&isHexWithoutPrefix, 16);
        if (isHexWithoutPrefix && normalized.size() >= 4) {
            normalized = QStringLiteral("0x") + normalized;
        }
    }

    bool hexOk = false;
    QString hexPart = normalized;
    if (hexPart.startsWith("0x", Qt::CaseInsensitive)) hexPart = hexPart.mid(2);
    const uint64_t parsedAddr = hexPart.toULongLong(&hexOk, 16);

    if (m_seekBar && m_seekBar->text() != normalized) m_seekBar->setText(normalized);

    updateStatusTelemetry(normalized);
    refreshStatusBarMemoryTelemetry();

    if (m_addressNavBar && hexOk && parsedAddr != 0ULL) {
        m_addressNavBar->setProperty("currentAddress", QVariant::fromValue<qulonglong>(parsedAddr));
        m_addressNavBar->update();
    }

    // Synchronize Hexdump memory viewport.
    if (m_memView) {
        if (hexOk && parsedAddr != 0ULL) {
            QByteArray rawBytes;
            if (m_elfInspector && m_elfInspector->isValid()) rawBytes = m_elfInspector->readVirtualMemory(parsedAddr, 256);
            if (rawBytes.isEmpty() && m_previewFixtureOnly) rawBytes = synthesizeMemoryWindow(parsedAddr, 256);
            if (rawBytes.isEmpty() && !m_debugSessionActive && !m_previewFixtureOnly) m_memView->clear();
            const bool blocked = m_memView->blockSignals(true);
            m_memView->seekToAddress(parsedAddr);
            m_memView->blockSignals(blocked);
            if (!rawBytes.isEmpty()) {
                m_memView->setMemoryData(normalized, rawBytes);
                if (!m_previewFixtureOnly && !m_debugSessionActive && m_elfInspector && m_elfInspector->isValid()) {
                    m_memView->setSourceModeLabel(QStringLiteral("STATIC ELF (READ-ONLY)"));
                }
            }
        }
        if (auto* addrEdit = m_memView->findChild<QLineEdit*>()) addrEdit->setText(normalized);
        if (m_coordinator && m_currentTargetState != QStringLiteral("IDLE")) {
            m_coordinator->readMemory(m_focusedRank, normalized, 256);
        }
    }

    // Synchronize Disassembly and Decompiler graph/linear viewports (deferring heavy CFG/decompiler layout when hidden).
    if (m_disassemblyView) {
        if (hexOk && parsedAddr != 0ULL) {
            const bool disasmVisible = !m_disassemblyView->isHidden() || m_forceDecompilerFallback ||
                                       m_workspacePerspective == WorkspacePerspective::Binary;
            if (m_elfInspector && m_elfInspector->isValid() &&
                (m_disassemblyView->toPlainText().isEmpty() || m_disassemblyView->lineForAddress(parsedAddr) < 0)) {
                const QString disasm = m_elfInspector->disassembleRange(parsedAddr, disasmVisible ? 512 : 128);
                if (!disasm.isEmpty() && m_disassemblyView->toPlainText() != disasm) {
                    m_disassemblyView->updateDisassembly(disasm, m_elfInspector->lastDecodedInstructions());
                }
            }
            const bool hasSourceMapping =
                ((parsedAddr >= 0x00401120ULL && parsedAddr <= 0x004011ffULL) ||
                 m_dwarfAddressToLine.contains(parsedAddr) || m_dynamicAddressToLine.contains(parsedAddr) ||
                 (m_elfInspector && m_elfInspector->isValid() &&
                  m_elfInspector->addressToSourceLocation(parsedAddr).isValid())) &&
                !m_forceDecompilerFallback;
            m_disassemblyView->seekToAddress(parsedAddr);
            const bool sourceEditorOpen =
                m_editorTabManager && !m_editorTabManager->isHidden() && m_editorTabManager->count() > 0 &&
                (m_workspacePerspective != WorkspacePerspective::Binary || m_disassemblySplitPinned);
            const bool allowDecompiler =
                !sourceEditorOpen || gridlock::core::ConfigManager::instance().showDecompilerWithSource() ||
                m_forceDecompilerFallback;
            if (!hasSourceMapping) {
                m_showingDecompilerFallback = true;
                if (disasmVisible) {
                    if (allowDecompiler) m_disassemblyView->setSplitGraphDecompilerMode(true);
                    else m_disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::PreserveMode);
                }
            } else if (m_showingDecompilerFallback) {
                m_showingDecompilerFallback = false;
                if (disasmVisible) {
                    m_disassemblyView->setSplitGraphDecompilerMode(false);
                    m_disassemblyView->setGraphMode(false);
                }
            } else if (disasmVisible && !allowDecompiler && m_disassemblyView->isDecompilerVisible()) {
                syncDisassemblyDecompilerVisibility(false);
            }
        } else if (!m_disassemblyView->toPlainText().isEmpty()) {
            if (QTextDocument* doc = m_disassemblyView->document()) {
                QTextCursor found = doc->find(normalized);
                if (!found.isNull()) {
                    m_disassemblyView->setTextCursor(found);
                    m_disassemblyView->centerCursor();
                }
            }
        }
    }

    // Push address to navigation history stack if not navigating history.
    if (!m_isNavigatingHistory) {
        if (m_seekHistoryIndex >= 0 && m_seekHistoryIndex + 1 < m_seekHistory.size()) {
            m_seekHistory.resize(m_seekHistoryIndex + 1);
        }
        if (m_seekHistory.isEmpty() || m_seekHistory.last().compare(normalized, Qt::CaseInsensitive) != 0) {
            m_seekHistory.append(normalized);
            m_seekHistoryIndex = m_seekHistory.size() - 1;
        }
        updateNavigationButtons();
    }

    return true;
}

/** @brief Toggles forced split CFG + decompiler fallback mode in DisassemblyView. */
void MainWindow::enableDecompilerFallback(bool enabled) {
    m_forceDecompilerFallback = enabled;
    m_showingDecompilerFallback = enabled;
    if (enabled) (void)ensureDisassemblyView();
    if (m_disassemblyView) m_disassemblyView->setSplitGraphDecompilerMode(enabled);
}

/** @brief Resolves effective MasterHorizontalSplitter orientation respecting editor splits and window width. */
Qt::Orientation MainWindow::effectiveDisassemblySplitOrientation() const {
    if (m_disassemblySplitOrientationOverride.has_value()) {
        return *m_disassemblySplitOrientationOverride;
    }
    if (m_editorTabManager && m_editorTabManager->isSplitActive()) {
        if (m_editorTabManager->splitOrientation() == Qt::Horizontal && width() < 1320) {
            return Qt::Vertical;
        }
        if (m_editorTabManager->splitOrientation() == Qt::Vertical) {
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
    if (m_toggleDisassemblySplitAction && m_toggleDisassemblySplitAction->isChecked() != m_disassemblySplitPinned) {
        const bool blocked = m_toggleDisassemblySplitAction->blockSignals(true);
        m_toggleDisassemblySplitAction->setChecked(m_disassemblySplitPinned);
        m_toggleDisassemblySplitAction->blockSignals(blocked);
    }
    if (!m_disassemblySplitPinned) return;

    const Qt::Orientation ori = effectiveDisassemblySplitOrientation();
    if (m_editorTabManager) m_editorTabManager->setVisible(true);
    if (DisassemblyView* dv = ensureDisassemblyView()) {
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
}

/** @brief Pins or unpins simultaneous side-by-side Source + Disassembly viewing with optional orientation override. */
void MainWindow::setDisassemblySplitVisible(bool visible, std::optional<Qt::Orientation> orientation) {
    m_disassemblySplitPinned = visible;
    if (visible) {
        m_disassemblySplitOrientationOverride = orientation;
        syncDisassemblySplitLayout();
    } else {
        m_disassemblySplitOrientationOverride.reset();
        if (auto* masterSplitter = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
            masterSplitter->setOrientation(Qt::Horizontal);
        }
        if (m_toggleDisassemblySplitAction && m_toggleDisassemblySplitAction->isChecked()) {
            const bool blocked = m_toggleDisassemblySplitAction->blockSignals(true);
            m_toggleDisassemblySplitAction->setChecked(false);
            m_toggleDisassemblySplitAction->blockSignals(blocked);
        }
        setWorkspacePerspective(m_workspacePerspective);
    }
}

/** @brief Toggles the pinned Source + Disassembly split view (`Ctrl+Alt+D`). */
void MainWindow::toggleDisassemblySplit() {
    setDisassemblySplitVisible(!m_disassemblySplitPinned);
}

/** @brief Registers binary patch management actions (e.g. Revert All Patches) in `#menuEdit`. */
void MainWindow::registerEditMenuBinaryPatchActions(QMenu* editMenu) {
    if (!editMenu) return;
    editMenu->addSeparator();
    m_revertAllPatchesAction = editMenu->addAction(tr("Revert All Binary Patches"), this, &MainWindow::revertAllBinaryPatches);
    m_revertAllPatchesAction->setObjectName(QStringLiteral("edit.revert_all_patches"));
    m_revertAllPatchesAction->setToolTip(tr("Restore all patched disassembly instructions to original machine code"));
    m_revertAllPatchesAction->setEnabled(m_disassemblyView && m_disassemblyView->hasActivePatches());
}

/** @brief Reverts all active disassembly instruction patches across ELF inspector and live ranks. */
void MainWindow::revertAllBinaryPatches() {
    if (m_disassemblyView) m_disassemblyView->revertAllPatches();
    if (m_revertAllPatchesAction) {
        m_revertAllPatchesAction->setEnabled(m_disassemblyView && m_disassemblyView->hasActivePatches());
    }
}

/** @brief Synchronizes DisassemblyView and decompiler visibility across Source, Debug, Binary, and MPI perspectives. */
void MainWindow::syncDisassemblyDecompilerVisibility(bool applyDefaultMode) {
    if (!m_disassemblyView) return;
    const bool isBin = (m_workspacePerspective == WorkspacePerspective::Binary);
    const bool sourceVisible = m_editorTabManager && !m_editorTabManager->isHidden() && (!isBin || m_disassemblySplitPinned);
    m_disassemblyView->setSourceEditorActive(sourceVisible);
    if (!sourceVisible) {
        m_disassemblyView->setVisible(true);
        if (m_editorViewMode == EditorViewMode::BinaryHex && !m_disassemblyView->isDecompilerVisible()) {
            m_disassemblyView->setSplitGraphDecompilerMode(true);
        }
        return;
    }
    const auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_workspacePerspective == WorkspacePerspective::Debug && cfg.showDecompilerWithSource()) {
        m_disassemblyView->setVisible(true);
    }
    if (!cfg.showDecompilerWithSource()) {
        m_showingDecompilerFallback = false;
        m_forceDecompilerFallback = false;
        const auto policy = applyDefaultMode ? DisassemblyView::DecompilerModePolicy::ApplyDefaultMode
                                             : DisassemblyView::DecompilerModePolicy::PreserveMode;
        if (!m_disassemblyView->isHidden()) m_disassemblyView->setDecompilerPaneVisible(false, policy);
        else if (m_disassemblyView->isDecompilerVisible())
            m_disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::PreserveMode);
    } else if (!m_disassemblyView->isHidden() && (applyDefaultMode || !m_disassemblyView->isDecompilerVisible())) {
        m_disassemblyView->setDecompilerPaneVisible(true, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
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
    if (isSet) m_addressBreakpoints.insert(address);
    else m_addressBreakpoints.remove(address);
    if (m_disassemblyView) m_disassemblyView->setBreakpointAddress(address, isSet);
    if (m_coordinator) m_coordinator->setAddressBreakpoint(address, isSet);

    if (m_elfInspector && m_elfInspector->isValid()) {
        const auto loc = m_elfInspector->addressToSourceLocation(address);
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
                        m_persistentBreakpoints[vAbs].insert(loc.line);
                        m_resolvedBpAddrByLoc.insert(locKey, address);
                    } else {
                        m_persistentBreakpoints[vAbs].remove(loc.line);
                        m_resolvedBpAddrByLoc.remove(locKey);
                    }
                }
            };
            if (m_editorTabManager) {
                for (SourceCodeView* v : m_editorTabManager->openViews()) syncView(v);
            } else {
                syncView(sourceCodeView());
            }
            refreshBreakpointsDock();
        }
    }
}

void MainWindow::onBackendBreakpointResolved(const ResolvedBreakpointInfo& info) {
    if (m_isClosing || m_isShuttingDown) return;

    const QString targetFile = !info.resolvedFile.isEmpty() ? info.resolvedFile : info.requestedFile;
    const QString targetBase = QFileInfo(targetFile).fileName();
    const bool lineSlid = (info.requestedLine > 0 && info.resolvedLine > 0 &&
                           info.requestedLine != info.resolvedLine);

    if (info.resolvedAddress != 0ULL) {
        if (m_disassemblyView) {
            if (lineSlid && !targetFile.isEmpty()) {
                const QString oldKey = QStringLiteral("%1:%2")
                                           .arg(QFileInfo(targetFile).absoluteFilePath())
                                           .arg(info.requestedLine);
                if (const uint64_t staleAddr = m_resolvedBpAddrByLoc.take(oldKey);
                    staleAddr != 0ULL && staleAddr != info.resolvedAddress &&
                    !m_addressBreakpoints.contains(staleAddr)) {
                    m_disassemblyView->setBreakpointAddress(staleAddr, false);
                }
            }
            m_disassemblyView->setBreakpointAddress(info.resolvedAddress, true);
        }
    }

    if (targetFile.isEmpty() || info.resolvedLine <= 0) return;

    const QString resolvedAbs = QFileInfo(targetFile).absoluteFilePath();
    if (info.resolvedAddress != 0ULL) {
        m_resolvedBpAddrByLoc.insert(QStringLiteral("%1:%2").arg(resolvedAbs).arg(info.resolvedLine),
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
                m_persistentBreakpoints[vAbs].remove(info.requestedLine);
                m_persistentBreakpoints[vAbs].insert(info.resolvedLine);
                if (m_breakpointRankMeta[vAbs].contains(info.requestedLine)) {
                    const auto meta = m_breakpointRankMeta[vAbs].take(info.requestedLine);
                    m_breakpointRankMeta[vAbs].insert(info.resolvedLine, meta);
                }
                if (info.resolvedAddress != 0ULL) {
                    m_resolvedBpAddrByLoc.insert(QStringLiteral("%1:%2").arg(vAbs).arg(info.resolvedLine),
                                                 info.resolvedAddress);
                }
            }
        };
        if (m_editorTabManager) {
            for (SourceCodeView* v : m_editorTabManager->openViews()) relocateInView(v);
        } else {
            relocateInView(sourceCodeView());
        }
        gridlock::core::ConfigManager::instance().saveBreakpoints(m_persistentBreakpoints);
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
        if (m_editorTabManager) {
            for (SourceCodeView* v : m_editorTabManager->openViews()) syncAddrView(v);
        } else {
            syncAddrView(sourceCodeView());
        }
    }
}

}  // namespace gridlock::ui
