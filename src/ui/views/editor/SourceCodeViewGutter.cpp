/**
 * @file SourceCodeViewGutter.cpp
 * @brief Out-of-line gutter widget, Git diff buffer helper, and breakpoint mutators for SourceCodeView.
 */

#include "SourceCodeView.hpp"

#include <algorithm>
#include <limits>

#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QMouseEvent>
#include <QProcess>
#include <QTemporaryFile>
#include <QTextBlock>
#include <QTextCursor>

namespace gridlock::ui {

LineNumberArea::LineNumberArea(SourceCodeView* editor)
    : QWidget(editor), sourceCodeView(editor) {
    setMouseTracking(true);
}

QSize LineNumberArea::sizeHint() const {
    return QSize(sourceCodeView->lineNumberAreaWidth(), 0);
}

void LineNumberArea::paintEvent(QPaintEvent* event) {
    sourceCodeView->lineNumberAreaPaintEvent(event);
}

void LineNumberArea::mousePressEvent(QMouseEvent* event) {
    sourceCodeView->lineNumberAreaMousePressEvent(event);
}

void LineNumberArea::mouseReleaseEvent(QMouseEvent* event) {
    sourceCodeView->lineNumberAreaMouseReleaseEvent(event);
}

void LineNumberArea::mouseMoveEvent(QMouseEvent* event) {
    sourceCodeView->lineNumberAreaMouseMoveEvent(event);
}

void LineNumberArea::leaveEvent(QEvent* event) {
    sourceCodeView->lineNumberAreaLeaveEvent(event);
}

void LineNumberArea::contextMenuEvent(QContextMenuEvent* event) {
    if (event) {
        event->accept();
    }
}

QString SourceCodeView::computeUnifiedGitDiffForBuffer(
    const QString& filePath, const QString& bufferText, bool isModified) {
    if (filePath.isEmpty()) return {};
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) return {};
    const QString canonPath = fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
    const QString workDir = QFileInfo(canonPath).absolutePath();
    auto runGit = [&](const QStringList& args, int* exitOut = nullptr) -> QByteArray {
        QProcess proc;
        proc.setWorkingDirectory(workDir);
        proc.setProcessChannelMode(QProcess::SeparateChannels);
        proc.start(QStringLiteral("git"), args);
        if (!proc.waitForFinished(1500)) {
            proc.kill();
            proc.waitForFinished(200);
            if (exitOut) *exitOut = -1;
            return {};
        }
        if (exitOut) *exitOut = proc.exitCode();
        return proc.readAllStandardOutput();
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
             QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-U0"),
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
    headTmp.write(headBytes);
    headTmp.flush();
    bufTmp.write(bufferText.toUtf8());
    bufTmp.flush();

    int noIdxExit = -1;
    const QByteArray diffOut = runGit(
        {QStringLiteral("diff"), QStringLiteral("--no-index"), QStringLiteral("--no-color"),
         QStringLiteral("--no-ext-diff"), QStringLiteral("-U0"), QStringLiteral("--"),
         headTmp.fileName(), bufTmp.fileName()},
        &noIdxExit);
    return (noIdxExit == 0 || noIdxExit == 1) ? QString::fromUtf8(diffOut) : QString();
}

int SourceCodeView::gutterLineAtY(int y, int* outTop, int* outBottom) const {
    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    while (block.isValid()) {
        if (block.isVisible() && y >= top && y <= bottom) {
            if (outTop) *outTop = top;
            if (outBottom) *outBottom = bottom;
            return blockNumber + 1;
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
    return -1;
}

void SourceCodeView::lineNumberAreaMouseReleaseEvent(QMouseEvent* event) {
    if (event) event->accept();
    if (!event || event->button() != Qt::LeftButton || (!m_pcDragCandidate && !m_draggingExecutionPc)) return;
    const int releaseLine = gutterLineAtY(event->pos().y());
    const int targetLine = (releaseLine > 0) ? releaseLine : m_dragTargetLine;
    const bool wasDragging = m_draggingExecutionPc;
    m_pcDragCandidate = false;
    m_draggingExecutionPc = false;
    m_dragTargetLine = -1;
    if (m_lineNumberArea) {
        m_lineNumberArea->setCursor(Qt::ArrowCursor);
        m_lineNumberArea->update();
    }
    if (viewport()) viewport()->update();
    if (wasDragging && targetLine > 0 && targetLine != m_executionLine) {
        emit jumpToLineRequested(m_currentFilePath, targetLine);
    } else if (!wasDragging && m_executionLine > 0) {
        toggleBreakpoint(m_executionLine);
    }
}

void SourceCodeView::lineNumberAreaLeaveEvent(QEvent* event) {
    Q_UNUSED(event);
    if (!m_draggingExecutionPc) {
        setHoveredGutterLine(-1);
        if (m_lineNumberArea) m_lineNumberArea->setCursor(Qt::ArrowCursor);
    }
}

void SourceCodeView::setBreakpointEnabled(int lineOneBased, bool enabled) {
    if (lineOneBased <= 0 || !hasBreakpoint(lineOneBased)) return;
    BreakpointVisualInfo info = breakpointInfoForLine(lineOneBased);
    info.enabled = enabled;
    m_breakpointInfo.insert(lineOneBased, info);
    highlightCurrentLine();
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased));
        m_lineNumberArea->update();
    }
    emit breakpointEnabledToggled(m_currentFilePath, lineOneBased, enabled);
}

