/**
 * @file SourceCodeViewOverlays.cpp
 * @brief Extra-selection computation, diagnostics, viewport overlays, inline variable ghosts,
 *        plugin annotations/extmarks, and Git diff parsing for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"
#include "GitGutterPopovers.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "SourceCodeEditingHelpers.hpp"

#include <algorithm>
#include <cmath>

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMainWindow>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStatusBar>
#include <QTemporaryFile>
#include <QThreadPool>

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/plugins/PluginHostBridge.hpp"
#include "../../widgets/explorer/InlineFindBar.hpp"

namespace gridlock::ui {

namespace {
bool isOverlayDarkTheme() {
    return (qApp && qApp->property("gridlock_dark_mode").isValid())
               ? qApp->property("gridlock_dark_mode").toBool()
               : true;
}

QColor resolveExtmarkColor(const QString& rawToken, const core::ThemeManager::ThemePalette& pal) {
    const QString tok = rawToken.trimmed().toLower();
    if (tok == QStringLiteral("error")) return QColor(pal.errorHex);
    if (tok == QStringLiteral("warning") || tok == QStringLiteral("warn")) return QColor(pal.warningHex);
    if (tok == QStringLiteral("success") || tok == QStringLiteral("ok")) return QColor(pal.successHex);
    if (tok == QStringLiteral("info")) return QColor(pal.infoHex);
    if (tok == QStringLiteral("muted") || tok == QStringLiteral("comment")) return QColor(pal.mutedTextHex);
    if (!rawToken.isEmpty() && QColor::isValidColorName(rawToken)) return QColor(rawToken);
    return QColor(pal.accentHex);
}

void drawWaveLine(QPainter& p, qreal x0, qreal x1, qreal yBase, const QColor& color) {
    if (x1 <= x0 + 1.0) x1 = x0 + 6.0;
    QPainterPath path;
    path.moveTo(x0, yBase);
    constexpr qreal kWaveStep = 2.5;
    const int steps = static_cast<int>(std::floor((x1 - x0) / kWaveStep));
    for (int step = 1; step <= steps; ++step) {
        const qreal x = x0 + static_cast<qreal>(step) * kWaveStep;
        const bool up = (step % 2) == 1;
        path.lineTo(x, yBase + (up ? -1.6 : 1.6));
    }
    p.save();
    p.setPen(QPen(color, 1.3));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}
}  // namespace

void SourceCodeView::highlightCurrentLine() {
    QVector<SourceOverlaySpan> spans;
    const auto pal = core::ThemeManager::activePalette();
    const bool isDark = isOverlayDarkTheme();
    const int totalLines = blockCount();
    auto addFullLine = [&](int lineOneBased, const QColor& bg, bool currentLineBg = false) {
        if (lineOneBased <= 0 || lineOneBased > totalLines) return;
        SourceOverlaySpan s;
        s.lineOneBased = lineOneBased;
        s.fullWidth = true;
        s.isCurrentLine = currentLineBg;
        s.background = bg;
        spans.append(s);
    };

    addFullLine(currentLineNumber(), isDark ? QColor(pal.surfaceHex) : activeCanvasBackgroundColor().darker(104), true);
    for (const auto& bp : m_anchoredBreakpoints) {
        const int bpLine = resolvedBreakpointLine(bp);
        if (bpLine <= 0 || bpLine == m_executionLine) continue;
        QColor tint = colorForRankBreakpoint(bp.info.rankFilter);
        tint.setAlpha(bp.info.enabled ? 28 : 10);
        addFullLine(bpLine, tint);
    }
    if (m_executionLine > 0) {
        QColor execTint(pal.successHex);
        execTint.setAlpha(isDark ? 36 : 45);
        addFullLine(m_executionLine, execTint);
    }
    for (const auto& ann : m_pluginAnnotations) {
        if (ann.line <= 0) continue;
        const QString tok = ann.colorToken.trimmed().toLower();
        QColor c = (tok == QStringLiteral("error")) ? QColor(pal.errorHex)
                   : (tok == QStringLiteral("warning")) ? QColor(pal.warningHex)
                   : (QColor::isValidColorName(ann.colorToken) ? QColor(ann.colorToken) : QColor(pal.infoHex));
        c.setAlpha(isDark ? 24 : 32);
        addFullLine(ann.line, c);
    }
    if (m_pluginBridge && m_bufferId != 0u) {
        for (const auto& ext : m_pluginBridge->bufferStore()->extmarksInRange(m_bufferId, 1u, static_cast<uint32_t>((std::max)(1, totalLines)))) {
            if (ext.lineHlToken.isEmpty() || ext.line == 0u) continue;
            QColor hl = resolveExtmarkColor(ext.lineHlToken, pal);
            hl.setAlpha(pal.isDark ? 32 : 38);
            addFullLine(static_cast<int>(ext.line), hl);
        }
        for (const auto& pd : m_pluginBridge->diagnosticsStore()->diagnosticsForBuffer(m_bufferId)) {
            const int ln1 = static_cast<int>(pd.line);
            if (ln1 <= 0 || ln1 > totalLines) continue;
            const QColor pCol = (pd.severity == GRIDLOCK_DIAG_ERROR) ? QColor(pal.errorHex)
                                : (pd.severity == GRIDLOCK_DIAG_WARNING) ? QColor(pal.warningHex)
                                : (pd.severity == GRIDLOCK_DIAG_INFO) ? QColor(pal.infoHex) : QColor(pal.mutedTextHex);
            const int maxC = static_cast<int>(lineText(ln1).size());
            const int sCol = std::clamp(static_cast<int>(pd.col), 0, maxC);
            const int eCol = (pd.endCol > pd.col) ? (std::min)(static_cast<int>(pd.endCol), maxC) : maxC;
            SourceOverlaySpan s;
            s.lineOneBased = ln1;
            s.startCol = sCol;
            s.endCol = (std::max)(sCol, eCol);
            s.waveUnderline = true;
            s.underlineColor = pCol;
            s.toolTip = pd.code.isEmpty() ? pd.message : QStringLiteral("[%1] %2").arg(pd.code, pd.message);
            spans.append(s);
        }
    }
    for (const auto& diag : diagnostics()) {
        if (diag.line <= 0 || diag.line > totalLines) continue;
        const int maxC = static_cast<int>(lineText(diag.line).size());
        const int sCol = std::clamp(diag.column, 0, maxC);
        const int eCol = (diag.endColumn > sCol) ? (std::min)(diag.endColumn, maxC) : maxC;
        SourceOverlaySpan s;
        s.lineOneBased = diag.line;
        s.startCol = sCol;
        s.endCol = eCol;
        s.waveUnderline = true;
        s.underlineColor = (diag.severity == 1) ? QColor(pal.errorHex) : QColor(pal.warningHex);
        s.toolTip = diag.message;
        spans.append(s);
    }
    for (const auto& bidi : m_bidiMatches) {
        if (bidi.line <= 0 || bidi.line > totalLines) continue;
        const int maxC = static_cast<int>(lineText(bidi.line).size());
        const int col = std::clamp(bidi.column, 0, maxC);
        SourceOverlaySpan s;
        s.lineOneBased = bidi.line;
        s.startCol = col;
        s.endCol = (std::min)(col + 1, maxC);
        s.waveUnderline = true;
        const QColor bidiCol(pal.warningHex);
        QColor bidiBg = bidiCol;
        bidiBg.setAlpha(isDark ? 55 : 70);
        s.underlineColor = bidiCol;
        s.background = bidiBg;
        s.toolTip = QStringLiteral("Trojan Source warning (CVE-2021-42574): %1 %2").arg(bidi.codePointHex, bidi.description);
        spans.append(s);
    }
    if (m_findBar && m_findBar->isVisible()) {
        const auto& matches = m_findBar->matchByteRanges();
        if (!matches.empty()) {
            const int activeIdx = m_findBar->activeMatchIndex();
            const size_t docBytes = m_engine.byte_length();
            for (size_t i = 0; i < matches.size(); ++i) {
                const auto [mStart, mEnd] = matches[i];
                if (mEnd <= mStart || mStart >= docBytes) continue;
                const auto sPt = m_engine.offset_to_point(mStart);
                const auto lr = m_engine.line_range(sPt.line);
                const size_t clampedEnd = (std::min)(mEnd, lr.content_end_byte);
                const std::string prefix = m_engine.slice(lr.start_byte, mStart - lr.start_byte);
                const std::string spanStr = m_engine.slice(mStart, clampedEnd > mStart ? (clampedEnd - mStart) : 0);
                SourceOverlaySpan s;
                s.lineOneBased = static_cast<int>(sPt.line) + 1;
                s.startCol = static_cast<int>(QString::fromUtf8(prefix.data(), static_cast<qsizetype>(prefix.size())).size());
                s.endCol = s.startCol + static_cast<int>(QString::fromUtf8(spanStr.data(), static_cast<qsizetype>(spanStr.size())).size());
                s.background = (static_cast<int>(i) == activeIdx) ? QColor(245, 158, 11, isDark ? 120 : 140)
                                                                  : QColor(56, 189, 248, isDark ? 70 : 90);
                spans.append(s);
            }
        }
    }
    if (!m_largeFileMode) {
        const auto pal = core::ThemeManager::activePalette();
        const bool isFortran = (core::utils::SourceCodeFoldEngine::detectLanguage(m_currentFilePath) == core::utils::FoldLanguage::Fortran);
        const auto br = SourceCodeEditingHelpers::findMatchingBracket(m_engine, cursorByteOffset(), isFortran);
        m_hasUnmatchedBracket = br.hasUnmatched();
        auto addBracketSpan = [&](int bytePos, const QColor& bg) {
            if (bytePos < 0 || static_cast<size_t>(bytePos) >= m_engine.byte_length()) return;
            const auto pt = m_engine.offset_to_point(static_cast<size_t>(bytePos));
            const std::string sub = (pt.column == 0) ? std::string() : m_engine.slice(m_engine.line_range(pt.line).start_byte, pt.column);
            const int col16 = static_cast<int>(QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size())).size());
            SourceOverlaySpan s;
            s.lineOneBased = static_cast<int>(pt.line) + 1;
            s.startCol = col16;
            s.endCol = col16 + 1;
            s.background = bg;
            spans.append(s);
        };
        if (br.hasMatch()) {
            QColor bg(pal.accentHex);
            bg.setAlpha(pal.isDark ? 85 : 95);
            addBracketSpan(br.openPos, bg);
            addBracketSpan(br.closePos, bg);
        } else if (br.hasUnmatched()) {
            QColor bg(pal.errorHex);
            bg.setAlpha(pal.isDark ? 110 : 120);
            addBracketSpan(br.unmatchedPos, bg);
        }
    } else {
        m_hasUnmatchedBracket = false;
    }
    m_overlaySpans = std::move(spans);
    if (viewport()) viewport()->update();
}

void SourceCodeView::setDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics) {
    static constexpr qsizetype kMaxDiagnostics = 4096;
    m_lspDiagnostics = diagnostics;
    if (m_lspDiagnostics.size() > kMaxDiagnostics) m_lspDiagnostics.resize(kMaxDiagnostics);
    m_diagnostics = m_lspDiagnostics;
    for (const auto& bd : m_buildDiagnostics) {
        if (m_diagnostics.size() >= kMaxDiagnostics) break;
        bool dup = false;
        for (const auto& ld : m_diagnostics) {
            if (ld.line == bd.line && ld.severity == bd.severity && ld.message == bd.message) { dup = true; break; }
        }
        if (!dup) m_diagnostics.append(bd);
    }
    for (const auto id : std::as_const(m_diagnosticAnchors)) {
        if (id != core::editor::kInvalidAnchorId) (void)m_engine.remove_anchor(id);
    }
    m_diagnosticAnchors.clear();
    m_diagnosticAnchors.reserve(m_diagnostics.size());
    const size_t totalLines = m_engine.line_count();
    for (int i = 0; i < m_diagnostics.size(); ++i) {
        const auto& d = m_diagnostics[i];
        if (d.line > 0 && static_cast<size_t>(d.line - 1) < totalLines) {
            const auto lr = m_engine.line_range(static_cast<size_t>(d.line - 1));
            const size_t col = std::min<size_t>(static_cast<size_t>((std::max)(0, d.column)), lr.content_length());
            m_diagnosticAnchors.append(m_engine.create_anchor(
                lr.start_byte + col, core::editor::Gravity::Right,
                core::editor::AnchorCategory::Diagnostic, static_cast<uint64_t>(i)));
        } else {
            m_diagnosticAnchors.append(core::editor::kInvalidAnchorId);
        }
    }
    m_probedCodeActionsByZeroLine.clear();
    m_pendingProbeZeroLineBySeq.clear();
    refreshCodeActionLightbulbsFromDiagnostics();
    highlightCurrentLine();
    if (m_lineNumberArea) m_lineNumberArea->update();
}

QVector<core::utils::LspDiagnostic> SourceCodeView::diagnostics() const {
    QVector<core::utils::LspDiagnostic> resolved = m_diagnostics;
    for (int i = 0; i < resolved.size() && i < m_diagnosticAnchors.size(); ++i) {
        if (const auto off = m_engine.anchor_offset(m_diagnosticAnchors[i]); off.has_value()) {
            const auto pt = m_engine.offset_to_point(*off);
            resolved[i].line = static_cast<int>(pt.line) + 1;
        }
    }
    return resolved;
}

void SourceCodeView::setBuildDiagnostics(const QVector<core::utils::LspDiagnostic>& diagnostics) {
    m_buildDiagnostics = diagnostics;
    setDiagnostics(m_lspDiagnostics);
}

void SourceCodeView::setInlineVariableValues(const QHash<QString, QString>& varValues) { m_inlineVarValues = varValues; syncDebuggerInlaySuppression(); if (viewport()) viewport()->update(); }
void SourceCodeView::mergeInlineVariableValue(const QString& key, const QString& val) { if (!key.isEmpty() && !val.isEmpty()) { m_inlineVarValues.insert(key, val); syncDebuggerInlaySuppression(); if (viewport()) viewport()->update(); } }
void SourceCodeView::clearInlineVariableValues() { if (!m_inlineVarValues.isEmpty()) { m_inlineVarValues.clear(); syncDebuggerInlaySuppression(); if (viewport()) viewport()->update(); } }

QString SourceCodeView::inlineGhostTextForLine(int oneBasedLine) const {
    if (m_inlineVarValues.isEmpty() || !gridlock::core::ConfigManager::instance().inlineVariableValuesEnabled()) return QString();
    QString line = lineText(oneBasedLine);
    if (line.isEmpty()) return QString();
    static const QRegularExpression kStrRe(QStringLiteral("\"([^\"\\\\]|\\\\.)*\""));
    line.replace(kStrRe, QStringLiteral(" "));
    if (const int cmt = line.indexOf(QStringLiteral("//")); cmt >= 0) line = line.left(cmt);
    static const QRegularExpression kExprRe(QStringLiteral(R"(\b([A-Za-z_][A-Za-z0-9_]*\b(?!\s*\()(?:(?:\.|->)[A-Za-z_][A-Za-z0-9_]*\b(?!\s*\())*))"));
    QStringList parts; QSet<QString> seen;
    for (auto it = kExprRe.globalMatch(line); it.hasNext() && parts.size() < 4;) {
        const QString expr = it.next().captured(1), v = m_inlineVarValues.value(expr).trimmed();
        if (seen.contains(expr) || v.isEmpty() || v == QLatin1String("{...}") || v.startsWith(QStringLiteral("{...")) ||
            (v.startsWith(QLatin1Char('@')) && v.contains(QStringLiteral("{...}")))) continue;
        seen.insert(expr); parts.append(QStringLiteral("%1 = %2").arg(expr, v));
    }
    if (parts.isEmpty()) return QString();
    const QString summary = QStringLiteral("// ") + parts.join(QStringLiteral(", "));
    return (summary.size() > 96) ? (summary.left(93) + QStringLiteral("...")) : summary;
}

QColor SourceCodeView::inlineGhostTextColor() {
    const auto pal = gridlock::core::ThemeManager::paletteForTheme(gridlock::core::ThemeManager::instance().activeThemeId());
    return pal.isDark ? QColor("#8b949e") : QColor("#4b5563");
}

void SourceCodeView::paintViewportOverlays(QPainter& painter, const QRect&) {
    if (!m_editorViewport || m_engine.line_count() == 0) return;
    const qreal lh = m_editorViewport->layout_cache().line_height();
    const qreal topPad = m_editorViewport->top_padding_px(), leftPad = m_editorViewport->left_padding_px();
    const int scrollX = horizontalScrollBar()->value(), scrollY = verticalScrollBar()->value(), vpW = viewport()->width();
    const size_t firstLn = m_editorViewport->first_visible_line(), lastLn = m_editorViewport->last_visible_line();
    auto lineTop = [&](size_t ln) {
        return topPad + static_cast<qreal>(m_editorViewport->buffer_line_to_visual_row(ln)) * lh - static_cast<qreal>(scrollY);
    };

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    for (const auto& span : m_overlaySpans) {
        if (!span.fullWidth || span.isCurrentLine || span.lineOneBased <= 0 || !span.background.isValid()) continue;
        const size_t ln = static_cast<size_t>(span.lineOneBased - 1);
        if (ln < firstLn || ln > lastLn || ln >= m_engine.line_count()) continue;
        QColor bg = span.background;
        bg.setAlpha((std::min)(bg.alpha(), 56));
        painter.fillRect(QRectF(0.0, lineTop(ln), static_cast<qreal>(vpW), lh), bg);
    }
    if (m_draggingExecutionPc && m_dragTargetLine > 0) {
        const size_t dl = static_cast<size_t>(m_dragTargetLine - 1);
        if (dl >= firstLn && dl <= lastLn) {
            const qreal y = lineTop(dl);
            painter.fillRect(QRectF(0.0, y, vpW, lh), QColor(245, 158, 11, 32));
            painter.setPen(QPen(QColor(245, 158, 11, 220), 1.5, Qt::DashLine));
            painter.drawLine(QPointF(0.0, y), QPointF(vpW, y));
        }
    }

    for (const auto& span : m_overlaySpans) {
        if (span.fullWidth || span.lineOneBased <= 0) continue;
        const size_t ln = static_cast<size_t>(span.lineOneBased - 1);
        if (ln < firstLn || ln > lastLn || ln >= m_engine.line_count()) continue;
        const QString qline = lineText(span.lineOneBased);
        const int s16 = std::clamp(span.startCol, 0, static_cast<int>(qline.size()));
        const int e16 = std::clamp(span.endCol, s16, static_cast<int>(qline.size()));
        const size_t sByte = (s16 == 0) ? 0u : static_cast<size_t>(qline.left(s16).toUtf8().size());
        const size_t eByte = (e16 == 0) ? 0u : static_cast<size_t>(qline.left(e16).toUtf8().size());
        const qreal x0 = leftPad + m_editorViewport->byte_to_visual_x(ln, sByte) - scrollX;
        const qreal x1 = leftPad + m_editorViewport->byte_to_visual_x(ln, eByte) - scrollX;
        const qreal y = lineTop(ln);
        if (span.background.isValid()) {
            QColor bg = span.background;
            bg.setAlpha((std::min)(bg.alpha(), 85));
            painter.fillRect(QRectF(x0, y, std::max<qreal>(4.0, x1 - x0), lh), bg);
        }
        if (span.waveUnderline && span.underlineColor.isValid()) {
            drawWaveLine(painter, x0, x1, y + lh - 2.0, span.underlineColor);
        }
    }

    const bool drawGhostVars = !m_inlineVarValues.isEmpty() && gridlock::core::ConfigManager::instance().inlineVariableValuesEnabled();
    const bool drawFoldEllipsis = !m_foldedStartLines.isEmpty();
    QVector<core::plugins::ExtmarkRecord> visExtmarks;
    if (m_pluginBridge && m_bufferId != 0u) {
        visExtmarks = m_pluginBridge->bufferStore()->extmarksInRange(
            m_bufferId, static_cast<uint32_t>(firstLn + 1), static_cast<uint32_t>(std::max<size_t>(firstLn + 1, lastLn + 1)));
    }
    if (drawGhostVars || !m_pluginAnnotations.isEmpty() || drawFoldEllipsis || !visExtmarks.isEmpty()) {
        const auto themePal = gridlock::core::ThemeManager::activePalette();
        QFont ghostFont = font(); ghostFont.setItalic(true);
        QFont badgeFont = font(); badgeFont.setBold(true); badgeFont.setPointSize((std::max)(8, font().pointSize() - 1));
        const QColor ghostColor = inlineGhostTextColor();
        const QFontMetrics bfm(badgeFont), gfm(ghostFont);
        for (size_t ln = firstLn; ln <= lastLn && ln < m_engine.line_count(); ++ln) {
            if (m_engine.is_line_hidden(ln)) continue;
            const int lineOneBased = static_cast<int>(ln) + 1;
            const qreal foldBadgeW = m_editorViewport ? m_editorViewport->collapsed_fold_badge_width(ln) : 0.0;
            int curX = static_cast<int>(std::round(leftPad + m_editorViewport->line_visual_width(ln) + foldBadgeW - scrollX)) + 20;
            const int top = static_cast<int>(std::round(lineTop(ln))), rowH = (std::max)(14, static_cast<int>(std::round(lh)));
            if (drawGhostVars) {
                if (const QString ghost = inlineGhostTextForLine(lineOneBased); !ghost.isEmpty() && curX < vpW - 16) {
                    painter.setFont(ghostFont); painter.setPen(ghostColor); painter.setBrush(Qt::NoBrush);
                    painter.drawText(QRect(curX, top, vpW - curX - 4, rowH), Qt::AlignLeft | Qt::AlignVCenter, ghost);
                    curX += gfm.horizontalAdvance(ghost) + 14;
                }
            }
            for (const auto& ann : m_pluginAnnotations) {
                if (ann.line != lineOneBased || curX >= vpW - 24) continue;
                const QString tok = ann.colorToken.trimmed().toLower();
                const QColor ac = (tok == QStringLiteral("error")) ? QColor("#ef4444") : (tok == QStringLiteral("warning")) ? QColor("#f59e0b")
                                  : (QColor::isValidColorName(ann.colorToken) ? QColor(ann.colorToken) : QColor("#38bdf8"));
                const int pillW = bfm.horizontalAdvance(ann.badgeText) + 12, pillH = (std::max)(14, rowH - 4);
                const QRect pillRect(curX, top + (rowH - pillH) / 2, pillW, pillH);
                QColor fill = ac; fill.setAlpha(42);
                painter.setPen(QPen(ac, 1.0)); painter.setBrush(fill); painter.drawRoundedRect(pillRect, 3.0, 3.0);
                painter.setFont(badgeFont); painter.setPen(ac); painter.drawText(pillRect, Qt::AlignCenter, ann.badgeText);
                curX += pillW + 8;
                if (!ann.detailText.isEmpty() && curX < vpW - 16) {
                    painter.setFont(ghostFont); QColor dc = ac; dc.setAlpha(205); painter.setPen(dc); painter.setBrush(Qt::NoBrush);
                    const QString elided = gfm.elidedText(ann.detailText, Qt::ElideRight, vpW - curX - 6);
                    painter.drawText(QRect(curX, top, vpW - curX - 6, rowH), Qt::AlignLeft | Qt::AlignVCenter, elided);
                    curX += gfm.horizontalAdvance(elided) + 12;
                }
            }
            for (const auto& ext : visExtmarks) {
                if (static_cast<int>(ext.line) != lineOneBased || ext.virtText.isEmpty() || curX >= vpW - 24) continue;
                const QColor vc = resolveExtmarkColor(ext.virtTextHlToken, themePal);
                painter.setFont(ghostFont); QColor dc = vc; dc.setAlpha(215); painter.setPen(dc); painter.setBrush(Qt::NoBrush);
                const QString elided = gfm.elidedText(ext.virtText, Qt::ElideRight, vpW - curX - 6);
                painter.drawText(QRect(curX, top, vpW - curX - 6, rowH), Qt::AlignLeft | Qt::AlignVCenter, elided);
                curX += gfm.horizontalAdvance(elided) + 12;
            }
        }
    }
    painter.restore();
}

void SourceCodeView::upsertPluginAnnotation(const PluginLineAnnotation& annotation) {
    if (annotation.annotationId.isEmpty() || annotation.line <= 0) return;
    bool updated = false;
    for (auto& existing : m_pluginAnnotations) {
        if (existing.annotationId == annotation.annotationId && (annotation.pluginId.isEmpty() || existing.pluginId == annotation.pluginId)) {
            existing = annotation; updated = true; break;
        }
    }
    static constexpr qsizetype kMaxPluginAnnotations = 4096;
    if (!updated) {
        if (m_pluginAnnotations.size() >= kMaxPluginAnnotations) m_pluginAnnotations.removeFirst();
        m_pluginAnnotations.append(annotation);
    }
    highlightCurrentLine();
    if (viewport()) viewport()->update();
}

void SourceCodeView::clearPluginAnnotations(const QString& pluginId, const QString& idPrefix) {
    const auto before = m_pluginAnnotations.size();
    m_pluginAnnotations.removeIf([&](const PluginLineAnnotation& a) {
        return (pluginId.isEmpty() || a.pluginId == pluginId) && (idPrefix.isEmpty() || a.annotationId.startsWith(idPrefix));
    });
    if (m_pluginAnnotations.size() != before) { highlightCurrentLine(); if (viewport()) viewport()->update(); }
}

QVector<SourceCodeView::PluginLineAnnotation> SourceCodeView::pluginAnnotationsForLine(int lineOneBased) const {
    QVector<PluginLineAnnotation> out;
    for (const auto& a : m_pluginAnnotations) if (a.line == lineOneBased) out.append(a);
    return out;
}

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
    }
    m_pluginBridge = bridge;
    if (m_pluginBridge) {
        m_editorMode = m_pluginBridge->keymapEngine()->editorMode();
        m_pluginBridgeDestroyedConn =
            connect(m_pluginBridge, &QObject::destroyed, this, [this]() {
                QObject::disconnect(m_pluginEditorModeConn);
                QObject::disconnect(m_pluginVimModeConn);
                m_pluginBridge = nullptr;
            });
        m_pluginEditorModeConn =
            connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::editorModeChanged,
                    this, &SourceCodeView::onPluginEditorModeChanged, Qt::UniqueConnection);
        m_pluginVimModeConn =
            connect(m_pluginBridge->keymapEngine(), &core::plugins::KeymapTrieEngine::vimModeChanged,
                    this, &SourceCodeView::setVimModeEnabled, Qt::UniqueConnection);
        bindEngineToPluginStore();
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
        QProcess proc;
        proc.setWorkingDirectory(workDir);
        proc.setProcessChannelMode(QProcess::SeparateChannels);
        proc.start(QStringLiteral("git"), args);
        if (!proc.waitForFinished(1500)) {
            proc.kill(); proc.waitForFinished(200);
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
    headTmp.write(headBytes); headTmp.flush();
    bufTmp.write(bufferText.toUtf8()); bufTmp.flush();

    int noIdxExit = -1;
    const QByteArray diffOut = runGit(
        {QStringLiteral("diff"), QStringLiteral("--no-index"), QStringLiteral("--no-color"),
         QStringLiteral("--no-ext-diff"), QStringLiteral("-U0"), QStringLiteral("--"),
         headTmp.fileName(), bufTmp.fileName()},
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
    if (m_largeFileMode || isPlainDataFile(m_currentFilePath)) {
        m_treeSitter->set_language(services::editor::EditorLanguage::PlainText);
        return;
    }
    const auto detected = services::editor::TreeSitterService::detect_from_filename(m_currentFilePath.toStdString());
    m_treeSitter->set_language(detected != services::editor::EditorLanguage::PlainText ? detected : m_languageMode);
}

void SourceCodeView::setCurrentFile(const QString& filePath) {
    m_probedCodeActionsByZeroLine.clear();
    m_pendingProbeZeroLineBySeq.clear();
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
        m_languageMode = services::editor::TreeSitterService::detect_from_filename(m_currentFilePath.toStdString());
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
    if (event && event->type() == QEvent::FontChange && m_editorViewport) {
        m_editorViewport->set_editor_font(font());
        updateTabStopDistance();
        syncSubwidgetGeometry();
    }
}

void SourceCodeView::setLanguageMode(LanguageMode mode) { m_languageMode = mode; updateSyntaxServiceLanguage(); }
void SourceCodeView::setDataDocHighlightingEnabled(bool enabled) { m_dataDocHighlightingEnabled = enabled; updateSyntaxServiceLanguage(); }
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
    if (m_readOnly) return;
    const auto& sels = m_editorViewport ? m_editorViewport->active_selections() : m_engine.selections();
    const size_t ln = m_engine.offset_to_point(sels.primary().active_byte).line;
    const auto lr = m_engine.line_range(ln);
    const std::string lineTxt = m_engine.line_text(ln);
    size_t ws = 0;
    while (ws < lineTxt.size() && (lineTxt[ws] == ' ' || lineTxt[ws] == '\t')) ++ws;
    if (lineTxt.compare(ws, 3, "// ") == 0) m_engine.replace_range(lr.start_byte + ws, 3, "");
    else if (lineTxt.compare(ws, 2, "//") == 0) m_engine.replace_range(lr.start_byte + ws, 2, "");
    else m_engine.replace_range(lr.start_byte + ws, 0, "// ");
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
