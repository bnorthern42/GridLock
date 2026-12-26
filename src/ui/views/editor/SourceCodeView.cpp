/**
 * @file SourceCodeView.cpp
 * @brief Core `SourceCodeView` initialization, `BufferEngine` synchronization, cursor/viewport
 *        mapping, and theme-adaptive `reloadStyle()`.
 */

#include "SourceCodeView.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"
#include "../../../core/utils/ErrorLog.hpp"
#include "../../../core/execution_control/EventPointRegistry.hpp"
#include "../../../core/execution_control/TimepointTracker.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/PolyglotLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeImporter.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../widgets/editor/VimExCommandBar.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

#include <QtWidgets>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gridlock::ui {

namespace {
size_t lineColToByteOffset(const core::editor::BufferEngine& engine, int lineOneBased, int colZeroBased) {
    if (engine.line_count() == 0) return 0;
    const size_t ln = (std::min)(static_cast<size_t>((std::max)(0, lineOneBased - 1)), engine.line_count() - 1);
    const auto lr = engine.line_range(ln);
    if (colZeroBased <= 0) return lr.start_byte;
    const std::string utf8 = engine.line_text(ln);
    const QString qline = QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
    const int clamped = std::clamp(colZeroBased, 0, static_cast<int>(qline.size()));
    return lr.start_byte + static_cast<size_t>(qline.left(clamped).toUtf8().size());
}
}  // namespace

SourceCodeView::SourceCodeView(QWidget* parent)
    : SourceCodeView(std::make_shared<core::editor::BufferEngine>(), parent) {}

