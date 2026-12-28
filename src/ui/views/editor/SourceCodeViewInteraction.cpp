/**
 * @file SourceCodeViewInteraction.cpp
 * @brief Interactive input routing, context menus, viewport overlays, inline variable ghosts,
 *        LSP navigation/completion, Git diff parsing, and plugin bridge hooks for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "EditorRefactorController.hpp"
#include "GitGutterPopovers.hpp"
#include "SnippetHoverCard.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../../core/utils/ErrorLog.hpp"
#include "../../../core/utils/SafeFileLoader.hpp"
#include "../../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "LspCodeActionPopup.hpp"
#include "LspDiagnosticHoverCard.hpp"
#include "LspSignaturePopup.hpp"
#include "SourceCodeEditingHelpers.hpp"

#include <QtWidgets>

#include <algorithm>
#include <cmath>
#include <memory>

namespace gridlock::ui {

namespace {
bool isCppKeywordToken(const QString& tok) {
    static const QSet<QString> kKw = {
        QStringLiteral("auto"), QStringLiteral("bool"), QStringLiteral("break"), QStringLiteral("case"),
        QStringLiteral("catch"), QStringLiteral("char"), QStringLiteral("class"), QStringLiteral("const"),
        QStringLiteral("constexpr"), QStringLiteral("continue"), QStringLiteral("default"), QStringLiteral("delete"),
        QStringLiteral("do"), QStringLiteral("double"), QStringLiteral("else"), QStringLiteral("enum"),
        QStringLiteral("explicit"), QStringLiteral("extern"), QStringLiteral("false"), QStringLiteral("float"),
        QStringLiteral("for"), QStringLiteral("if"), QStringLiteral("include"), QStringLiteral("inline"),
        QStringLiteral("int"), QStringLiteral("long"), QStringLiteral("namespace"), QStringLiteral("new"),
        QStringLiteral("nullptr"), QStringLiteral("override"), QStringLiteral("private"), QStringLiteral("protected"),
        QStringLiteral("public"), QStringLiteral("return"), QStringLiteral("short"), QStringLiteral("signed"),
        QStringLiteral("sizeof"), QStringLiteral("static"), QStringLiteral("std"), QStringLiteral("struct"),
        QStringLiteral("switch"), QStringLiteral("template"), QStringLiteral("this"), QStringLiteral("true"),
        QStringLiteral("typedef"), QStringLiteral("typename"), QStringLiteral("unsigned"), QStringLiteral("using"),
        QStringLiteral("virtual"), QStringLiteral("void"), QStringLiteral("volatile"), QStringLiteral("while")};
    return kKw.contains(tok);
}

QString maskCommentsAndStringsPreservingOffsets(const QString& line) {
    QString out = line;
    bool inStr = false, inChr = false;
    for (int i = 0; i < out.size(); ++i) {
        const char16_t c = out[i].unicode();
        if (!inStr && !inChr && c == u'/' && i + 1 < out.size() && out[i + 1] == QLatin1Char('/')) {
            for (int j = i; j < out.size(); ++j) out[j] = QLatin1Char(' ');
            break;
        }
        if (!inChr && c == u'"') { inStr = !inStr; out[i] = QLatin1Char(' '); continue; }
        if (!inStr && c == u'\'') { inChr = !inChr; out[i] = QLatin1Char(' '); continue; }
        if (inStr || inChr) {
            if (c == u'\\' && i + 1 < out.size()) { out[i] = QLatin1Char(' '); out[++i] = QLatin1Char(' '); }
            else out[i] = QLatin1Char(' ');
        }
    }
    return out;
}

}  // namespace

QString extractMemberExprAtColumn(const QString& lineText, int colInBlock, bool strictHover) {
    if (lineText.isEmpty() || colInBlock < 0 || colInBlock > lineText.size()) return QString();
    const QString clean = maskCommentsAndStringsPreservingOffsets(lineText);
    if (strictHover && (colInBlock >= clean.size() || clean[colInBlock].isSpace())) return QString();

    static const QRegularExpression kFullChainRe(
        QStringLiteral(R"(\b[A-Za-z_][A-Za-z0-9_]*(?:\[[^\]]*\])*(?:(?:\.|->)[A-Za-z_][A-Za-z0-9_]*(?:\[[^\]]*\])*)*)"));
    static const QRegularExpression kCallSuffixRe(QStringLiteral(R"(^\s*\()"));
    static const QRegularExpression kLastSegRe(QStringLiteral(R"((?:\.|->)[A-Za-z_][A-Za-z0-9_]*(?:\[[^\]]*\])*$)"));
    static const QRegularExpression kSegRe(
        QStringLiteral(R"((?:^|\.|->)[A-Za-z_][A-Za-z0-9_]*(?:\[[^\]]*\])*)"));

    for (auto it = kFullChainRe.globalMatch(clean); it.hasNext();) {
        const auto m = it.next();
        const int start = m.capturedStart(0), end = m.capturedEnd(0);
        if (colInBlock < start || (strictHover ? (colInBlock >= end) : (colInBlock > end))) continue;

        QString expr = lineText.mid(start, end - start);
        if (kCallSuffixRe.match(clean.mid(end)).hasMatch()) {
            const auto lastSeg = kLastSegRe.match(expr);
            if (!lastSeg.hasMatch()) return QString();
            expr.truncate(lastSeg.capturedStart(0));
        } else if (strictHover) {
            const int relCol = colInBlock - start;
            for (auto sit = kSegRe.globalMatch(expr); sit.hasNext();) {
                const auto sm = sit.next();
                if (relCol < sm.capturedEnd(0)) { expr.truncate(sm.capturedEnd(0)); break; }
            }
        }

        bool isNum = false;
        expr.toDouble(&isNum);
        const QString rootIdent = expr.section(QRegularExpression(QStringLiteral(R"([.\-\[])")), 0, 0);
        if (isNum || expr.isEmpty() || isCppKeywordToken(expr) || isCppKeywordToken(rootIdent)) return QString();
        return expr;
    }
    return QString();
}

QMenu* SourceCodeView::createStandardContextMenu() {
    auto* menu = new QMenu(this);
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const bool hasSel = !sels.primary().is_caret();
    QAction* undoAct = menu->addAction(tr("&Undo"), this, &SourceCodeView::undo);
    undoAct->setEnabled(!m_readOnly && m_engine.can_undo());
    QAction* redoAct = menu->addAction(tr("&Redo"), this, &SourceCodeView::redo);
    redoAct->setEnabled(!m_readOnly && m_engine.can_redo());
    menu->addSeparator();
    QAction* cutAct = menu->addAction(tr("Cu&t"), this, &SourceCodeView::cut);
    cutAct->setEnabled(!m_readOnly && hasSel);
    QAction* copyAct = menu->addAction(tr("&Copy"), this, &SourceCodeView::copy);
    copyAct->setEnabled(hasSel);
    QAction* pasteAct = menu->addAction(tr("&Paste"), this, &SourceCodeView::paste);
    pasteAct->setEnabled(!m_readOnly);
    menu->addSeparator();
    menu->addAction(tr("Select &All"), this, &SourceCodeView::selectAll);
    return menu;
}

bool SourceCodeView::shouldOpenEditorContextMenuAt(const QPoint& pos) const {
    return pos.x() >= lineNumberAreaWidth() && !(m_lineNumberArea && m_lineNumberArea->geometry().contains(pos));
}

QString SourceCodeView::detectStructOrClassAtLine(const QString& lineText) {
    static const QRegularExpression kTypeRe(
        QStringLiteral(R"(^\s*(?:template\s*<[^>]*>\s*)?(?:typedef\s+)?(?:struct|class)\s+(?:\[\[[^\]]*\]\]\s*)?([A-Za-z_][A-Za-z0-9_]*)\b)"));
    const auto m = kTypeRe.match(lineText);
    return m.hasMatch() ? m.captured(1) : QString();
}

QString SourceCodeView::wordUnderViewPos(const QPoint& viewPos, int* outLineOneBased, int* outColUtf16) const {
    QWidget* vp = viewport();
    const QPoint vpPos = vp ? vp->mapFrom(this, viewPos) : viewPos;
    const size_t byteOff = m_editorViewport ? m_editorViewport->point_to_byte(vpPos) : 0u;
    const auto pt = m_engine.offset_to_point(byteOff);
    const int ln1 = static_cast<int>(pt.line) + 1;
    const QString line = lineText(ln1);
    int col16 = 0;
    if (pt.column > 0 && pt.line < m_engine.line_count()) {
        const std::string sub = m_engine.slice(m_engine.line_range(pt.line).start_byte, pt.column);
        col16 = static_cast<int>(QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size())).size());
    }
    col16 = std::clamp(col16, 0, static_cast<int>(line.size()));
    if (outLineOneBased) *outLineOneBased = ln1;
    if (outColUtf16) *outColUtf16 = col16;
    if (line.isEmpty()) return {};

    auto isWordChar = [](char16_t c) { return QChar::isLetterOrNumber(c) || c == u'_'; };
    int idx = col16;
    if (idx == line.size() || !isWordChar(line[idx].unicode())) {
        if (idx > 0 && isWordChar(line[idx - 1].unicode())) --idx;
        else return {};
    }
    int start = idx;
    while (start > 0 && isWordChar(line[start - 1].unicode())) --start;
    int end = idx + 1;
    while (end < line.size() && isWordChar(line[end].unicode())) ++end;
    return line.mid(start, end - start);
}

QMenu* SourceCodeView::createEditorContextMenuAt(const QPoint& editorPos) {
    if (!shouldOpenEditorContextMenuAt(editorPos)) return nullptr;
    int clickedLine = 1;
    int clickedCol = 0;
    const QString wordAtPos = wordUnderViewPos(editorPos, &clickedLine, &clickedCol);
    const QString line = lineText(clickedLine);
    const QString selected = selectedText().replace(QLatin1Char('\n'), QLatin1Char(' ')).trimmed();
    QString exprTok = selected;
    if (exprTok.isEmpty() && !line.isEmpty()) exprTok = extractMemberExprAtColumn(line, clickedCol, false);
    QString structType = detectStructOrClassAtLine(line);
    if (structType.isEmpty() && !exprTok.isEmpty()) {
        static const QRegularExpression kAllStructs(QStringLiteral(R"(\b(?:struct|class)\s+([A-Za-z_][A-Za-z0-9_]*)\b)"));
        for (auto it = kAllStructs.globalMatch(toPlainText()); it.hasNext();) {
            const QString tn = it.next().captured(1);
            if (tn == exprTok) { structType = tn; break; }
        }
    }
    bool isNum = false; exprTok.toDouble(&isNum);
    if (isNum || isCppKeywordToken(exprTok)) exprTok.clear();
    QString calcTok = selected.isEmpty() ? wordAtPos.trimmed() : selected;
    if (!calcTok.isEmpty() && m_inlineVarValues.contains(calcTok)) calcTok = m_inlineVarValues.value(calcTok);

    auto* menu = new QMenu(this);
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const bool hasSel = !sels.primary().is_caret();

    // Top-level clipboard + Edit submenu (4 items total).
    QAction* cutAct = menu->addAction(tr("Cu&t"), this, &SourceCodeView::cut);
    cutAct->setEnabled(!m_readOnly && hasSel);
    QAction* copyAct = menu->addAction(tr("&Copy"), this, &SourceCodeView::copy);
    copyAct->setEnabled(hasSel);
    QAction* pasteAct = menu->addAction(tr("&Paste"), this, &SourceCodeView::paste);
    pasteAct->setEnabled(!m_readOnly);
    QMenu* editSub = menu->addMenu(tr("Edit"));
    editSub->setObjectName(QStringLiteral("editorContextEditMenu"));
    QAction* undoAct = editSub->addAction(tr("&Undo"), this, &SourceCodeView::undo);
    undoAct->setEnabled(!m_readOnly && m_engine.can_undo());
    QAction* redoAct = editSub->addAction(tr("&Redo"), this, &SourceCodeView::redo);
    redoAct->setEnabled(!m_readOnly && m_engine.can_redo());
    editSub->addSeparator();
    QAction* delAct = editSub->addAction(tr("&Delete"), this, [this]() {
        if (m_readOnly || !m_editorController) return;
        QKeyEvent delEv(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
        (void)m_editorController->dispatch_key_press(&delEv);
        checkCursorAndSelectionSignals();
    });
    delAct->setEnabled(!m_readOnly && hasSel);
    editSub->addAction(tr("Select &All"), this, &SourceCodeView::selectAll);
    if (core::ConfigManager::instance().minimapEnabled()) {
        editSub->addSeparator();
        QAction* minimapAct = editSub->addAction(tr("Show Code Minimap"));
        minimapAct->setObjectName(QStringLiteral("editorContextToggleMinimap"));
        minimapAct->setCheckable(true);
        minimapAct->setChecked(core::ConfigManager::instance().minimapVisible());
        connect(minimapAct, &QAction::toggled, this, [](bool visible) {
            core::ConfigManager::instance().setMinimapVisible(visible);
        });
    }

    QVector<core::utils::LspDiagnostic> spanDiags;
    int spanMinCol = -1;
    int spanMaxCol = 0;
    for (const auto& d : diagnostics()) {
        if (d.line != clickedLine || d.message.trimmed().isEmpty()) continue;
        const int sc = (std::max)(0, d.column);
        const int ec = (std::max)(sc, d.endColumn);
        const bool overlapsToken = (d.column < 0) || (clickedCol >= (std::max)(0, sc - 1) && clickedCol <= ec + 1);
        if (overlapsToken) {
            spanDiags.append(d);
            spanMinCol = (spanMinCol < 0) ? sc : (std::min)(spanMinCol, sc);
            spanMaxCol = (std::max)(spanMaxCol, ec);
        }
    }
    const QPoint clickGlobalPos = mapToGlobal(editorPos);
    menu->addSeparator();
    if (!spanDiags.isEmpty()) {
        const core::LspRange diagRange{{clickedLine - 1, (std::max)(0, spanMinCol)},
                                      {clickedLine - 1, (std::max)(spanMaxCol, (std::max)(0, spanMinCol))}};
        menu->addAction(tr("Quick Fix / Code Action..."), this,
                        [this, clickedLine, clickGlobalPos]() {
                            (void)triggerCodeActionsAtLine(clickedLine, clickGlobalPos);
                        })
            ->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Return));
        menu->addAction(tr("Refactor..."), this,
                        [this, diagRange, spanDiags, clickGlobalPos]() {
                            (void)triggerRefactorAtRange(diagRange, spanDiags, clickGlobalPos);
                        })
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    } else {
        menu->addAction(tr("Quick Fix / Code Action..."), this, &SourceCodeView::triggerCodeActionsAtCursor)
            ->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Return));
        menu->addAction(tr("Refactor..."), this, &SourceCodeView::triggerRefactorAtCursor)
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    }

    menu->addSeparator();
    menu->addAction(tr("Go to Definition"), this, &SourceCodeView::triggerGoToDefinition)->setShortcut(QKeySequence(Qt::Key_F12));
    QAction* findRefsAct = menu->addAction(
        tr("Find References"), this, [this, clickedLine, clickedCol, wordAtPos]() {
            if (!wordAtPos.isEmpty()) {
                (void)triggerFindReferencesAtPosition(clickedLine, clickedCol, wordAtPos);
            } else {
                (void)triggerFindReferencesAtCursor();
            }
        });
    findRefsAct->setObjectName(QStringLiteral("editorContextFindReferences"));
    findRefsAct->setProperty("accessibleName", tr("Find References"));
    findRefsAct->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F12));
    findRefsAct->setShortcutContext(Qt::WidgetShortcut);

    QMenu* navSub = menu->addMenu(tr("Navigate"));
    navSub->setObjectName(QStringLiteral("editorContextNavigateMenu"));
    navSub->addAction(tr("Show Call Hierarchy"), this, &SourceCodeView::triggerCallHierarchyAtCursor)
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_H));
    navSub->addAction(tr("Show Type Hierarchy"), this, &SourceCodeView::triggerTypeHierarchyAtCursor)
        ->setShortcut(QKeySequence(Qt::SHIFT | Qt::ALT | Qt::Key_H));

    menu->addSeparator();
    QMenu* debugSub = menu->addMenu(tr("Debug && Breakpoints"));
    debugSub->setObjectName(QStringLiteral("editorContextDebugMenu"));
    QAction* rtcAct = debugSub->addAction(tr("Run to Cursor"), this, [this, clickedLine]() { emit runToCursorRequested(m_currentFilePath, clickedLine); });
    const QAction* winRtc = window() ? window()->findChild<QAction*>(QStringLiteral("actionRunToCursor")) : nullptr;
    rtcAct->setShortcut(winRtc ? winRtc->shortcut() : core::ConfigManager::instance().customShortcuts().value(QStringLiteral("actionRunToCursor"), QKeySequence(Qt::CTRL | Qt::Key_F10)));
    debugSub->addAction(tr("Set Next Statement / Jump Here"), this, [this, clickedLine]() { emit jumpToLineRequested(m_currentFilePath, clickedLine); });
    debugSub->addSeparator();
    if (hasBreakpoint(clickedLine)) {
        const bool en = isBreakpointEnabledForLine(clickedLine);
        debugSub->addAction(en ? QStringLiteral("Disable Breakpoint") : QStringLiteral("Enable Breakpoint"), this, [this, clickedLine, en]() { setBreakpointEnabled(clickedLine, !en); });
    }
    debugSub->addAction(tr("Insert Temporary Breakpoint (tbreak)"), this, [this, clickedLine]() { setTemporaryBreakpoint(clickedLine, -1); });
    debugSub->addAction(tr("Set Breakpoint (All Ranks)"), this, [this, clickedLine]() { setRankBreakpoint(clickedLine, -1); });
    debugSub->addAction(tr("Set Breakpoint for Active Rank (Rank %1)").arg(m_activeFocusRank), this, [this, clickedLine]() { setRankBreakpoint(clickedLine, m_activeFocusRank); });
    debugSub->addAction(tr("Set Breakpoint for Rank..."), this, [this, clickedLine]() {
        bool ok = false;
        const int r = QInputDialog::getInt(this, QStringLiteral("Breakpoint Rank Filter"), QStringLiteral("Target MPI Rank (0+):"), m_activeFocusRank, 0, 4095, 1, &ok);
        if (ok) setRankBreakpoint(clickedLine, r);
    });
    const bool hasInspectExpr = (!exprTok.isEmpty() && exprTok != structType);
    if (hasInspectExpr || !structType.isEmpty() || !calcTok.isEmpty()) {
        debugSub->addSeparator();
        if (hasInspectExpr) debugSub->addAction(tr("Graph '%1' in Pointer Graph").arg(exprTok), this, [this, exprTok]() { emit graphExpressionRequested(exprTok); });
        if (!structType.isEmpty()) debugSub->addAction(tr("Graph '%1' Struct Instances").arg(structType), this, [this, structType]() { emit graphStructTypeRequested(structType); });
        if (!calcTok.isEmpty()) debugSub->addAction(tr("Open Selection in Programmer's Calculator"), this, [this, calcTok]() { emit sendToCalculatorRequested(calcTok); });
    }

    (void)populateGitContextSubmenu(menu, clickedLine, clickGlobalPos);
    (void)populateOrgContextSubmenu(menu, clickedLine, clickedCol);

    if (m_editorPluginMenuHook) {
        auto* pluginSub = new QMenu(tr("Plugin Actions"), menu);
        pluginSub->setObjectName(QStringLiteral("editorContextPluginActionsMenu"));
        m_editorPluginMenuHook(pluginSub, m_currentFilePath, clickedLine, (std::max)(1, clickedCol + 1), exprTok, selected);
        QList<QAction*> added;
        for (QAction* act : pluginSub->actions()) {
            if (act && !act->isSeparator()) added.append(act);
        }
        if (added.size() >= 2) {
            menu->addSeparator();
            menu->addMenu(pluginSub);
        } else if (added.size() == 1) {
            QAction* single = added.first();
            pluginSub->removeAction(single);
            single->setParent(menu);
            menu->addSeparator();
            menu->addAction(single);
            pluginSub->deleteLater();
        } else {
            pluginSub->deleteLater();
        }
    }
    return menu;
}

bool SourceCodeView::triggerContextActionAtLine(int lineOneBased, const QString& actionSubstring) {
    if (lineOneBased <= 0 || lineOneBased > blockCount()) return false;
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    if (sels.primary().is_caret()) setCursorPosition(lineOneBased, 0);
    QPoint pos = lineCursorRect(lineOneBased).center();
    pos.setX((std::max)(pos.x(), lineNumberAreaWidth() + 12));
    pos.setY((std::max)(4, pos.y()));
    std::unique_ptr<QMenu> menu(createEditorContextMenuAt(pos));
    if (!menu) return false;
    auto findAndTrigger = [&](auto& self, QMenu* m) -> bool {
        if (!m) return false;
        for (QAction* act : m->actions()) {
            if (!act || act->isSeparator()) continue;
            if (QMenu* sub = act->menu()) {
                if (self(self, sub)) return true;
                continue;
            }
            if (act->text().contains(actionSubstring, Qt::CaseInsensitive)) {
                act->trigger();
                return true;
            }
        }
        return false;
    };
    return findAndTrigger(findAndTrigger, menu.get());
}

void SourceCodeView::contextMenuEvent(QContextMenuEvent* event) {
    if (!event) return;
    QPoint editorPos = event->pos();
    if (event->reason() == QContextMenuEvent::Mouse && !event->globalPos().isNull()) {
        const QPoint mapped = mapFromGlobal(event->globalPos());
        if (rect().contains(mapped)) editorPos = mapped;
    }
    if (QPointer<QMenu> menu(createEditorContextMenuAt(editorPos)); menu) {
        menu->exec(event->globalPos());
        if (menu) menu->deleteLater();
    } else {
        event->accept();
    }
}

void SourceCodeView::lineNumberAreaMousePressEvent(QMouseEvent* event) {
    if (!event || (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)) return;
    event->accept();
    if (event->button() == Qt::LeftButton && m_lineNumberArea && isInGutterResizeHandle(event->pos().x())) {
        m_lineNumberArea->beginResizeDrag(event->globalPosition().toPoint().x(), lineNumberAreaWidth());
        m_lineNumberArea->setResizeHandleHovered(true);
        m_lineNumberArea->setCursor(Qt::SizeHorCursor);
        m_lineNumberArea->update();
        return;
    }
    int top = 0, bottom = 0;
    const int lineNum = gutterLineAtY(event->pos().y(), &top, &bottom);
    if (lineNum <= 0) return;
    if (event->button() == Qt::LeftButton && isInFoldLane(event->pos().x()) && isFoldableLine(lineNum)) {
        toggleFoldAtLine(lineNum);
        m_lineNumberArea->update();
        return;
    }
    if (event->button() == Qt::LeftButton && (event->modifiers() & Qt::ControlModifier)) {
        handleTimepointGutterCtrlClick(lineNum);
        m_lineNumberArea->update();
        return;
    }
    if (event->button() == Qt::LeftButton && !hasBreakpoint(lineNum) && hasTimepointAtLine(lineNum)) {
        handleTimepointGutterCtrlClick(lineNum);
        m_lineNumberArea->update();
        return;
    }
    if (event->button() == Qt::RightButton && (event->modifiers() & Qt::ControlModifier)) {
        std::unique_ptr<QMenu> tpMenu(createTimepointLogpointContextMenuAtLine(lineNum, this));
        tpMenu->exec(m_lineNumberArea->mapToGlobal(event->pos()));
        return;
    }
    if (event->button() == Qt::RightButton && (hasTimepointAtLine(lineNum) || isLogpointForLine(lineNum))) {
        std::unique_ptr<QMenu> existingMenu(createGutterTimepointOrLogpointMenuAtLine(lineNum, this));
        existingMenu->exec(m_lineNumberArea->mapToGlobal(event->pos()));
        return;
    }
    if (event->button() == Qt::RightButton) {
        std::unique_ptr<QMenu> gMenu(createBreakpointContextMenuAtLine(lineNum, this));
        gMenu->exec(m_lineNumberArea->mapToGlobal(event->pos()));
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    if (m_executionLine > 0 && lineNum == m_executionLine) {
        m_pcDragCandidate = true; m_draggingExecutionPc = false; m_pcDragPressPos = event->pos(); m_dragTargetLine = m_executionLine;
    } else {
        const auto lanes = gutterLaneGeometry();
        const int gx = static_cast<int>(event->position().x());
        if (lanes.blameWidth > 0 && gx < lanes.blameWidth) {
            if (const auto bit = m_gitBlameByLine.constFind(lineNum); bit != m_gitBlameByLine.constEnd()) {
                m_hoveredBlameHash = bit->fullHash;
                if (!m_gitBlameCard) m_gitBlameCard = new GitBlameCommitCard(this);
                m_gitBlameCard->showCommit(*bit, m_lineNumberArea->mapToGlobal(event->pos() + QPoint(8, 8)));
                m_lineNumberArea->update();
                return;
            }
        }
        if (gx >= lanes.diffLeft - 2) {
            showGitHunkPopoverAtLine(lineNum);
            return;
        }
        toggleBreakpoint(lineNum);
    }
    m_lineNumberArea->update();
}

void SourceCodeView::openConditionalBreakpointDialogAtLine(int lineOneBased) {
    if (lineOneBased <= 0) return;
    const bool wasPreviouslySet = hasBreakpoint(lineOneBased);
    const BreakpointVisualInfo curMeta = breakpointInfoForLine(lineOneBased);
    ConditionalBreakpointDialog dlg(breakpointCondition(lineOneBased), this);
    dlg.setTargetLineContext(lineOneBased, lineText(lineOneBased).trimmed());
    dlg.setSourceDocumentContext(m_currentFilePath, toPlainText(), lineOneBased);
    dlg.setBreakpointEnabled(wasPreviouslySet ? curMeta.enabled : true);
    dlg.setTemporary(curMeta.temporary);
    dlg.setCommands(curMeta.commands);
    dlg.setSuspendScope(breakpointSuspendScope(lineOneBased));
    dlg.setIgnoreCount(curMeta.ignoreCount);
    dlg.setLogMessage(curMeta.logMessage);
    const bool accepted = (dlg.exec() == QDialog::Accepted);
    if (!accepted) return;
    if (dlg.isRemoveRequested()) {
        if (wasPreviouslySet) toggleBreakpoint(lineOneBased);
        if (m_lineNumberArea) m_lineNumberArea->update();
        return;
    }
    const QString effectiveCond = dlg.effectiveCondition();
    if (!wasPreviouslySet && dlg.isTemporary()) {
        const QString cleanScope = dlg.suspendScope().trimmed();
        int resolvedRank = -1;
        if (cleanScope.compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) {
            resolvedRank = (std::max)(0, m_activeFocusRank);
        } else if (cleanScope.startsWith(QStringLiteral("Rank "), Qt::CaseInsensitive)) {
            bool ok = false;
            const int parsed = cleanScope.mid(5).trimmed().toInt(&ok);
            resolvedRank = ok ? (std::max)(0, parsed) : (std::max)(0, m_activeFocusRank);
        }
        setTemporaryBreakpoint(lineOneBased, resolvedRank, effectiveCond);
        if (!dlg.isBreakpointEnabled()) setBreakpointEnabled(lineOneBased, false);
    } else {
        handleBreakpointPopoverResult(BreakpointPopoverResult{
            .condition = effectiveCond,
            .suspendScope = dlg.suspendScope(),
            .lineOneBased = lineOneBased,
            .wasPreviouslySet = wasPreviouslySet,
            .accepted = true,
            .enabledChecked = dlg.isBreakpointEnabled(),
            .removeRequested = false});
        if (dlg.isTemporary() != curMeta.temporary) setBreakpointTemporary(lineOneBased, dlg.isTemporary());
    }
    setBreakpointOptions(lineOneBased, effectiveCond, dlg.ignoreCount(), dlg.logMessage());
    setBreakpointCommands(lineOneBased, dlg.commands());
    if (dlg.isOpenExecutionControlRequested()) openExecutionControlForLine(lineOneBased);
    if (m_lineNumberArea) m_lineNumberArea->update();
}

void SourceCodeView::lineNumberAreaMouseMoveEvent(QMouseEvent* event) {
    if (!event) return;
    if (m_lineNumberArea && m_lineNumberArea->isResizingGutter() && (event->buttons() & Qt::LeftButton)) {
        const int deltaX = event->globalPosition().toPoint().x() - m_lineNumberArea->resizeStartGlobalX();
        setUserGutterWidth(m_lineNumberArea->resizeStartWidth() + deltaX, false);
        if (m_lineNumberArea->cursor().shape() != Qt::SizeHorCursor) m_lineNumberArea->setCursor(Qt::SizeHorCursor);
        return;
    }
    if (m_lineNumberArea && !m_pcDragCandidate && !m_draggingExecutionPc && isInGutterResizeHandle(event->pos().x())) {
        if (!m_lineNumberArea->isResizeHandleHovered()) {
            m_lineNumberArea->setResizeHandleHovered(true);
            m_lineNumberArea->update();
        }
        setHoveredGutterLine(-1);
        if (m_lineNumberArea->cursor().shape() != Qt::SizeHorCursor) m_lineNumberArea->setCursor(Qt::SizeHorCursor);
        return;
    }
    if (m_lineNumberArea && m_lineNumberArea->isResizeHandleHovered()) {
        m_lineNumberArea->setResizeHandleHovered(false);
        m_lineNumberArea->update();
    }
    const int hoveredLine = gutterLineAtY(event->pos().y());
    if (m_pcDragCandidate && (event->buttons() & Qt::LeftButton)) {
        if (!m_draggingExecutionPc && ((event->pos() - m_pcDragPressPos).manhattanLength() >= 4 || (hoveredLine > 0 && hoveredLine != m_executionLine))) {
            m_draggingExecutionPc = true;
            if (m_lineNumberArea) m_lineNumberArea->setCursor(Qt::ClosedHandCursor);
        }
        if (m_draggingExecutionPc && hoveredLine > 0 && hoveredLine != m_dragTargetLine) {
            m_dragTargetLine = hoveredLine;
            if (m_lineNumberArea) m_lineNumberArea->update();
            if (viewport()) viewport()->update();
        }
        return;
    }
    setHoveredGutterLine(hoveredLine);
    if (m_lineNumberArea) {
        const Qt::CursorShape shape = (m_executionLine > 0 && hoveredLine == m_executionLine) ? Qt::OpenHandCursor : (hoveredLine > 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (m_lineNumberArea->cursor().shape() != shape) m_lineNumberArea->setCursor(shape);
    }
}

void SourceCodeView::lineNumberAreaMouseReleaseEvent(QMouseEvent* event) {
    if (event) event->accept();
    if (m_lineNumberArea && m_lineNumberArea->isResizingGutter() && event && event->button() == Qt::LeftButton) {
        m_lineNumberArea->setResizingGutter(false);
        const bool onEdge = isInGutterResizeHandle(event->pos().x());
        m_lineNumberArea->setResizeHandleHovered(onEdge);
        core::ConfigManager::instance().setUserGutterWidthPx(m_lineNumberArea->userGutterWidth());
        m_lineNumberArea->setCursor(onEdge ? Qt::SizeHorCursor : Qt::ArrowCursor);
        m_lineNumberArea->update();
        return;
    }
    if (!event || event->button() != Qt::LeftButton || (!m_pcDragCandidate && !m_draggingExecutionPc)) return;
    const int releaseLine = gutterLineAtY(event->pos().y());
    const int targetLine = (releaseLine > 0) ? releaseLine : m_dragTargetLine;
    const bool wasDragging = m_draggingExecutionPc;
    m_pcDragCandidate = false; m_draggingExecutionPc = false; m_dragTargetLine = -1;
    if (m_lineNumberArea) { m_lineNumberArea->setCursor(Qt::ArrowCursor); m_lineNumberArea->update(); }
    if (viewport()) viewport()->update();
    if (wasDragging && targetLine > 0 && targetLine != m_executionLine) emit jumpToLineRequested(m_currentFilePath, targetLine);
    else if (!wasDragging && m_executionLine > 0) toggleBreakpoint(m_executionLine);
}

void SourceCodeView::lineNumberAreaMouseDoubleClickEvent(QMouseEvent* event) {
    if (!event || event->button() != Qt::LeftButton || !m_lineNumberArea) return;
    if (isInGutterResizeHandle(event->pos().x())) {
        event->accept();
        m_lineNumberArea->setResizingGutter(false);
        resetUserGutterWidth(true);
    }
}

void SourceCodeView::lineNumberAreaLeaveEvent(QEvent*) {
    if (!m_draggingExecutionPc && (!m_lineNumberArea || !m_lineNumberArea->isResizingGutter())) {
        setHoveredGutterLine(-1);
        if (m_lineNumberArea) {
            if (m_lineNumberArea->isResizeHandleHovered()) {
                m_lineNumberArea->setResizeHandleHovered(false);
                m_lineNumberArea->update();
            }
            m_lineNumberArea->setCursor(Qt::ArrowCursor);
        }
    }
}

void SourceCodeView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    syncSubwidgetGeometry();
}

void SourceCodeView::setSourceCode(const QString& code, int activeLine) {
    if (code.size() >= kLargeFileThresholdBytes && !m_largeFileMode) setLargeFileMode(true);
    if (m_largeFileMode || toPlainText() != code) loadFullBufferText(code, true);
    else setModified(false);
    m_bidiMatches = m_largeFileMode ? QVector<core::utils::BidiControlMatch>{}
                                    : core::utils::WorkspaceSecurityGuard::detectBidiControls(code);
    refreshFoldRegions();
    m_executionLine = (activeLine > 0) ? activeLine : -1;
    if (activeLine > 0 && m_engine.line_count() > 0) {
        const size_t ln = (std::min)(static_cast<size_t>(activeLine - 1), m_engine.line_count() - 1);
        setCursorByteOffset(m_engine.line_range(ln).start_byte);
    }
    highlightCurrentLine();
    if (!m_largeFileMode && !m_currentFilePath.isEmpty() && !code.trimmed().isEmpty()) syncLspDocument();
}

bool SourceCodeView::handleShortcutOverrideKey(QKeyEvent* ke) {
    if (!ke) return false;
    if (m_pluginBridge && m_pluginBridge->keymapEngine()->wouldInterceptKeyEvent(m_editorMode, m_bufferId, ke)) {
        ke->accept(); return true;
    }
    if (ke->key() >= Qt::Key_F1 && ke->key() <= Qt::Key_F35) return false;
    if (m_codeActionPopup && m_codeActionPopup->isVisible() &&
        (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down ||
         ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter ||
         ke->key() == Qt::Key_Escape)) {
        ke->accept(); return true;
    }
    const Qt::KeyboardModifiers nm = ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if (nm == Qt::AltModifier && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
        ke->accept(); return true;
    }
    if ((ke->modifiers() & Qt::ControlModifier) && (ke->modifiers() & Qt::ShiftModifier) &&
        ke->key() == Qt::Key_Space) {
        ke->accept(); return true;
    }
    if (m_signaturePopup && m_signaturePopup->isVisible()) {
        if (ke->key() == Qt::Key_Escape) { ke->accept(); return true; }
        if (nm == Qt::AltModifier && (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down) &&
            m_signaturePopup->overloadCount() > 1) {
            ke->accept(); return true;
        }
    }
    if (m_editorController && m_editorController->is_vim_mode_enabled()) {
        if (ke->key() == Qt::Key_Escape || (nm == Qt::ControlModifier && ke->key() == Qt::Key_BracketLeft)) {
            ke->accept(); return true;
        }
        if (nm == Qt::ControlModifier && !(ke->modifiers() & Qt::ShiftModifier) &&
            (ke->key() == Qt::Key_O || ke->key() == Qt::Key_I)) {
            ke->accept(); return true;
        }
        if (m_editorController->vim_mode() != core::editor::VimMode::Insert &&
            ((nm == Qt::NoModifier && !ke->text().isEmpty() && ke->text().at(0).isPrint()) ||
             (nm == Qt::ControlModifier && (ke->key() == Qt::Key_V || ke->key() == Qt::Key_R)))) {
            ke->accept(); return true;
        }
        return false;
    }
    if (m_editorController && m_editorController->is_emacs_mode_enabled()) {
        if (m_editorController->emacs_handler().has_pending_cx_prefix()) {
            const int key = ke->key();
            if (key != Qt::Key_Control && key != Qt::Key_Shift && key != Qt::Key_Alt &&
                key != Qt::Key_Meta && key != Qt::Key_AltGr) {
                ke->accept(); return true;
            }
            return false;
        }
        if (editor::EmacsInputHandler::is_emacs_binding_key(ke, /*include_cx_prefix=*/true)) {
            ke->accept(); return true;
        }
        return false;
    }
    if (nm == Qt::ControlModifier && !(ke->modifiers() & Qt::ShiftModifier)) {
        if (ke->key() == Qt::Key_O && m_canJumpBackQuery && m_canJumpBackQuery()) {
            ke->accept(); return true;
        }
        if (ke->key() == Qt::Key_I && m_canJumpForwardQuery && m_canJumpForwardQuery()) {
            ke->accept(); return true;
        }
    }
    if (m_editorMode == GRIDLOCK_KEYMAP_MODE_NORMAL && nm == Qt::NoModifier && !ke->text().isEmpty() && ke->text().at(0).isPrint()) {
        ke->accept(); return true;
    }
    return false;
}