void SourceCodeView::setTemporaryBreakpoint(int lineOneBased, int rankFilter, const QString& condition) {
    if (lineOneBased <= 0) return;
    const int normRank = (rankFilter < 0) ? -1 : rankFilter;
    const QString cleanCond = condition.trimmed();
    BreakpointVisualInfo info = m_breakpointInfo.value(lineOneBased);
    info.rankFilter = normRank;
    info.condition = cleanCond;
    info.enabled = true;
    info.temporary = true;
    m_breakpointInfo.insert(lineOneBased, info);
    m_breakpoints.insert(lineOneBased, cleanCond);
    m_breakpointSuspendScopes.insert(lineOneBased, (normRank >= 0) ? QStringLiteral("Rank") : QStringLiteral("All"));
    highlightCurrentLine();
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased));
        m_lineNumberArea->update();
    }
    emit temporaryBreakpointInserted(m_currentFilePath, lineOneBased, cleanCond, normRank);
}

void SourceCodeView::setBreakpointCommands(int lineOneBased, const QStringList& commands) {
    if (lineOneBased <= 0 || !hasBreakpoint(lineOneBased)) return;
    QStringList cleaned;
    for (const QString& ln : commands) {
        if (const QString t = ln.trimmed(); !t.isEmpty()) cleaned.append(t);
    }
    BreakpointVisualInfo info = breakpointInfoForLine(lineOneBased);
    info.commands = cleaned;
    m_breakpointInfo.insert(lineOneBased, info);
    if (m_lineNumberArea) {
        if (m_hoveredGutterLine == lineOneBased) m_lineNumberArea->setToolTip(breakpointTooltipForLine(lineOneBased));
        m_lineNumberArea->update();
    }
    emit breakpointCommandsChanged(m_currentFilePath, lineOneBased, cleaned);
}

void SourceCodeView::removeBreakpointQuietly(int lineOneBased) {
    if (lineOneBased <= 0 || !m_breakpoints.contains(lineOneBased)) return;
    m_breakpoints.remove(lineOneBased);
    m_breakpointSuspendScopes.remove(lineOneBased);
    m_breakpointInfo.remove(lineOneBased);
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

bool SourceCodeView::isInFoldLane(int gutterX) const {
    return gutterX >= (lineNumberAreaWidth() - gutterFoldLaneWidth() - 4);
}

void SourceCodeView::refreshFoldRegions() {
    if (m_foldRefreshTimer) m_foldRefreshTimer->stop();
    if (m_largeFileMode) {
        if (!m_foldRegions.isEmpty() || !m_foldedStartLines.isEmpty()) {
            m_foldRegions.clear();
            m_foldRegionEndByStart.clear();
            m_foldedStartLines.clear();
            applyFoldVisibility();
        }
        return;
    }

    auto lang = core::utils::SourceCodeFoldEngine::detectLanguage(m_currentFilePath);
    if (lang == core::utils::FoldLanguage::PlainText &&
        (m_currentFilePath.isEmpty() || languageMode() == LanguageMode::Cpp)) {
        lang = core::utils::FoldLanguage::Cpp;
    }

    m_foldRegions = core::utils::SourceCodeFoldEngine::computeFoldRegions(toPlainText(), lang);
    m_foldRegionEndByStart.clear();
    m_foldRegionEndByStart.reserve(m_foldRegions.size());
    for (const auto& r : m_foldRegions) {
        m_foldRegionEndByStart.insert(r.startLine, r.endLine);
    }

    // Prune any previously folded start lines that no longer match a valid region.
    QSet<int> validFolded;
    for (int startLn : m_foldedStartLines) {
        if (m_foldRegionEndByStart.contains(startLn)) validFolded.insert(startLn);
    }
    m_foldedStartLines = std::move(validFolded);
    applyFoldVisibility();
}

void SourceCodeView::applyFoldVisibility() {
    if (!document()) return;
    QVector<QPair<int, int>> hiddenSpans;
    hiddenSpans.reserve(m_foldedStartLines.size());
    for (int startLn : m_foldedStartLines) {
        const int endLn = m_foldRegionEndByStart.value(startLn, 0);
        if (endLn > startLn) hiddenSpans.append({startLn + 1, endLn});
    }
    std::sort(hiddenSpans.begin(), hiddenSpans.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });

    int spanIdx = 0;
    int activeMaxEnd = -1;
    bool changed = false;
    for (QTextBlock blk = document()->begin(); blk.isValid(); blk = blk.next()) {
        const int lineNum = blk.blockNumber() + 1;
        while (spanIdx < hiddenSpans.size() && hiddenSpans.at(spanIdx).first <= lineNum) {
            activeMaxEnd = std::max(activeMaxEnd, hiddenSpans.at(spanIdx).second);
            ++spanIdx;
        }
        const bool shouldBeVisible = (lineNum > activeMaxEnd);
        if (blk.isVisible() != shouldBeVisible) {
            blk.setVisible(shouldBeVisible);
            changed = true;
        }
    }
    if (changed) {
        document()->markContentsDirty(0, std::max(1, document()->characterCount()));
        updateLineNumberAreaWidth(0);
    }
    if (m_lineNumberArea) m_lineNumberArea->update();
    if (viewport()) viewport()->update();
}