SourceCodeView::SourceCodeView(std::shared_ptr<core::editor::BufferEngine> sharedEngine,
                               QWidget* parent)
    : QWidget(parent),
      m_sharedEngine(sharedEngine ? std::move(sharedEngine)
                                  : std::make_shared<core::editor::BufferEngine>()),
      m_engine(*m_sharedEngine) {
    m_editorViewport = new editor::EditorViewport(&m_engine, this);
    if (m_sharedEngine.use_count() > 1) {
        m_editorViewport->set_independent_selections(true);
    }
    m_editorController = new editor::EditorController(m_editorViewport, this);
    m_lineNumberArea = new LineNumberArea(this);
    m_lineNumberArea->attach_to(m_editorViewport, &m_engine);
    m_lineNumberArea->setUserGutterWidth(core::ConfigManager::instance().userGutterWidthPx());
    m_lineNumberArea->setRelativeLineNumbers(core::ConfigManager::instance().relativeLineNumbersEnabled());
    core::ConfigManager::instance().registerRelativeLineNumbersListener(this, [this](bool on) {
        setRelativeLineNumbers(on);
    });
    m_treeSitter = new services::editor::TreeSitterService(this);
    m_treeSitter->attach(&m_engine, m_editorViewport);

    setFocusPolicy(Qt::ClickFocus);
    setFocusProxy(m_editorViewport);
    setMouseTracking(true);
    m_editorViewport->viewport()->setMouseTracking(true);

    m_editorViewport->installEventFilter(this);
    m_editorViewport->viewport()->installEventFilter(this);
    m_editorViewport->set_overlay_painter(
        [this](QPainter& p, const QRect& r) { paintViewportOverlays(p, r); });
    m_editorViewport->set_sticky_scroll_enabled(
        QSettings(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat)
            .value(QStringLiteral("editor.sticky_scroll"), true)
            .toBool());
    m_editorViewport->set_inlay_hints_enabled(core::ConfigManager::instance().inlayHintsEnabled());
    core::ConfigManager::instance().registerInlayHintsListener(this, [this](bool on) {
        if (m_editorViewport) m_editorViewport->set_inlay_hints_enabled(on);
        if (on) requestVisibleInlayHints();
    });
    m_editorViewport->set_semantic_highlighting_enabled(
        core::ConfigManager::instance().semanticHighlightingEnabled());
    m_editorViewport->set_prefer_lsp_semantic(
        core::ConfigManager::instance().treeSitterConfig().preferLspSemantic);
    core::ConfigManager::instance().registerSemanticHighlightingListener(this, [this](bool on) {
        if (m_editorViewport) m_editorViewport->set_semantic_highlighting_enabled(on);
        if (on) syncLspDocument();
    });
    core::ConfigManager::instance().registerTreeSitterConfigListener(
        this, [this](const core::TreeSitterConfig& tsCfg) {
            if (m_editorViewport) m_editorViewport->set_prefer_lsp_semantic(tsCfg.preferLspSemantic);
            updateSyntaxServiceLanguage();
            refreshFoldRegions();
        });
    m_editorViewport->set_reduced_motion(core::ConfigManager::instance().reducedMotion());
    m_rainbowBracketsEnabled = core::ConfigManager::instance().rainbowBracketsEnabled();
    m_dataDocHighlightingEnabled = core::ConfigManager::instance().dataDocHighlightingEnabled();
    m_showWhitespaceEnabled = core::ConfigManager::instance().showWhitespaceEnabled();
    m_editorViewport->set_rainbow_brackets_enabled(m_rainbowBracketsEnabled);
    m_editorViewport->set_show_whitespace(m_showWhitespaceEnabled);
    core::ConfigManager::instance().registerRainbowBracketsListener(this, [this](bool on) {
        setRainbowBracketsEnabled(on);
    });
    core::ConfigManager::instance().registerDataDocHighlightingListener(this, [this](bool on) {
        setDataDocHighlightingEnabled(on);
    });
    core::ConfigManager::instance().registerShowWhitespaceListener(this, [this](bool on) {
        setShowWhitespaceEnabled(on);
    });
    m_gitBlameEnabled = core::ConfigManager::instance().showGitBlameGutter();
    core::ConfigManager::instance().registerGitBlameGutterListener(this, [this](bool on) {
        setGitBlameGutterEnabled(on);
    });

    m_engineListenerId = m_engine.add_change_listener(
        [this](const core::editor::BufferChangeEvent& ev) { handleEngineChange(ev); });

    m_findBar = new InlineFindBar(this, true);
    connect(m_findBar, &InlineFindBar::matchesUpdated, this, qOverload<>(&SourceCodeView::highlightCurrentLine));
    m_exCommandBar = new VimExCommandBar(this);
    connect(m_exCommandBar, &VimExCommandBar::commandSubmitted, this, [this](const QString& cmd) {
        if (!executeExCommand(cmd) && m_exCommandBar) {
            m_exCommandBar->showError(tr("E492: Not an editor command: %1").arg(cmd));
        }
    });
    if (m_editorController) {
        m_editorController->vim_handler().set_ex_open_callback(
            [this](const QString& prefix) { openExCommandBar(prefix); });
        m_editorController->vim_handler().set_ast_ancestor_provider(
            [this](const core::editor::PieceTable& pt, size_t byteOff) {
                return m_treeSitter ? m_treeSitter->ancestorsAtByteOffset(pt, byteOff)
                                    : core::editor::ast_ancestors_at_byte_offset(pt, byteOff);
            });
        m_editorController->vim_handler().set_fold_callbacks(
            [this]() {
                if ((m_foldRefreshTimer && m_foldRefreshTimer->isActive()) || m_engine.fold_tree().empty()) {
                    refreshFoldRegions();
                }
            },
            [this]() { applyFoldVisibility(); });
        m_editorController->vim_handler().set_search_callbacks(
            [this](bool forward) {
                cancelPendingCompletionAndHide();
                if (!m_findBar) return;
                m_editorController->vim_handler().set_active_search_pattern(
                    {},
                    forward ? editor::VimInputHandler::SearchDirection::Forward
                            : editor::VimInputHandler::SearchDirection::Backward,
                    editor::VimInputHandler::SearchMatchMode::Substring);
                m_findBar->openAndFocus();
            },
            [this](bool forward) -> bool {
                if (!m_findBar || m_findBar->searchText().isEmpty()) return false;
                return forward ? m_findBar->findNext() : m_findBar->findPrevious();
            });
        connect(m_editorController, &editor::EditorController::vimStateChanged, this, [this]() {
            if (m_editorController && m_editorController->is_vim_mode_enabled()) {
                const auto vm = m_editorController->vim_mode();
                const int32_t kmMode = (vm == core::editor::VimMode::Insert)   ? GRIDLOCK_KEYMAP_MODE_INSERT
                                       : (vm == core::editor::VimMode::Normal) ? GRIDLOCK_KEYMAP_MODE_NORMAL
                                                                               : GRIDLOCK_KEYMAP_MODE_VISUAL;
                setEditorMode(kmMode);
                if (isVimCommandOrNonInsertMode()) {
                    cancelPendingCompletionAndHide();
                }
            }
            emit vimStateChanged();
        });
        connect(m_editorController, &editor::EditorController::codeActionRequested, this, [this]() {
            (void)triggerCodeActionsAtCursor();
        });
        connect(m_editorController, &editor::EditorController::emacsStateChanged, this, [this]() {
            emit vimStateChanged();
        });
        setupEmacsHostCallbacks();
        setVimModeEnabled(core::ConfigManager::instance().vimModeEnabled());
        if (core::ConfigManager::instance().emacsModeEnabled()) setEmacsModeEnabled(true);
    }
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::codeActionsReady, this,
            &SourceCodeView::handleCodeActionsReady);
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::codeActionResolved, this,
            [this](int reqId, const core::LspCodeActionItem& resolved) {
                if (reqId != m_pendingCodeResolveReqId) return;
                m_pendingCodeResolveReqId = 0;
                (void)applyCodeAction(resolved);
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::workspaceEditApplied, this,
            [this](const QString&, const QStringList& modFiles, const QStringList& modDisk, bool ok, const QString& err) {
                handleServerWorkspaceEditApplied(modFiles, modDisk, ok, err);
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::commandExecuted, this,
            [this](int reqId, const QString& cmd, bool ok, const QString& err) {
                if (reqId != m_pendingExecuteCommandReqId) {
                    glLogTrace("ui", QStringLiteral("Ignored commandExecuted for non-matching requestId"),
                               QStringLiteral("reqId=%1 expected=%2 cmd='%3'")
                                  .arg(reqId)
                                  .arg(m_pendingExecuteCommandReqId)
                                  .arg(cmd));
                    return;
                }
                m_pendingExecuteCommandReqId = 0;
                if (!ok) {
                    glLogError("ui", QStringLiteral("Clangd commandExecuted failed"),
                               QStringLiteral("cmd='%1' err='%2'").arg(cmd, err));
                    emit timepointStatusMessage(
                        tr("Refactor command '%1' failed: %2").arg(cmd, err.isEmpty() ? tr("unknown error") : err));
                }
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::codeActionsReady, this,
            [this](quint64 seq, const QString& filePath,
                   const QVector<core::LspCodeActionItem>& actions, const QPoint& globalPos) {
                if (!core::FortlsLspClient::isFortranFile(filePath)) return;
                handleCodeActionsReady(seq, filePath, actions, globalPos);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::codeActionResolved, this,
            [this](int reqId, const core::LspCodeActionItem& resolved) {
                if (reqId != m_pendingCodeResolveReqId) return;
                m_pendingCodeResolveReqId = 0;
                (void)applyCodeAction(resolved);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::workspaceEditApplied, this,
            [this](const QString&, const QStringList& modFiles, const QStringList& modDisk, bool ok, const QString& err) {
                handleServerWorkspaceEditApplied(modFiles, modDisk, ok, err);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::commandExecuted, this,
            [this](int reqId, const QString& cmd, bool ok, const QString& err) {
                if (reqId != m_pendingExecuteCommandReqId) {
                    glLogTrace("ui", QStringLiteral("Ignored Fortls commandExecuted for non-matching requestId"),
                               QStringLiteral("reqId=%1 expected=%2 cmd='%3'")
                                  .arg(reqId)
                                  .arg(m_pendingExecuteCommandReqId)
                                  .arg(cmd));
                    return;
                }
                m_pendingExecuteCommandReqId = 0;
                if (!ok) {
                    glLogError("ui", QStringLiteral("Fortls commandExecuted failed"),
                               QStringLiteral("cmd='%1' err='%2'").arg(cmd, err));
                    emit timepointStatusMessage(
                        tr("Refactor command '%1' failed: %2").arg(cmd, err.isEmpty() ? tr("unknown error") : err));
                }
            });
    connect(&core::PolyglotLspClient::instance(), &core::PolyglotLspClient::codeActionsReady, this,
            [this](quint64 seq, const QString& filePath,
                   const QVector<core::LspCodeActionItem>& actions, const QPoint& globalPos) {
                if (!core::PolyglotLspClient::isSupportedFile(filePath)) return;
                handleCodeActionsReady(seq, filePath, actions, globalPos);
            });
    connect(&core::PolyglotLspClient::instance(), &core::PolyglotLspClient::codeActionResolved, this,
            [this](int reqId, const core::LspCodeActionItem& resolved) {
                if (reqId != m_pendingCodeResolveReqId) return;
                m_pendingCodeResolveReqId = 0;
                (void)applyCodeAction(resolved);
            });
    connect(&core::PolyglotLspClient::instance(), &core::PolyglotLspClient::workspaceEditApplied, this,
            [this](const QString&, const QStringList& modFiles, const QStringList& modDisk, bool ok, const QString& err) {
                handleServerWorkspaceEditApplied(modFiles, modDisk, ok, err);
            });
    connect(&core::PolyglotLspClient::instance(), &core::PolyglotLspClient::commandExecuted, this,
            [this](int reqId, const QString& cmd, bool ok, const QString& err) {
                if (reqId != m_pendingExecuteCommandReqId) return;
                m_pendingExecuteCommandReqId = 0;
                if (!ok) {
                    glLogError("ui", QStringLiteral("Polyglot LSP commandExecuted failed"),
                               QStringLiteral("cmd='%1' err='%2'").arg(cmd, err));
                    emit timepointStatusMessage(
                        tr("Refactor command '%1' failed: %2").arg(cmd, err.isEmpty() ? tr("unknown error") : err));
                }
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::inlayHintsReady, this,
            [this](quint64 gen, const QString& filePath, const core::LspRange& range,
                   const QVector<core::LspInlayHint>& hints) {
                if (gen == 0 || gen != m_latestInlayHintGen || m_currentFilePath.isEmpty()) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                applyLspInlayHintsRange(range, hints);
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::inlayHintRefreshRequested,
            this, [this]() {
                if (m_inlayHintTimer && !m_currentFilePath.isEmpty()) m_inlayHintTimer->start(60);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::inlayHintsReady, this,
            [this](quint64 gen, const QString& filePath, const core::LspRange& range,
                   const QVector<core::LspInlayHint>& hints) {
                if (gen == 0 || gen != m_latestInlayHintGen || !core::FortlsLspClient::isFortranFile(m_currentFilePath)) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                applyLspInlayHintsRange(range, hints);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::inlayHintRefreshRequested,
            this, [this]() {
                if (m_inlayHintTimer && core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
                    m_inlayHintTimer->start(60);
                }
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::signatureHelpReady, this,
            [this](quint64 gen, const QString& filePath, const core::LspSignatureHelp& help) {
                if (gen == 0 || gen != m_latestSignatureHelpGen || m_currentFilePath.isEmpty()) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                positionAndShowSignaturePopup(help);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::signatureHelpReady, this,
            [this](quint64 gen, const QString& filePath, const core::LspSignatureHelp& help) {
                if (gen == 0 || gen != m_latestSignatureHelpGen || !core::FortlsLspClient::isFortranFile(m_currentFilePath)) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                positionAndShowSignaturePopup(help);
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::semanticTokensReady, this,
            [this](quint64 gen, const QString& filePath,
                   const QVector<core::LspSemanticToken>& tokens, bool isRange,
                   const core::LspRange& range) {
                if (gen == 0 || gen != m_latestSemanticTokensGen || m_currentFilePath.isEmpty()) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                setSemanticTokens(tokens, isRange, range);
            });
    connect(&core::ClangdLspClient::instance(),
            &core::ClangdLspClient::semanticTokensRefreshRequested, this, [this]() {
                if (m_lspSyncTimer && !m_currentFilePath.isEmpty()) m_lspSyncTimer->start(80);
            });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::inactiveRegionsPublished,
            this, [this](const QString& filePath, const QVector<core::LspRange>& regions) {
                if (m_currentFilePath.isEmpty()) return;
                if (core::lsp_code_action::normalizeUriOrPath(m_currentFilePath) !=
                    core::lsp_code_action::normalizeUriOrPath(filePath)) {
                    return;
                }
                m_hasServerInactiveRegions = true;
                setInactiveRegions(regions);
            });

    m_hoverTimer = new QTimer(this); m_hoverTimer->setSingleShot(true);
    connect(m_hoverTimer, &QTimer::timeout, this, &SourceCodeView::handleHoverTimeout);
    m_snippetHoverTimer = new QTimer(this); m_snippetHoverTimer->setSingleShot(true);
    connect(m_snippetHoverTimer, &QTimer::timeout, this, [this]() {
        (void)previewSnippetHoverAtPos(m_lastMousePos, m_lastGlobalMousePos);
    });
    m_lspSyncTimer = new QTimer(this); m_lspSyncTimer->setSingleShot(true);
    connect(m_lspSyncTimer, &QTimer::timeout, this, &SourceCodeView::syncLspDocument);
    m_gitDiffTimer = new QTimer(this); m_gitDiffTimer->setSingleShot(true);
    connect(m_gitDiffTimer, &QTimer::timeout, this, &SourceCodeView::refreshGitDiffGutter);
    m_foldRefreshTimer = new QTimer(this); m_foldRefreshTimer->setSingleShot(true);
    connect(m_foldRefreshTimer, &QTimer::timeout, this, &SourceCodeView::refreshFoldRegions);
    m_pluginLangTimer = new QTimer(this); m_pluginLangTimer->setSingleShot(true);
    connect(m_pluginLangTimer, &QTimer::timeout, this, &SourceCodeView::refreshPluginLanguageProvidersNow);
    m_completionTimer = new QTimer(this); m_completionTimer->setSingleShot(true);
    connect(m_completionTimer, &QTimer::timeout, this, [this]() {
        if (isVimCommandOrNonInsertMode()) {
            cancelPendingCompletionAndHide();
            return;
        }
        const int ln1 = currentLineNumber();
        triggerCompletionPopupAtCursor(lineText(ln1).left(cursorColumnZeroBased()), ln1);
    });
    m_inlayHintTimer = new QTimer(this); m_inlayHintTimer->setSingleShot(true);
    connect(m_inlayHintTimer, &QTimer::timeout, this, &SourceCodeView::requestVisibleInlayHints);

    auto refreshGutterGeometry = [this]() {
        updateLineNumberAreaWidth(0);
        if (m_lineNumberArea) {
            m_lineNumberArea->updateGeometry();
            m_lineNumberArea->update();
        }
    };
    connect(&core::execution::EventPointRegistry::instance(),
            &core::execution::EventPointRegistry::eventPointSpecRemoved, this,
            [this, refreshGutterGeometry](const core::execution::EventPointSpec& spec) {
                const bool isBpLike = (spec.type == core::execution::EventPointType::SourceBreakpoint ||
                                       spec.type == core::execution::EventPointType::Tracepoint);
                if (isBpLike && spec.line > 0 && hasBreakpoint(spec.line) && !m_currentFilePath.trimmed().isEmpty()) {
                    const QFileInfo specFi(spec.file.trimmed());
                    const QFileInfo viewFi(m_currentFilePath.trimmed());
                    const bool sameFile = (!spec.file.trimmed().isEmpty() &&
                                           (specFi.absoluteFilePath() == viewFi.absoluteFilePath() ||
                                            (!specFi.fileName().isEmpty() && specFi.fileName() == viewFi.fileName() &&
                                             (!spec.file.contains(QLatin1Char('/')) || !m_currentFilePath.contains(QLatin1Char('/'))))));
                    if (sameFile) {
                        bool otherRemains = false;
                        for (const auto& ep : core::execution::EventPointRegistry::instance().allEventPoints()) {
                            if ((ep.type == core::execution::EventPointType::SourceBreakpoint ||
                                 ep.type == core::execution::EventPointType::Tracepoint) &&
                                ep.line == spec.line &&
                                QFileInfo(ep.file.trimmed()).absoluteFilePath() == viewFi.absoluteFilePath()) {
                                otherRemains = true;
                                break;
                            }
                        }
                        if (!otherRemains) removeBreakpointQuietly(spec.line, false);
                    }
                }
                refreshGutterGeometry();
            });
    connect(&core::execution::EventPointRegistry::instance(),
            &core::execution::EventPointRegistry::registryChanged, this, refreshGutterGeometry);
    connect(&core::execution::TimepointTracker::instance(),
            &core::execution::TimepointTracker::pendingStartChanged, this, refreshGutterGeometry);

    connect(m_editorController, &editor::EditorController::interactionApplied, this, [this]() {
        const QString txt = std::move(m_pendingCompletionText);
        m_pendingCompletionText.clear();
        checkCursorAndSelectionSignals();
        if (!txt.isEmpty()) {
            triggerPostKeyCompletion(txt);
        }
    });
    connect(m_editorViewport->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
        dismissDiagnosticHoverCard();
        if (m_codeActionPopup && m_codeActionPopup->isVisible()) m_codeActionPopup->hide();
        if (m_completionPopup && m_completionPopup->isVisible()) updateCompletionPopupForCursorMove();
        if (m_lineNumberArea) m_lineNumberArea->update();
        if (m_inlayHintTimer && !m_currentFilePath.isEmpty()) m_inlayHintTimer->start(120);
    });
    connect(m_editorViewport->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
        dismissDiagnosticHoverCard();
        if (m_codeActionPopup && m_codeActionPopup->isVisible()) m_codeActionPopup->hide();
        if (m_completionPopup && m_completionPopup->isVisible()) updateCompletionPopupForCursorMove();
    });
    connect(this, &SourceCodeView::selectionChanged, this, &SourceCodeView::syncCursorAndSelectionToPluginStore);
    connect(this, &SourceCodeView::cursorPositionChanged, this, [this]() {
        syncCursorAndSelectionToPluginStore();
        highlightCurrentLine();
        if (m_lineNumberArea && m_lineNumberArea->relativeLineNumbers()) m_lineNumberArea->update();
        updateCompletionPopupForCursorMove();
        updateSignaturePopupForCursorMove();
        if (m_pluginBridge && m_bufferId != 0u && !m_suppressPluginBufferSync) {
            const auto ln = static_cast<uint32_t>(currentLineNumber());
            const auto col = static_cast<uint32_t>(cursorColumnZeroBased());
            if (ln != m_lastPluginCursorLine || col != m_lastPluginCursorCol) {
                m_lastPluginCursorLine = ln;
                m_lastPluginCursorCol = col;
                (void)m_pluginBridge->autocmdDispatcher()->dispatchBufferEvent(
                    GRIDLOCK_AUTOCMD_CURSOR_MOVED, m_bufferId, m_currentFilePath, ln, col, false);
            }
        }
    });
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::diagnosticsPublished,
            this, [this](const QString& filePath, const QVector<core::LspDiagnostic>& diags) {
                if (m_currentFilePath.isEmpty()) return;
                const QString curCanon = QFileInfo::exists(m_currentFilePath) ? QFileInfo(m_currentFilePath).canonicalFilePath() : QFileInfo(m_currentFilePath).absoluteFilePath();
                const QString msgCanon = QFileInfo::exists(filePath) ? QFileInfo(filePath).canonicalFilePath() : QFileInfo(filePath).absoluteFilePath();
                if (!curCanon.isEmpty() && curCanon == msgCanon) setDiagnostics(diags);
            });
    auto mergeAndPresentAsyncCompletions =
        [this](quint64 seq, const QVector<core::ClangdLspClient::LspCompletionItem>& lspItems) {
            if (m_inSyncCompletionDispatch) {
                m_latestCompletionSeq = seq;
            } else if (seq == 0 || seq != m_latestCompletionSeq) {
                return;
            }
            if (isVimCommandOrNonInsertMode()) return;
            if (lspItems.isEmpty()) {
                if (m_latestLocalCompletionItems.isEmpty() && m_completionPopup &&
                    m_completionPopup->isVisible()) {
                    m_completionPopup->hide();
                }
                return;
            }
            QVector<core::ClangdLspClient::LspCompletionItem> merged = lspItems;
            for (const auto& localIt : std::as_const(m_latestLocalCompletionItems)) {
                if (!localIt.isSnippet) continue;
                const bool exists = std::any_of(
                    merged.cbegin(), merged.cend(),
                    [&](const auto& existing) { return existing.label == localIt.label; });
                if (!exists) merged.append(localIt);
            }
            presentCompletionPopup(merged);
        };
    connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::completionReady,
            this, [this, mergeAndPresentAsyncCompletions](
                      quint64 seq, const QString& filePath,
                      const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
                if (m_currentFilePath.isEmpty()) return;
                const QString curCanon = QFileInfo::exists(m_currentFilePath) ? QFileInfo(m_currentFilePath).canonicalFilePath() : QFileInfo(m_currentFilePath).absoluteFilePath();
                const QString msgCanon = QFileInfo::exists(filePath) ? QFileInfo(filePath).canonicalFilePath() : QFileInfo(filePath).absoluteFilePath();
                if (curCanon != msgCanon) return;
                mergeAndPresentAsyncCompletions(seq, items);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::diagnosticsPublished,
            this, [this](const QString& filePath, const QVector<core::LspDiagnostic>& diags) {
                if (m_currentFilePath.isEmpty() || !core::FortlsLspClient::isFortranFile(m_currentFilePath)) return;
                const QString curCanon = QFileInfo::exists(m_currentFilePath) ? QFileInfo(m_currentFilePath).canonicalFilePath() : QFileInfo(m_currentFilePath).absoluteFilePath();
                const QString msgCanon = QFileInfo::exists(filePath) ? QFileInfo(filePath).canonicalFilePath() : QFileInfo(filePath).absoluteFilePath();
                if (!curCanon.isEmpty() && curCanon == msgCanon) setDiagnostics(diags);
            });
    connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::completionReady,
            this, [this, mergeAndPresentAsyncCompletions](
                      quint64 seq,
                      const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
                if (m_currentFilePath.isEmpty() ||
                    !core::FortlsLspClient::isFortranFile(m_currentFilePath)) {
                    return;
                }
                mergeAndPresentAsyncCompletions(seq, items);
            });

    reloadStyle();
    syncSubwidgetGeometry();
}

SourceCodeView::~SourceCodeView() {
    core::WorkspaceEditApplier::unregisterOpenBuffer(&m_engine);
    for (const auto id : std::as_const(m_diagnosticAnchors)) {
        if (id != core::editor::kInvalidAnchorId) (void)m_engine.remove_anchor(id);
    }
    m_diagnosticAnchors.clear();
    unbindEngineFromPluginStore();
    if (m_treeSitter) m_treeSitter->detach();
    if (m_lineNumberArea) m_lineNumberArea->attach_to(nullptr, nullptr);
    if (m_editorController) m_editorController->set_viewport(nullptr);
    if (m_editorViewport) {
        m_editorViewport->set_overlay_painter({});
        m_editorViewport->set_buffer(nullptr);
    }
    if (m_engineListenerId != 0) {
        (void)m_engine.remove_change_listener(m_engineListenerId);
        m_engineListenerId = 0;
    }
}

QString SourceCodeView::toPlainText() const {
    const std::string utf8 = m_engine.text();
    return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

void SourceCodeView::setPlainText(const QString& text) { loadFullBufferText(text, true); }

void SourceCodeView::appendPlainText(const QString& text) {
    const std::string prefix = m_engine.empty() ? std::string() : std::string("\n");
    m_engine.replace_range(m_engine.byte_length(), 0, prefix + text.toStdString());
}

void SourceCodeView::insertPlainText(const QString& text) {
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->push_local_selections_to_engine();
        m_editorViewport->set_suppress_delta_shift(true);
        m_engine.insert_text(text.toStdString());
        m_editorViewport->set_suppress_delta_shift(false);
        m_editorViewport->pull_local_selections_from_engine();
        m_editorViewport->viewport()->update();
        return;
    }
    m_engine.insert_text(text.toStdString());
}

void SourceCodeView::setReadOnly(bool ro) {
    m_readOnly = ro;
    if (m_editorController) m_editorController->set_read_only(ro);
}

void SourceCodeView::setVimModeEnabled(bool enabled) {
    if (!m_editorController) return;
    m_editorController->set_vim_mode_enabled(enabled);
    if (!enabled) setEditorMode(GRIDLOCK_KEYMAP_MODE_INSERT);
    else setEditorMode(GRIDLOCK_KEYMAP_MODE_NORMAL);
    emit vimStateChanged();
}

bool SourceCodeView::isVimModeEnabled() const noexcept {
    return m_editorController != nullptr && m_editorController->is_vim_mode_enabled();
}

void SourceCodeView::setModified(bool modified) {
    m_cleanUndoDepth = modified ? (std::numeric_limits<size_t>::max)() : m_engine.history().undo_depth();
    updateModifiedFlag(modified);
}

void SourceCodeView::updateModifiedFlag(bool modified) {
    if (m_isModified == modified) return;
    m_isModified = modified;
    emit modificationStateChanged(modified);
}

void SourceCodeView::undo() {
    if (m_readOnly) return;
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->set_suppress_delta_shift(true);
        const bool ok = m_engine.undo();
        m_editorViewport->set_suppress_delta_shift(false);
        if (ok) {
            m_editorViewport->pull_local_selections_from_engine();
            m_editorViewport->viewport()->update();
            checkCursorAndSelectionSignals();
        }
        return;
    }
    if (m_engine.undo()) checkCursorAndSelectionSignals();
}
void SourceCodeView::redo() {
    if (m_readOnly) return;
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->set_suppress_delta_shift(true);
        const bool ok = m_engine.redo();
        m_editorViewport->set_suppress_delta_shift(false);
        if (ok) {
            m_editorViewport->pull_local_selections_from_engine();
            m_editorViewport->viewport()->update();
            checkCursorAndSelectionSignals();
        }
        return;
    }
    if (m_engine.redo()) checkCursorAndSelectionSignals();
}
void SourceCodeView::cut() { if (!m_readOnly && m_editorController) { m_editorController->cut_to_clipboard(); checkCursorAndSelectionSignals(); } }
void SourceCodeView::copy() { if (m_editorController) m_editorController->copy_to_clipboard(); }
void SourceCodeView::paste() { if (!m_readOnly && m_editorController) { m_editorController->paste_from_clipboard(); checkCursorAndSelectionSignals(); } }
void SourceCodeView::selectAll() {
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->local_selections().set_single({0, m_engine.byte_length()});
        m_editorViewport->push_local_selections_to_engine();
    } else {
        m_engine.select_all();
    }
    checkCursorAndSelectionSignals();
    if (m_editorViewport) m_editorViewport->viewport()->update();
}
int SourceCodeView::blockCount() const noexcept { return static_cast<int>(std::max<size_t>(1, m_engine.line_count())); }

QString SourceCodeView::lineText(int lineOneBased) const {
    if (lineOneBased <= 0 || m_engine.line_count() == 0) return {};
    const size_t ln = static_cast<size_t>(lineOneBased - 1);
    if (ln >= m_engine.line_count()) return {};
    const std::string utf8 = m_engine.line_text(ln);
    return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

bool SourceCodeView::isLineVisible(int lineOneBased) const {
    for (const auto& span : m_hiddenFoldSpans) {
        if (lineOneBased >= span.first && lineOneBased <= span.second) return false;
    }
    return true;
}

int SourceCodeView::cursorLineZeroBased() const {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    return static_cast<int>(m_engine.offset_to_point(sels.primary().active_byte).line);
}

int SourceCodeView::cursorColumnZeroBased() const {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const auto pt = m_engine.offset_to_point(sels.primary().active_byte);
    if (pt.column == 0 || m_engine.line_count() == 0) return 0;
    const std::string sub = m_engine.slice(m_engine.line_range(pt.line).start_byte, pt.column);
    return static_cast<int>(QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size())).size());
}

size_t SourceCodeView::cursorByteOffset() const noexcept {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    return sels.primary().active_byte;
}

void SourceCodeView::setCursorByteOffset(size_t byteOffset) {
    const size_t clamped = m_engine.piece_table().clamp_to_char_boundary_left(
        (std::min)(byteOffset, m_engine.byte_length()));
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->local_selections().set_single(core::editor::SelectionRange::caret(clamped));
    } else {
        m_engine.set_cursor(clamped);
    }
    if (viewport()) viewport()->update();
    checkCursorAndSelectionSignals();
}

void SourceCodeView::setCursorPosition(int lineOneBased, int colZeroBased) {
    setCursorByteOffset(lineColToByteOffset(m_engine, lineOneBased, colZeroBased));
}

void SourceCodeView::setSelectionRange(int startLineOneBased, int startColZeroBased,
                                       int endLineOneBased, int endColZeroBased) {
    const size_t anchor = lineColToByteOffset(m_engine, startLineOneBased, startColZeroBased);
    const size_t active = lineColToByteOffset(m_engine, endLineOneBased, endColZeroBased);
    if (m_editorViewport && m_editorViewport->has_independent_selections()) {
        m_editorViewport->local_selections().set_single({anchor, active});
    } else {
        m_engine.set_selection({anchor, active});
    }
    if (viewport()) viewport()->update();
    checkCursorAndSelectionSignals();
}

QString SourceCodeView::selectedText() const {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const auto primary = sels.primary();
    if (primary.is_caret()) return {};
    const std::string utf8 = m_engine.slice(primary.start_byte(), primary.end_byte() - primary.start_byte());
    return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

QRect SourceCodeView::cursorRect() const {
    if (!m_editorViewport) return {};
    const auto& sels = m_editorViewport->active_selections();
    const QRect vpRect = m_editorViewport->byte_to_cursor_rect(sels.primary().active_byte);
    return viewport() ? QRect(viewport()->mapTo(this, vpRect.topLeft()), vpRect.size()) : vpRect;
}

QRect SourceCodeView::lineCursorRect(int lineOneBased) const {
    if (!m_editorViewport) return {};
    const size_t byteOff = lineColToByteOffset(m_engine, lineOneBased, 0);
    const QRect vpRect = m_editorViewport->byte_to_cursor_rect(byteOff);
    return viewport() ? QRect(viewport()->mapTo(this, vpRect.topLeft()), vpRect.size()) : vpRect;
}

int SourceCodeView::lineTopY(int lineOneBased) const {
    if (!m_editorViewport) return 0;
    const qreal lh = m_editorViewport->layout_cache().line_height();
    const qreal topPad = m_editorViewport->top_padding_px();
    const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const size_t visRow = m_editorViewport->buffer_line_to_visual_row(
        static_cast<size_t>((std::max)(0, lineOneBased - 1)));
    return static_cast<int>(std::round(topPad + static_cast<qreal>(visRow) * lh)) - scrollY;
}

void SourceCodeView::ensureCursorVisible() {
    if (m_editorViewport) m_editorViewport->ensure_primary_caret_visible();
}

void SourceCodeView::centerCursor() {
    if (!m_editorViewport) return;
    QWidget* vp = viewport();
    QScrollBar* vsb = verticalScrollBar();
    if (!vp || !vsb) return;
    const auto& sels = m_editorViewport->active_selections();
    const auto pt = m_engine.offset_to_point(sels.primary().active_byte);
    const qreal lineH = m_editorViewport->layout_cache().line_height();
    const size_t visRow = m_editorViewport->buffer_line_to_visual_row(pt.line);
    const int targetY = static_cast<int>(m_editorViewport->top_padding_px() + static_cast<qreal>(visRow) * lineH) -
                        (std::max)(1, vp->height() / 2);
    vsb->setValue(std::clamp(targetY, 0, vsb->maximum()));
}

QWidget* SourceCodeView::viewport() const noexcept { return m_editorViewport ? m_editorViewport->viewport() : nullptr; }
QScrollBar* SourceCodeView::verticalScrollBar() const noexcept { return m_editorViewport ? m_editorViewport->verticalScrollBar() : nullptr; }
QScrollBar* SourceCodeView::horizontalScrollBar() const noexcept { return m_editorViewport ? m_editorViewport->horizontalScrollBar() : nullptr; }
QMargins SourceCodeView::viewportMargins() const noexcept { return QMargins(lineNumberAreaWidth(), 0, 0, 0); }
void SourceCodeView::setLineWrapMode(LineWrapMode mode) {
    m_lineWrapMode = m_largeFileMode ? NoWrap : mode;
    if (m_editorViewport) {
        m_editorViewport->setWordWrapEnabled(m_lineWrapMode == WidgetWidth);
    }
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::loadFullBufferText(const QString& text, bool markClean) {
    for (auto& bp : m_anchoredBreakpoints) {
        bp.requestedLineOneBased = resolvedBreakpointLine(bp);
        if (bp.anchorId != core::editor::kInvalidAnchorId) {
            (void)m_engine.remove_anchor(bp.anchorId);
            bp.anchorId = core::editor::kInvalidAnchorId;
        }
    }
    m_updatingFromLoad = true;
    m_hasServerInactiveRegions = false;
    m_engine.load_text(text.toStdString());
    refreshLocalIfZeroDimmingFallback();
    rebindBreakpointsAfterLoad();
    if (m_lineNumberArea && !m_cachedRankLocations.empty()) m_lineNumberArea->set_rank_locations(m_cachedRankLocations);

    if (markClean) {
        m_cleanUndoDepth = m_engine.history().undo_depth();
        updateModifiedFlag(false);
    } else {
        m_cleanUndoDepth = (std::numeric_limits<size_t>::max)();
        updateModifiedFlag(true);
    }
    m_lastObservedUndoDepth = m_engine.history().undo_depth();
    m_updatingFromLoad = false;

    syncSubwidgetGeometry();
    refreshPluginLanguageProvidersNow();
    if (!m_largeFileMode && m_foldRefreshTimer) m_foldRefreshTimer->start(150);
    if (!m_currentFilePath.isEmpty()) {
        m_lspSyncTimer->start(250);
        m_gitDiffTimer->start(350);
        if (m_inlayHintTimer) m_inlayHintTimer->start(300);
    }
    if (m_pluginBridge && m_bufferId != 0u && !m_suppressPluginBufferSync &&
        !m_pluginBridge->bufferStore()->isBoundToEngine(m_bufferId)) {
        m_pluginBridge->bufferStore()->syncHostBufferText(m_bufferId, text);
    }
    emit textChanged();
    checkCursorAndSelectionSignals();
    highlightCurrentLine();
}

}  // namespace gridlock::ui
