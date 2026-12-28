/**
 * @file SourceCodeViewTheme.cpp
 * @brief Engine change sync, subwidget layout, LSP document sync, theme styling (`reloadStyle`),
 *        and rank/timepoint scope accessors for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "CodeMinimapWidget.hpp"
#include "../../../core/lsp/LspClientRegistry.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeImporter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QtWidgets>

#include <algorithm>
#include <limits>

namespace gridlock::ui {

namespace {
bool isAppDarkThemeActive() {
    return (qApp && qApp->property("gridlock_dark_mode").isValid())
               ? qApp->property("gridlock_dark_mode").toBool()
               : true;
}

QStringList activeAppSwatchColors() {
    if (qApp && qApp->property("gridlock_swatch_colors").isValid()) {
        const QStringList sw = qApp->property("gridlock_swatch_colors").toStringList();
        if (sw.size() >= 5) return sw;
    }
    return core::ThemeManager::themeSwatchColors(
        isAppDarkThemeActive() ? QStringLiteral("gridlock_slate") : QStringLiteral("daylight_light"));
}
}  // namespace

void SourceCodeView::handleEngineChange(const core::editor::BufferChangeEvent& ev) {
    if (m_updatingFromLoad) {
        m_snippetSession.cancel();
        return;
    }
    if (m_snippetSession.isActive()) {
        m_snippetSession.applyBufferChange(ev);
    }
    dismissSymbolHoverCard();
    m_lastHoveredWord.clear();
    const bool fromPlugin = m_pluginBridge && m_bufferId != 0u &&
                            m_pluginBridge->bufferStore()->isApplyingPluginEdit(m_bufferId);
    const size_t curDepth = m_engine.history().undo_depth();
    if (!m_engine.history().can_redo() && m_lastObservedUndoDepth < m_cleanUndoDepth) {
        m_cleanUndoDepth = (std::numeric_limits<size_t>::max)();
    }
    m_lastObservedUndoDepth = curDepth;
    if (!m_foldedStartLines.isEmpty()) applyFoldVisibility();
    updateModifiedFlag(curDepth != m_cleanUndoDepth);

    syncSubwidgetGeometry();
    if (m_minimap) m_minimap->invalidateCodeCache();
    schedulePluginLanguageRefresh();
    if (!m_largeFileMode && m_foldRefreshTimer) m_foldRefreshTimer->start(150);
    if (!m_currentFilePath.isEmpty()) {
        m_lspSyncTimer->start(250);
        m_gitDiffTimer->start(350);
        if (m_inlayHintTimer) m_inlayHintTimer->start(300);
    }
    if (!fromPlugin && m_pluginBridge && m_bufferId != 0u && !m_suppressPluginBufferSync &&
        !m_pluginBridge->bufferStore()->isBoundToEngine(m_bufferId)) {
        m_pluginBridge->bufferStore()->syncHostBufferText(m_bufferId, toPlainText());
    }
    if (!fromPlugin) emit textChanged();
    checkCursorAndSelectionSignals();
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::checkCursorAndSelectionSignals() {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const auto primary = sels.primary();
    const size_t count = sels.size();
    const bool curMoved = (primary.active_byte != m_lastPrimaryActiveByte);
    const bool selChanged = curMoved || (primary.anchor_byte != m_lastPrimaryAnchorByte) || (count != m_lastSelectionCount);
    m_lastPrimaryActiveByte = primary.active_byte;
    m_lastPrimaryAnchorByte = primary.anchor_byte;
    m_lastSelectionCount = count;
    if (selChanged) emit selectionChanged();
    if (curMoved) emit cursorPositionChanged();
}

bool SourceCodeView::isMinimapVisible() const noexcept {
    return m_minimap && m_minimap->isVisible();
}

int SourceCodeView::minimapWidthPx() const noexcept {
    if (!m_minimap || !m_minimap->isVisible()) return 0;
    return m_minimap->width();
}

Qt::ScrollBarPolicy SourceCodeView::effectiveVerticalScrollBarPolicy() const noexcept {
    return m_editorViewport ? m_editorViewport->verticalScrollBarPolicy() : Qt::ScrollBarAsNeeded;
}

void SourceCodeView::syncMinimapVisibility() {
    syncSubwidgetGeometry();
}

void SourceCodeView::syncSubwidgetGeometry() {
    if (!m_editorViewport) return;
    const QRect cr = contentsRect();
    const auto& cfg = core::ConfigManager::instance();
    const bool wantMinimap = m_minimap && cfg.minimapEnabled() && cfg.minimapVisible();
    const bool fitsMinimap = (cr.width() <= 0) || (cr.width() >= CodeMinimapWidget::kMinEditorWidthForMinimapPx);
    const bool minimapActive = wantMinimap && fitsMinimap;
    const bool replaceScrollbar =
        minimapActive &&
        (cfg.minimapScrollbarMode() == core::ConfigManager::MinimapScrollbarMode::ReplaceScrollbar);
    const Qt::ScrollBarPolicy desiredVPolicy =
        replaceScrollbar ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
    const bool policyChanged = (m_editorViewport->verticalScrollBarPolicy() != desiredVPolicy);
    if (policyChanged) {
        m_editorViewport->setVerticalScrollBarPolicy(desiredVPolicy);
    }

    int minimapW = 0;
    if (m_minimap) {
        m_minimap->setScrollbarReplacementActive(replaceScrollbar);
        if (minimapActive) {
            minimapW = (cr.width() > 0) ? CodeMinimapWidget::kDefaultWidthPx : 0;
            if (cr.width() > 0 && cr.height() > 0) {
                const QRect mmRect(cr.right() - minimapW + 1, cr.top(), minimapW, cr.height());
                if (m_minimap->geometry() != mmRect) m_minimap->setGeometry(mmRect);
            }
            if (m_minimap->isHidden()) m_minimap->show();
            m_minimap->raise();
        } else {
            if (!m_minimap->isHidden()) m_minimap->hide();
        }
    }
    const QRect vpRect(cr.left(), cr.top(), (std::max)(0, cr.width() - minimapW), cr.height());
    if (m_editorViewport->geometry() != vpRect) {
        m_editorViewport->setGeometry(vpRect);
    }
    if (policyChanged) {
        m_editorViewport->updateGeometry();
        if (m_minimap && m_minimap->isVisible()) m_minimap->update();
    }
    const int gutterW = lineNumberAreaWidth();
    m_editorViewport->set_left_gutter_margin(gutterW);
    if (m_lineNumberArea) {
        const int vpH = viewport() ? (std::max)(1, viewport()->height()) : (std::max)(1, cr.height());
        const QRect gutterRect(cr.left(), cr.top(), gutterW, vpH);
        if (m_lineNumberArea->geometry() != gutterRect) {
            m_lineNumberArea->setGeometry(gutterRect);
            m_lineNumberArea->raise();
        }
    }
    if (m_findBar && m_findBar->isVisible()) {
        m_findBar->updatePositionAndStyle();
        m_findBar->raise();
    }
    if (m_exCommandBar && m_exCommandBar->isVisible()) {
        m_exCommandBar->updatePositionAndStyle();
        m_exCommandBar->raise();
    }
}

void SourceCodeView::openFindBar() { if (m_findBar) m_findBar->openAndFocus(); }
void SourceCodeView::openReplaceBar() { if (m_findBar) m_findBar->openReplaceAndFocus(); }
void SourceCodeView::closeFindBar() { if (m_findBar) m_findBar->closeBar(); }
bool SourceCodeView::isPlainDataFile(const QString& filePath) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    return ext == QStringLiteral("csv") || ext == QStringLiteral("tsv") || ext == QStringLiteral("dat") || ext == QStringLiteral("log");
}
void SourceCodeView::setLargeFileMode(bool enabled) {
    m_largeFileMode = enabled;
    if (enabled) setLineWrapMode(NoWrap);
    updateSyntaxServiceLanguage();
}
void SourceCodeView::syncLspDocument() {
    if (!m_hasServerInactiveRegions) refreshLocalIfZeroDimmingFallback();
    if (!m_largeFileMode && !m_currentFilePath.isEmpty() && !isPlainDataFile(m_currentFilePath)) {
        const QString src = toPlainText();
        if (core::ILspClient* client = effectiveLspRegistry()->clientForFile(m_currentFilePath)) {
            client->syncDocument(m_currentFilePath, src);
            if (client->supportsSemanticTokens() &&
                core::ConfigManager::instance().semanticHighlightingEnabled()) {
                m_latestSemanticTokensGen =
                    client->requestSemanticTokensForFileAsync(m_currentFilePath, src);
            }
        } else {
            const auto& clangd = core::ClangdLspClient::instance();
            const QString wsRoot = clangd.activeWorkspaceRootForFile(m_currentFilePath);
            const QString skipHint = core::ClangdLspClient::gpuSkipHintForFile(
                m_currentFilePath, wsRoot, clangd.compileCommandsDir());
            if (!skipHint.isEmpty() && m_lastGpuSkipHintPath != m_currentFilePath) {
                m_lastGpuSkipHintPath = m_currentFilePath;
                emit timepointStatusMessage(skipHint);
            }
        }
    }
}
QColor SourceCodeView::activeCanvasBackgroundColor() const {
    return QColor(activeAppSwatchColors().value(0, isAppDarkThemeActive() ? QStringLiteral("#16181d") : QStringLiteral("#f5f6f8")));
}

void SourceCodeView::reloadStyle() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int codeFontSize = std::clamp(s.value("appearance/code_font_size", 11).toInt(), 6, 72);
    const QString codeFontFamily = s.value("appearance/code_font_family", QStringLiteral("JetBrains Mono")).toString();
    m_tabWidth = std::clamp(s.value("editing/tab_width", 4).toInt(), 1, 16);
    setLineWrapMode((!m_largeFileMode && s.value("editing/word_wrap", false).toBool()) ? WidgetWidth : NoWrap);

    QFont codeFont = font();
    if (!codeFontFamily.trimmed().isEmpty()) codeFont.setFamily(codeFontFamily.trimmed());
    codeFont.setStyleHint(QFont::Monospace);
    codeFont.setPointSize(codeFontSize);
    setFont(codeFont);

    const bool isDark = isAppDarkThemeActive();
    const QString activeId = core::ThemeManager::instance().activeThemeId().trimmed().toLower();
    const auto activePal = core::ThemeManager::activePalette();
    const QStringList sw = activeAppSwatchColors();
    const QColor canvasCol(sw.value(0, activePal.canvasHex));
    const QColor textCol(sw.value(4, activePal.textHex));

    QPalette pal = palette();
    pal.setColor(QPalette::Base, canvasCol);
    pal.setColor(QPalette::Window, canvasCol);
    pal.setColor(QPalette::Text, textCol);
    setPalette(pal);
    if (viewport()) viewport()->setPalette(pal);

    if (m_editorViewport) {
        m_editorViewport->set_editor_font(codeFont);
        editor::EditorViewportPalette vpPal;
        vpPal.background = canvasCol;
        vpPal.foreground = textCol;
        vpPal.current_line_bg = isDark ? QColor(activePal.surfaceHex) : canvasCol.darker(104);
        QColor selAcc(activePal.accentHex);
        vpPal.selection_bg = isDark ? QColor(43, 76, 126, 184)
                                    : QColor(selAcc.red(), selAcc.green(), selAcc.blue(), 68);
        vpPal.primary_caret = selAcc;
        vpPal.secondary_caret = QColor(activePal.successHex);
        vpPal.virtual_text_fg = QColor(activePal.mutedTextHex);
        vpPal.virt_keyword_fg = QColor(isDark ? QStringLiteral("#c4b5fd") : QStringLiteral("#6d28d9"));
        vpPal.virt_string_fg = QColor(isDark ? QStringLiteral("#86efac") : QStringLiteral("#15803d"));
        vpPal.virt_number_fg = QColor(isDark ? QStringLiteral("#fdba74") : QStringLiteral("#b45309"));
        vpPal.virt_function_fg = QColor(isDark ? QStringLiteral("#93c5fd") : activePal.accentHex);
        vpPal.virt_type_fg = QColor(isDark ? QStringLiteral("#fde047") : QStringLiteral("#92400e"));
        vpPal.virt_error_fg = QColor(isDark ? activePal.errorHex : QStringLiteral("#b91c1c"));
        vpPal.virt_warning_fg = QColor(isDark ? activePal.warningHex : QStringLiteral("#92400e"));
        vpPal.virt_info_fg = QColor(isDark ? activePal.infoHex : QStringLiteral("#0e7490"));
        m_editorViewport->set_palette_colors(vpPal);
        const auto& cfg = core::ConfigManager::instance();
        const QString lineHex = cfg.edgeColumnLineColor();
        m_editorViewport->set_edge_column_config(
            cfg.edgeColumn(), cfg.showEdgeColumn(),
            lineHex.isEmpty() ? QColor() : QColor(lineHex));
        setRainbowBracketsEnabled(cfg.rainbowBracketsEnabled());
        setDataDocHighlightingEnabled(cfg.dataDocHighlightingEnabled());
        setShowWhitespaceEnabled(cfg.showWhitespaceEnabled());
    }
    if (m_treeSitter) {
        auto syn = services::editor::SyntaxPalette::forTheme(
            activeId, isDark, canvasCol, textCol, QColor(activePal.accentHex),
            QColor(activePal.mutedTextHex));
        core::managers::ThemeImporter::applyGlobalSyntaxOverrides(
            activeId, syn, isDark, canvasCol, textCol);
        m_treeSitter->set_syntax_palette(syn);
    }
    if (m_minimap) {
        m_minimap->setTabWidth(m_tabWidth);
        m_minimap->reloadStyle();
    }
    reapplyPluginLanguageTheme();
    updateTabStopDistance();
    highlightCurrentLine();
    syncSubwidgetGeometry();
    if (m_lineNumberArea) {
        m_lineNumberArea->updateGeometry();
        m_lineNumberArea->update();
    }
    if (viewport()) viewport()->update();
}

void SourceCodeView::setActiveFocusRank(int rankId) {
    if (rankId < 0) {
        m_hasActiveRankSelection = false;
        m_activeFocusRank = 0;
        return;
    }
    m_activeFocusRank = rankId;
    if (rankId > 0) m_hasActiveRankSelection = true;
}

void SourceCodeView::setTimepointRankScope(const core::execution::TriggerScope& scope) {
    m_timepointRankScope = scope;
}

void SourceCodeView::clearTimepointRankScope() {
    m_timepointRankScope.reset();
}

core::execution::TriggerScope SourceCodeView::activeTimepointRankScope() const {
    if (m_timepointRankScope.has_value()) return *m_timepointRankScope;
    if (m_hasActiveRankSelection) {
        return core::execution::TriggerScope::rankList({m_activeFocusRank});
    }
    return core::execution::TriggerScope::allRanks();
}

}  // namespace gridlock::ui