bool SourceCodeView::isFoldableLine(int lineOneBased) const {
    return m_foldRegionEndByStart.contains(lineOneBased);
}

bool SourceCodeView::isLineFolded(int lineOneBased) const {
    return m_foldedStartLines.contains(lineOneBased);
}

bool SourceCodeView::foldBlockAtLine(int lineOneBased) {
    if (lineOneBased <= 0) return false;
    int targetStart = -1;
    if (m_foldRegionEndByStart.contains(lineOneBased) && !m_foldedStartLines.contains(lineOneBased)) {
        targetStart = lineOneBased;
    } else {
        int bestSpan = std::numeric_limits<int>::max();
        for (const auto& r : m_foldRegions) {
            if (r.startLine <= lineOneBased && lineOneBased <= r.endLine &&
                !m_foldedStartLines.contains(r.startLine)) {
                const int span = r.endLine - r.startLine;
                if (span < bestSpan || (span == bestSpan && r.startLine > targetStart)) {
                    bestSpan = span;
                    targetStart = r.startLine;
                }
            }
        }
    }
    if (targetStart <= 0) return false;
    m_foldedStartLines.insert(targetStart);
    applyFoldVisibility();
    const int curLine = getCurrentLineNumber();
    const int endLine = m_foldRegionEndByStart.value(targetStart, 0);
    if (curLine > targetStart && curLine <= endLine) {
        if (QTextBlock hdr = document()->findBlockByNumber(targetStart - 1); hdr.isValid()) {
            setTextCursor(QTextCursor(hdr));
        }
    }
    return true;
}

bool SourceCodeView::unfoldBlockAtLine(int lineOneBased) {
    if (lineOneBased <= 0) return false;
    int targetStart = -1;
    if (m_foldedStartLines.contains(lineOneBased)) {
        targetStart = lineOneBased;
    } else {
        int bestSpan = std::numeric_limits<int>::max();
        for (int startLn : m_foldedStartLines) {
            const int endLn = m_foldRegionEndByStart.value(startLn, 0);
            if (startLn <= lineOneBased && lineOneBased <= endLn) {
                const int span = endLn - startLn;
                if (span < bestSpan || (span == bestSpan && startLn > targetStart)) {
                    bestSpan = span;
                    targetStart = startLn;
                }
            }
        }
    }
    if (targetStart <= 0) return false;
    m_foldedStartLines.remove(targetStart);
    applyFoldVisibility();
    return true;
}

bool SourceCodeView::toggleFoldAtLine(int lineOneBased) {
    return isLineFolded(lineOneBased) ? unfoldBlockAtLine(lineOneBased) : foldBlockAtLine(lineOneBased);
}

void SourceCodeView::foldAll() {
    if (m_foldRegionEndByStart.isEmpty()) return;
    for (auto it = m_foldRegionEndByStart.constBegin(); it != m_foldRegionEndByStart.constEnd(); ++it) {
        m_foldedStartLines.insert(it.key());
    }
    applyFoldVisibility();
}

void SourceCodeView::unfoldAll() {
    if (m_foldedStartLines.isEmpty()) return;
    m_foldedStartLines.clear();
    applyFoldVisibility();
}

void SourceCodeView::unfoldEnclosingLine(int lineOneBased) {
    if (lineOneBased <= 0 || m_foldedStartLines.isEmpty()) return;
    bool changed = false;
    QVector<int> toUnfold;
    for (int startLn : m_foldedStartLines) {
        const int endLn = m_foldRegionEndByStart.value(startLn, 0);
        if (startLn < lineOneBased && lineOneBased <= endLn) {
            toUnfold.append(startLn);
        }
    }
    for (int startLn : toUnfold) {
        m_foldedStartLines.remove(startLn);
        changed = true;
    }
    if (changed) applyFoldVisibility();
}

void SourceCodeView::setExecutionLine(int lineOneBased) {
    highlightExecutionLine(lineOneBased);
}

void SourceCodeView::goToLine(int lineOneBased) {
    if (lineOneBased <= 0 || !document()) return;
    unfoldEnclosingLine(lineOneBased);
    if (QTextBlock block = document()->findBlockByNumber(lineOneBased - 1); block.isValid()) {
        setTextCursor(QTextCursor(block));
        ensureCursorVisible();
        centerCursor();
    }
}

}  // namespace gridlock::ui
