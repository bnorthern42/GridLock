/**
 * @file SourceCodeViewBufferSync.cpp
 * @brief Plugin buffer-store sync, Git diff/blame gutter computation and hunk revert,
 *        file/language/tab setup, and execution-line navigation for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "EditorRefactorController.hpp"
#include "GitGutterPopovers.hpp"
#include "../../../core/git/GitCommandSafety.hpp"
#include "../../../core/process/TrustedProcessRunner.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QMainWindow>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTemporaryFile>
#include <QThreadPool>

namespace gridlock::ui {

void SourceCodeView::bindEngineToPluginStore() {
    if (m_pluginBridge && m_bufferId != 0u) {
        m_pluginBridge->bufferStore()->bindBufferEngine(m_bufferId, &m_engine);
    }
}

void SourceCodeView::unbindEngineFromPluginStore() {
    if (m_pluginBridge && m_bufferId != 0u && m_sharedEngine.use_count() <= 1) {
        m_pluginBridge->bufferStore()->unbindBufferEngine(m_bufferId, &m_engine);
    }
}

void SourceCodeView::setBufferId(uint64_t bufId) {
    if (m_bufferId == bufId) return;
    unbindEngineFromPluginStore();
    m_bufferId = bufId;
    bindEngineToPluginStore();
}

void SourceCodeView::setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge) {
    if (m_pluginBridge != bridge) {
        unbindEngineFromPluginStore();
        QObject::disconnect(m_pluginBridgeDestroyedConn);
        QObject::disconnect(m_pluginEditorModeConn);
        QObject::disconnect(m_pluginVimModeConn);
        QObject::disconnect(m_pluginLangProvidersConn);
        QObject::disconnect(m_pluginLangDocRefreshConn);
        clearPluginLanguageProviderState();
    }
    m_pluginBridge = bridge;
    if (m_pluginBridge) {
        m_editorMode = m_pluginBridge->keymapEngine()->editorMode();
        m_pluginBridgeDestroyedConn =
            connect(m_pluginBridge, &QObject::destroyed, this, [this]() {
                QObject::disconnect(m_pluginEditorModeConn);
                QObject::disconnect(m_pluginVimModeConn);
                QObject::disconnect(m_pluginLangProvidersConn);
                QObject::disconnect(m_pluginLangDocRefreshConn);
                m_pluginBridge = nullptr;
                clearPluginLanguageProviderState();
            });
        m_pluginEditorModeConn =
            connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::editorModeChanged,
                    this, &SourceCodeView::onPluginEditorModeChanged, Qt::UniqueConnection);
        m_pluginVimModeConn =
            connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::vimModeChanged,
                    this, &SourceCodeView::setVimModeEnabled, Qt::UniqueConnection);
        m_pluginLangProvidersConn =
            connect(m_pluginBridge->languageProviderRegistry(),
                    &core::plugins::LanguageProviderRegistry::providersChanged,
                    this, &SourceCodeView::onPluginLanguageProvidersChanged, Qt::DirectConnection);
        m_pluginLangDocRefreshConn =
            connect(m_pluginBridge->languageProviderRegistry(),
                    &core::plugins::LanguageProviderRegistry::documentRefreshRequested,
                    this, [this](const QString& targetPath) {
                        if (targetPath.isEmpty() || targetPath == m_currentFilePath) {
                            schedulePluginLanguageRefresh();
                        }
                    });
        bindEngineToPluginStore();
        refreshPluginLanguageProvidersNow();
    }
}

void SourceCodeView::onPluginEditorModeChanged(int32_t newMode) { m_editorMode = newMode; }

void SourceCodeView::setEditorMode(int32_t mode) {
    if (mode < 0 || mode >= GRIDLOCK_KEYMAP_MODE_COUNT || m_editorMode == mode) return;
    m_editorMode = mode;
    if (m_pluginBridge) m_pluginBridge->keymapEngine()->setEditorMode(mode, m_bufferId, m_currentFilePath);
}

void SourceCodeView::applyPluginBufferText(const QString& fullText) {
    m_suppressPluginBufferSync = true;
    const bool prevReadOnly = isReadOnly();
    {
        QSignalBlocker blocker(this);
        loadFullBufferText(fullText, true);
        setReadOnly(prevReadOnly);
    }
    m_suppressPluginBufferSync = false;
    syncSubwidgetGeometry();
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (viewport()) viewport()->update();
}

QVector<gridlock::core::plugins::ExtmarkRecord> SourceCodeView::extmarksInLineRange(int startLineOneBased, int endLineOneBased) const {
    if (!m_pluginBridge || m_bufferId == 0u || endLineOneBased < startLineOneBased) return {};
    return m_pluginBridge->bufferStore()->extmarksInRange(
        m_bufferId, static_cast<uint32_t>((std::max)(1, startLineOneBased)), static_cast<uint32_t>((std::max)(1, endLineOneBased)));
}

QVector<gridlock::core::plugins::PluginDiagnosticRecord> SourceCodeView::pluginDiagnosticsForLine(int lineOneBased) const {
    if (!m_pluginBridge || m_bufferId == 0u || lineOneBased <= 0) return {};
    return m_pluginBridge->diagnosticsStore()->diagnosticsForBufferLine(m_bufferId, static_cast<uint32_t>(lineOneBased));
}

void SourceCodeView::syncCursorAndSelectionToPluginStore() {
    if (!m_pluginBridge || m_bufferId == 0u || m_suppressPluginBufferSync ||
        m_pluginBridge->bufferStore()->isBoundToEngine(m_bufferId)) {
        return;
    }
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const auto primary = sels.primary();
    const auto curLine = static_cast<uint32_t>(currentLineNumber());
    const auto curCol = static_cast<uint32_t>(cursorColumnZeroBased());
    uint32_t sl = curLine, sc = curCol, el = curLine, ec = curCol;
    const bool hasSel = !primary.is_caret();
    if (hasSel) {
        const auto sPt = m_engine.offset_to_point(primary.start_byte());
        const auto ePt = m_engine.offset_to_point(primary.end_byte());
        sl = static_cast<uint32_t>(sPt.line + 1);
        sc = static_cast<uint32_t>(sPt.column);
        el = static_cast<uint32_t>(ePt.line + 1);
        ec = static_cast<uint32_t>(ePt.column);
    }
    m_pluginBridge->bufferStore()->syncHostCursorAndSelection(m_bufferId, curLine, curCol, hasSel, sl, sc, el, ec);
}

QString SourceCodeView::computeUnifiedGitDiffForBuffer(
    const QString& filePath, const QString& bufferText, bool isModified) {
    if (filePath.isEmpty()) return {};
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) return {};
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
    const QString workDir = QFileInfo(canonPath).absolutePath();
    auto runGit = [&](const QStringList& args, int* exitOut = nullptr) -> QByteArray {
        core::process::ProcessRequest req;
        req.program = QStringLiteral("git");
        req.args = args;
        req.workingDir = workDir;
        req.trustPolicy = core::process::ProcessTrustPolicy::HardenedUntrustedGitReadOnly;
        req.localePolicy = core::process::ProcessLocalePolicy::MachineParseUtf8;
        req.timeoutMs = 1500;
        req.maxStdoutBytes = 4LL * 1024LL * 1024LL;
        const core::process::ProcessResult res =
            core::process::TrustedProcessRunner::sharedDefault().runBoundedSync(req);
        if (!res.started || res.timedOut) {
            if (exitOut) *exitOut = -1;
            return {};
        }
        if (exitOut) *exitOut = res.exitCode;
        return res.stdoutBytes;
    };
    int lsExit = -1;
    const QString relPath = QString::fromUtf8(runGit(
        {QStringLiteral("-C"), workDir, QStringLiteral("ls-files"),
         QStringLiteral("--full-name"), QStringLiteral("--error-unmatch"), QStringLiteral("--"), canonPath},
        &lsExit)).trimmed();
    if (lsExit != 0 || relPath.isEmpty()) return {};

    if (!isModified) {
        int diffExit = -1;
        const QByteArray out = runGit(
            {QStringLiteral("-C"), workDir, QStringLiteral("diff"),
             QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"),
             QStringLiteral("--no-textconv"), QStringLiteral("-U0"),
             QStringLiteral("HEAD"), QStringLiteral("--"), canonPath},
            &diffExit);
        return (diffExit == 0) ? QString::fromUtf8(out) : QString();
    }

    int showExit = -1;
    QByteArray headBytes = runGit({QStringLiteral("-C"), workDir, QStringLiteral("show"), QStringLiteral("HEAD:") + relPath}, &showExit);
    if (showExit != 0) return {};
    headBytes.replace("\r\n", "\n");
    QTemporaryFile headTmp(QDir::tempPath() + QStringLiteral("/gridlock_git_head_XXXXXX"));
    QTemporaryFile bufTmp(QDir::tempPath() + QStringLiteral("/gridlock_git_buf_XXXXXX"));
    if (!headTmp.open() || !bufTmp.open()) return {};
    headTmp.write(headBytes); headTmp.flush();
    bufTmp.write(bufferText.toUtf8()); bufTmp.flush();

    int noIdxExit = -1;
    const QByteArray diffOut = runGit(
        {QStringLiteral("diff"), QStringLiteral("--no-index"), QStringLiteral("--no-color"),
         QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"), QStringLiteral("-U0"),
         QStringLiteral("--"), headTmp.fileName(), bufTmp.fileName()},
        &noIdxExit);
    return (noIdxExit == 0 || noIdxExit == 1) ? QString::fromUtf8(diffOut) : QString();
}

QHash<int, SourceCodeView::GitLineState> SourceCodeView::parseUnifiedGitDiff(const QString& unifiedDiff) {
    QHash<int, GitLineState> states;
    static const QRegularExpression hunkRe(QStringLiteral("^@@\\s+-(\\d+)(?:,(\\d+))?\\s+\\+(\\d+)(?:,(\\d+))?\\s+@@"), QRegularExpression::MultilineOption);
    for (auto it = hunkRe.globalMatch(unifiedDiff); it.hasNext();) {
        const auto m = it.next();
        const int oldCount = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
        const int newStart = m.captured(3).toInt(), newCount = m.captured(4).isEmpty() ? 1 : m.captured(4).toInt();
        if (newCount > 0 && oldCount == 0) { for (int i = 0; i < newCount; ++i) states.insert(newStart + i, GitLineState::Added); }
        else if (newCount > 0 && oldCount > 0) { for (int i = 0; i < newCount; ++i) states.insert(newStart + i, GitLineState::Modified); }
        else if (newCount == 0 && oldCount > 0) { states.insert((std::max)(1, newStart), GitLineState::Deleted); }
    }
    return states;
}

void SourceCodeView::setGitLineStates(const QHash<int, GitLineState>& states) {
    m_engine.anchors().clear_category(core::editor::AnchorCategory::GitDiff);
    const size_t totalLines = m_engine.line_count();
    for (auto it = states.constBegin(); it != states.constEnd(); ++it) {
        if (it.value() == GitLineState::Unchanged) continue;
        if (it.key() > 0 && static_cast<size_t>(it.key() - 1) < totalLines) {
            const size_t startByte = m_engine.line_range(static_cast<size_t>(it.key() - 1)).start_byte;
            (void)m_engine.create_anchor(startByte, core::editor::Gravity::Right,
                                         core::editor::AnchorCategory::GitDiff,
                                         static_cast<uint64_t>(it.value()));
        }
    }
    if (m_lineNumberArea) m_lineNumberArea->update();
}

QHash<int, SourceCodeView::GitLineState> SourceCodeView::gitLineStatesByLine() const {
    QHash<int, GitLineState> out;
    for (const auto& rec : m_engine.anchors().by_category(core::editor::AnchorCategory::GitDiff)) {
        const int lineOneBased = static_cast<int>(m_engine.offset_to_point(rec.byte_offset).line) + 1;
        if (!out.contains(lineOneBased)) out.insert(lineOneBased, static_cast<GitLineState>(rec.tag));
    }
    return out;
}

SourceCodeView::GitLineState SourceCodeView::gitLineState(int oneBasedLine) const {
    if (oneBasedLine <= 0) return GitLineState::Unchanged;
    const size_t targetZeroLine = static_cast<size_t>(oneBasedLine - 1);
    for (const auto& rec : m_engine.anchors().by_category(core::editor::AnchorCategory::GitDiff)) {
        if (m_engine.offset_to_point(rec.byte_offset).line == targetZeroLine) {
            return static_cast<GitLineState>(rec.tag);
        }
    }
    return GitLineState::Unchanged;
}

void SourceCodeView::refreshGitDiffGutter() {
    if (m_gitDiffTimer) m_gitDiffTimer->stop();
    const quint64 seq = ++m_gitDiffSeq;
    const QString filePath = m_currentFilePath;
    if (m_largeFileMode || filePath.isEmpty()) { setGitLineStates({}); return; }
    const QString bufferText = toPlainText();
    const bool dirty = isModified();
    QPointer<SourceCodeView> self(this);
    QThreadPool::globalInstance()->start([self, seq, filePath, bufferText, dirty]() {
        const QString diff = computeUnifiedGitDiffForBuffer(filePath, bufferText, dirty);
        const auto states = diff.isEmpty() ? QHash<int, GitLineState>{} : parseUnifiedGitDiff(diff);
        const auto hunks = diff.isEmpty() ? QVector<core::git::GitDiffHunk>{}
                                          : core::git::GitGutterWorker::parseUnifiedDiffHunks(diff);
        if (QCoreApplication* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [self, seq, states, hunks]() {
                if (self && self->m_gitDiffSeq.load() == seq) {
                    self->m_gitDiffHunks = hunks;
                    self->setGitLineStates(states);
                }
            }, Qt::QueuedConnection);
        }
    });
}

void SourceCodeView::setGitBlameGutterEnabled(bool enabled) {
    if (m_gitBlameEnabled == enabled) return;
    m_gitBlameEnabled = enabled;
    core::ConfigManager::instance().setShowGitBlameGutter(m_gitBlameEnabled);
    if (!m_gitBlameEnabled) {
        m_gitBlameByLine.clear();
        m_hoveredBlameHash.clear();
        if (m_gitBlameCard) m_gitBlameCard->hide();
    } else {
        refreshGitBlameGutter();
    }
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (auto* mw = qobject_cast<QMainWindow*>(window())) {
        if (QStatusBar* sb = mw->statusBar()) {
            sb->showMessage(
                m_gitBlameEnabled ? tr("Git Blame gutter shown") : tr("Git Blame gutter hidden"),
                2500);
        }
    }
}

void SourceCodeView::setGitBlameByLine(QHash<int, core::git::GitBlameLine> blame) {
    ++m_gitBlameSeq;
    m_gitBlameByLine = std::move(blame);
    syncSubwidgetGeometry();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::toggleGitBlameGutter() {
    setGitBlameGutterEnabled(!m_gitBlameEnabled);
}

void SourceCodeView::refreshGitBlameGutter() {
    if (!m_gitBlameEnabled || m_largeFileMode || m_currentFilePath.isEmpty()) return;
    const quint64 seq = ++m_gitBlameSeq;
    const QString filePath = m_currentFilePath;
    QPointer<SourceCodeView> self(this);
    QThreadPool::globalInstance()->start([self, seq, filePath]() {
        const auto blame = core::git::GitGutterWorker::runGitBlameSync(filePath);
        if (QCoreApplication* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, [self, seq, blame]() {
                if (self && self->m_gitBlameEnabled && self->m_gitBlameSeq.load() == seq) {
                    self->m_gitBlameByLine = blame;
                    if (self->m_lineNumberArea) self->m_lineNumberArea->update();
                }
            }, Qt::QueuedConnection);
        }
    });
}

void SourceCodeView::showGitHunkPopoverAtLine(int lineOneBased) {
    for (const auto& h : m_gitDiffHunks) {
        const int endLine = h.startLine + (std::max)(1, h.lineCount) - 1;
        if (lineOneBased >= h.startLine && lineOneBased <= endLine) {
            if (!m_gitHunkPopover) {
                m_gitHunkPopover = new GitHunkPopover(this);
                connect(m_gitHunkPopover, &GitHunkPopover::revertRequested, this,
                        [this](const core::git::GitDiffHunk& hunk) { revertGitHunk(hunk); });
            }
            const QPoint gp = mapToGlobal(QPoint(lineNumberAreaWidth() + 4, cursorRect().bottom() + 2));
            m_gitHunkPopover->showHunk(h, gp);
            return;
        }
    }
}

bool SourceCodeView::revertGitHunk(const core::git::GitDiffHunk& hunk) {
    if (m_readOnly) return false;
    const auto edit = core::git::GitGutterWorker::computeRevertHunkEdit(m_engine, hunk);
    if (!edit.valid) return false;
    {
        core::editor::BufferEngine::ScopedUndoGroup grp(m_engine, true);
        m_engine.replace_range(edit.startByte, edit.deleteBytes, edit.insertText);
    }
    if (m_editorViewport) m_editorViewport->viewport()->update();
    refreshGitDiffGutter();
    return true;
}

void SourceCodeView::updateSyntaxServiceLanguage() {
    if (!m_treeSitter) return;
    if (m_largeFileMode) {
        m_engine.set_indent_with_spaces(true);
        m_treeSitter->set_language(services::editor::EditorLanguage::PlainText);
        if (m_editorViewport) m_editorViewport->layout_cache().clear_all_base_formats();
        return;
    }
    const QString ext = QFileInfo(m_currentFilePath).suffix().toLower();
    const bool isUnstructuredData = (ext == QStringLiteral("dat") || ext == QStringLiteral("log"));
    if (isUnstructuredData) {
        m_engine.set_indent_with_spaces(true);
        m_treeSitter->set_language(services::editor::EditorLanguage::PlainText);
        if (m_editorViewport) m_editorViewport->layout_cache().clear_all_base_formats();
        return;
    }
    const auto tsCfg = core::ConfigManager::instance().treeSitterConfig();
    const std::string firstLine =
        (m_engine.line_count() > 0) ? m_engine.line_text(0) : std::string();
    const auto detected = services::editor::TreeSitterService::detect_from_filename_and_shebang(
        m_currentFilePath.toStdString(), firstLine, &tsCfg);
    const auto resolved = (detected != services::editor::EditorLanguage::PlainText) ? detected : m_languageMode;
    m_engine.set_indent_with_spaces(resolved != services::editor::EditorLanguage::Makefile);
    if (!m_dataDocHighlightingEnabled &&
        services::editor::TreeSitterService::is_data_doc_language(resolved)) {
        m_treeSitter->set_language(services::editor::EditorLanguage::PlainText);
        if (m_editorViewport) {
            m_editorViewport->layout_cache().clear_all_base_formats();
            m_editorViewport->viewport()->update();
        }
        return;
    }
    m_treeSitter->set_language(resolved);
}

void SourceCodeView::setCurrentFile(const QString& filePath) {
    m_probedCodeActionsByZeroLine.clear();
    m_pendingProbeZeroLineBySeq.clear();
    m_lastGpuSkipHintPath.clear();
    const QFileInfo fi(filePath);
    m_currentFilePath = (!filePath.isEmpty() && fi.exists() && !fi.canonicalFilePath().isEmpty()) ? fi.canonicalFilePath() : filePath;
    m_fileInGitRepo = core::git::GitGutterWorker::isFileInGitRepo(m_currentFilePath);
    m_gitBlameByLine.clear();
    m_gitDiffHunks.clear();
    core::WorkspaceEditApplier::registerOpenBuffer(m_currentFilePath, &m_engine);
    const bool plainData = isPlainDataFile(m_currentFilePath);
    const qint64 limit = plainData ? (256 * 1024) : kLargeFileThresholdBytes;
    if (fi.exists() && fi.size() >= limit) setLargeFileMode(true);
    if (!m_currentFilePath.isEmpty()) {
        const auto tsCfg = core::ConfigManager::instance().treeSitterConfig();
        const std::string firstLine =
            (m_engine.line_count() > 0) ? m_engine.line_text(0) : std::string();
        m_languageMode = services::editor::TreeSitterService::detect_from_filename_and_shebang(
            m_currentFilePath.toStdString(), firstLine, &tsCfg);
    }
    updateSyntaxServiceLanguage();
    if (m_largeFileMode) return;
    if (!plainData && !m_currentFilePath.isEmpty()) {
        setDiagnostics(core::FortlsLspClient::isFortranFile(m_currentFilePath)
                           ? core::FortlsLspClient::instance().cachedDiagnosticsForFile(m_currentFilePath)
                           : core::ClangdLspClient::instance().cachedDiagnosticsForFile(m_currentFilePath));
        if (!toPlainText().trimmed().isEmpty()) syncLspDocument();
    }
    if (!plainData) {
        refreshGitDiffGutter();
        if (m_gitBlameEnabled) refreshGitBlameGutter();
        refreshPluginLanguageProvidersNow();
        refreshFoldRegions();
    }
}

void SourceCodeView::setTabWidth(int spaces) { m_tabWidth = std::clamp(spaces, 1, 16); updateTabStopDistance(); }

void SourceCodeView::updateTabStopDistance() {
    m_engine.set_tab_width(static_cast<size_t>((std::max)(1, m_tabWidth)));
    if (m_editorViewport) {
        m_editorViewport->layout_cache().set_tab_width(m_engine.tab_width());
        m_editorViewport->viewport()->update();
    }
}

void SourceCodeView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (!event) return;
    if (event->type() == QEvent::FontChange && m_editorViewport) {
        m_editorViewport->set_editor_font(font());
        updateTabStopDistance();
        syncSubwidgetGeometry();
    } else if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
        dismissSymbolHoverCard();
    }
}

void SourceCodeView::hideEvent(QHideEvent* event) {
    if (m_hoverTimer) m_hoverTimer->stop();
    dismissSymbolHoverCard();
    dismissDiagnosticHoverCard();
    dismissSnippetHoverCard();
    m_lastHoveredWord.clear();
    QWidget::hideEvent(event);
}

void SourceCodeView::focusOutEvent(QFocusEvent* event) {
    if (m_hoverTimer) m_hoverTimer->stop();
    dismissSymbolHoverCard();
    QWidget::focusOutEvent(event);
}

void SourceCodeView::setLanguageMode(LanguageMode mode) { m_languageMode = mode; updateSyntaxServiceLanguage(); }
void SourceCodeView::setRainbowBracketsEnabled(bool enabled) {
    m_rainbowBracketsEnabled = enabled;
    if (m_editorViewport) m_editorViewport->set_rainbow_brackets_enabled(enabled);
    if (viewport()) viewport()->update();
}
void SourceCodeView::setDataDocHighlightingEnabled(bool enabled) {
    m_dataDocHighlightingEnabled = enabled;
    updateSyntaxServiceLanguage();
    if (m_treeSitter && enabled) m_treeSitter->rehighlight();
    if (viewport()) viewport()->update();
}
void SourceCodeView::setShowWhitespaceEnabled(bool enabled) {
    m_showWhitespaceEnabled = enabled;
    if (m_editorViewport) m_editorViewport->set_show_whitespace(enabled);
    if (viewport()) viewport()->update();
}
void SourceCodeView::rehighlightDocument() {
    updateSyntaxServiceLanguage();
    if (m_treeSitter) m_treeSitter->rehighlight();
    if (viewport()) viewport()->update();
}
int SourceCodeView::currentLineNumber() const {
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    return static_cast<int>(m_engine.offset_to_point(sels.primary().active_byte).line) + 1;
}

void SourceCodeView::toggleLineComment() {
    (void)EditorRefactorController::toggleLineComment(this);
}

void SourceCodeView::setExecutionLineOnly(int lineOneBased) {
    if (lineOneBased > 0) unfoldEnclosingLine(lineOneBased);
    m_executionLine = (lineOneBased > 0) ? lineOneBased : -1;
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (viewport()) viewport()->update();
}

void SourceCodeView::highlightExecutionLine(int lineOneBased) {
    if (lineOneBased <= 0) { setExecutionLineOnly(-1); return; }
    unfoldEnclosingLine(lineOneBased);
    m_executionLine = lineOneBased;
    const size_t targetLn = (std::min)(static_cast<size_t>(lineOneBased - 1), m_engine.line_count() - 1);
    setCursorByteOffset(m_engine.line_range(targetLn).start_byte);
    ensureCursorVisible();
    centerCursor();
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (viewport()) viewport()->update();
}

void SourceCodeView::highlightCurrentLine(int lineNumber) { highlightExecutionLine(lineNumber); }
void SourceCodeView::setExecutionLine(int lineOneBased) { highlightExecutionLine(lineOneBased); }

void SourceCodeView::selectSourceLine(int lineOneBased) {
    if (lineOneBased > 0) { highlightExecutionLine(lineOneBased); emit sourceLineSelected(lineOneBased); }
}

void SourceCodeView::goToLine(int lineOneBased) {
    if (lineOneBased <= 0 || m_engine.line_count() == 0) return;
    unfoldEnclosingLine(lineOneBased);
    const size_t targetLn = (std::min)(static_cast<size_t>(lineOneBased - 1), m_engine.line_count() - 1);
    setCursorByteOffset(m_engine.line_range(targetLn).start_byte);
    ensureCursorVisible();
    centerCursor();
    m_editorViewport->viewport()->update();
}

}  // namespace gridlock::ui