bool SourceCodeView::interceptKeyBeforeController(QKeyEvent* event) {
    if (!event) return false;
    if (event->key() == Qt::Key_F12 && !(event->modifiers() & Qt::ShiftModifier)) {
        triggerGoToDefinition(); event->accept(); return true;
    }
    if (event->key() == Qt::Key_F12 && (event->modifiers() & Qt::ShiftModifier) &&
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        (void)triggerFindReferencesAtCursor(); event->accept(); return true;
    }
    const Qt::KeyboardModifiers chordMods =
        event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    if (chordMods == Qt::AltModifier && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        (void)triggerCodeActionsAtCursor();
        event->accept();
        return true;
    }
    if (chordMods == (Qt::ControlModifier | Qt::AltModifier) && event->key() == Qt::Key_H) {
        triggerCallHierarchyAtCursor();
        event->accept();
        return true;
    }
    if (chordMods == (Qt::ShiftModifier | Qt::AltModifier) && event->key() == Qt::Key_H) {
        triggerTypeHierarchyAtCursor();
        event->accept();
        return true;
    }
    if (chordMods == (Qt::ControlModifier | Qt::ShiftModifier) && event->key() == Qt::Key_R) {
        (void)triggerRefactorAtCursor();
        event->accept();
        return true;
    }
    if (m_diagnosticHoverCard && m_diagnosticHoverCard->isVisible() && event->key() == Qt::Key_Escape) {
        dismissDiagnosticHoverCard();
        event->accept();
        return true;
    }
    if (m_codeActionPopup && m_codeActionPopup->isVisible()) {
        if (event->key() == Qt::Key_Down) { m_codeActionPopup->selectNext(); event->accept(); return true; }
        if (event->key() == Qt::Key_Up) { m_codeActionPopup->selectPrevious(); event->accept(); return true; }
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && m_codeActionPopup->triggerCurrent()) {
            event->accept(); return true;
        }
        if (event->key() == Qt::Key_Escape) { m_codeActionPopup->hide(); event->accept(); return true; }
    }
    if ((event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::ShiftModifier) &&
        event->key() == Qt::Key_Space) {
        (void)triggerSignatureHelpAtCursor(core::LspSignatureTriggerKind::Invoked, {});
        event->accept();
        return true;
    }
    if (m_signaturePopup && m_signaturePopup->isVisible()) {
        if (chordMods == Qt::AltModifier && event->key() == Qt::Key_Up &&
            m_signaturePopup->overloadCount() > 1) {
            m_signaturePopup->cycleOverload(-1);
            event->accept();
            return true;
        }
        if (chordMods == Qt::AltModifier && event->key() == Qt::Key_Down &&
            m_signaturePopup->overloadCount() > 1) {
            m_signaturePopup->cycleOverload(+1);
            event->accept();
            return true;
        }
        if (event->key() == Qt::Key_Escape) {
            dismissSignaturePopup();
            event->accept();
            return true;
        }
    }
    if (m_completionPopup && m_completionPopup->isVisible()) {
        if ((event->modifiers() & Qt::ControlModifier) &&
            (event->key() == Qt::Key_Space || event->key() == Qt::Key_Q)) {
            m_completionPopup->togglePreviewDrawer(); event->accept(); return true;
        }
        if (event->key() == Qt::Key_Down) { m_completionPopup->selectNext(); event->accept(); return true; }
        if (event->key() == Qt::Key_Up) { m_completionPopup->selectPrevious(); event->accept(); return true; }
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Tab) && m_completionPopup->selectCurrent()) { event->accept(); return true; }
        if (event->key() == Qt::Key_Escape) { m_completionPopup->hide(); event->accept(); return true; }
    }
    if (event->key() == Qt::Key_Escape && m_snippetHoverCard && m_snippetHoverCard->isVisible()) {
        dismissSnippetHoverCard(); event->accept(); return true;
    }
    if (m_snippetSession.isActive()) {
        if (event->key() == Qt::Key_Tab && (event->modifiers() & Qt::ShiftModifier) == 0) {
            m_snippetSession.advanceTabStop(m_engine);
            if (m_editorViewport) { m_editorViewport->pull_local_selections_from_engine(); m_editorViewport->viewport()->update(); }
            event->accept(); return true;
        }
        if (event->key() == Qt::Key_Backtab || (event->key() == Qt::Key_Tab && (event->modifiers() & Qt::ShiftModifier) != 0)) {
            m_snippetSession.previousTabStop(m_engine);
            if (m_editorViewport) { m_editorViewport->pull_local_selections_from_engine(); m_editorViewport->viewport()->update(); }
            event->accept(); return true;
        }
        if (event->key() == Qt::Key_Escape) {
            m_snippetSession.cancel();
            if (m_editorViewport) m_editorViewport->viewport()->update();
            event->accept(); return true;
        }
    }
    if (m_pluginBridge != nullptr) {
        const auto kmRes = m_pluginBridge->keymapEngine()->feedKeyEvent(m_editorMode, m_bufferId, event);
        if (kmRes.disposition == core::plugins::KeyMatchDisposition::PendingPrefix ||
            kmRes.disposition == core::plugins::KeyMatchDisposition::Matched) {
            event->accept(); return true;
        }
        if ((!m_editorController || !m_editorController->is_vim_mode_enabled()) && m_editorMode == GRIDLOCK_KEYMAP_MODE_NORMAL) {
            const Qt::KeyboardModifiers nm = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
            if (nm == Qt::NoModifier && event->text() == QStringLiteral("i")) {
                setEditorMode(GRIDLOCK_KEYMAP_MODE_INSERT); event->accept(); return true;
            }
            if (nm == Qt::NoModifier && !event->text().isEmpty() && event->text().at(0).isPrint()) {
                event->accept(); return true;
            }
        }
    }
    if ((event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::ShiftModifier)) {
        if (event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_BraceLeft) {
            if (foldBlockAtLine(currentLineNumber())) { event->accept(); return true; }
        } else if (event->key() == Qt::Key_BracketRight || event->key() == Qt::Key_BraceRight) {
            if (unfoldBlockAtLine(currentLineNumber())) { event->accept(); return true; }
        }
    }
    if (m_pendingCtrlW) {
        m_pendingCtrlW = false;
        const int k = event->key();
        if (k == Qt::Key_H || k == Qt::Key_J || k == Qt::Key_K || k == Qt::Key_L || k == Qt::Key_W) {
            emit switchSplitPaneFocusRequested();
            event->accept(); return true;
        }
        if (k == Qt::Key_V) {
            emit splitCommandRequested(Qt::Horizontal, QString());
            event->accept(); return true;
        }
        if (k == Qt::Key_S) {
            emit splitCommandRequested(Qt::Vertical, QString());
            event->accept(); return true;
        }
        if (k == Qt::Key_C || k == Qt::Key_O) {
            emit closeOtherPanesRequested();
            event->accept(); return true;
        }
    }
    const bool emacsMode = isEmacsModeEnabled();
    if ((event->modifiers() & Qt::ControlModifier) && !(event->modifiers() & Qt::AltModifier) &&
        !(event->modifiers() & Qt::ShiftModifier)) {
        if (!emacsMode && event->key() == Qt::Key_W) {
            m_pendingCtrlW = true;
            event->accept(); return true;
        }
        if (event->key() == Qt::Key_O) {
            emit jumpBackRequested();
            event->accept(); return true;
        }
        if (event->key() == Qt::Key_I) {
            emit jumpForwardRequested();
            event->accept(); return true;
        }
    }
    if ((event->modifiers() & Qt::AltModifier) && !(event->modifiers() & Qt::ControlModifier)) {
        if (event->key() == Qt::Key_G) {
            showGitHunkPopoverAtLine(currentLineNumber());
            event->accept(); return true;
        }
    }
    if (!emacsMode && (event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Space) {
        const int ln1 = currentLineNumber();
        triggerCompletionPopupAtCursor(lineText(ln1).left(cursorColumnZeroBased()), ln1, true);
        event->accept(); return true;
    }
    const bool inVimNonInsert = m_editorController && m_editorController->is_vim_mode_enabled() &&
                                m_editorController->vim_mode() != core::editor::VimMode::Insert;
    const auto& curSels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    if (!m_readOnly && !inVimNonInsert && !curSels.is_multi_cursor()) {
        const bool isFortran = (core::utils::SourceCodeFoldEngine::detectLanguage(m_currentFilePath) == core::utils::FoldLanguage::Fortran);
        const Qt::KeyboardModifiers navMods = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        const bool indep = m_editorViewport && m_editorViewport->has_independent_selections();
        auto runScopedHelper = [&](auto&& fn) -> bool {
            if (indep) {
                m_editorViewport->push_local_selections_to_engine();
                m_editorViewport->set_suppress_delta_shift(true);
            }
            const bool handled = fn();
            if (indep) {
                m_editorViewport->set_suppress_delta_shift(false);
                if (handled) m_editorViewport->pull_local_selections_from_engine();
            }
            return handled;
        };
        if (navMods == Qt::NoModifier && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
            if (runScopedHelper([&]() { return SourceCodeEditingHelpers::handleSmartReturn(m_engine, isFortran, m_tabWidth); })) {
                ensureCursorVisible(); event->accept(); return true;
            }
        }
        if (navMods == Qt::NoModifier && event->key() == Qt::Key_Backspace) {
            if (runScopedHelper([&]() { return SourceCodeEditingHelpers::handlePairedBackspace(m_engine); })) {
                ensureCursorVisible(); event->accept(); return true;
            }
        }
        if (runScopedHelper([&]() { return SourceCodeEditingHelpers::handleAutoCloseKey(m_engine, event, isFortran); })) {
            ensureCursorVisible(); event->accept(); return true;
        }
    }
    return false;
}

}  // namespace gridlock::ui
