/**
 * @file ExpressionEvaluatorWidget.cpp
 * @brief Expression evaluator console dock implementation.
 *
 * Implements the ExpressionEvaluatorWidget dock widget containing expression input,
 * execution dispatch triggers, and a multi-rank result log console.
 */

#include "ExpressionEvaluatorWidget.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

namespace gridlock::ui {

/**
 * @brief Constructs a new ExpressionEvaluatorWidget.
 *
 * Sets up a 26px #21252b top target/action header strip, a flush borderless
 * #16181d history log console, and a docked 26px #21252b bottom 'eval>' prompt strip.
 *
 * @param parent Optional parent widget.
 */
ExpressionEvaluatorWidget::ExpressionEvaluatorWidget(QWidget* parent)
    : QDockWidget("Expression Evaluator", parent) {
    setContentsMargins(0, 0, 0, 0);

    // Container widget for dock contents with zero outer margins.
    QWidget* content = new QWidget(this);
    content->setContentsMargins(0, 0, 0, 0);
    auto* mainLayout = new QVBoxLayout(content);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // 1. Font-scaled top header strip: rank target selector, status badge, + Watch, and Clear.
    m_headerBar = new QWidget(content);
    m_headerBar->setObjectName(QStringLiteral("evaluatorHeaderBar"));

    auto* headerLayout = new QHBoxLayout(m_headerBar);
    headerLayout->setContentsMargins(6, 2, 6, 2);
    headerLayout->setSpacing(6);

    auto* targetLabel = new QLabel(tr("TARGET:"), m_headerBar);
    m_rankCombo = new QComboBox(m_headerBar);
    m_rankCombo->setObjectName(QStringLiteral("evaluatorRankCombo"));
    m_rankCombo->setToolTip(tr("Select the target rank or All Ranks for expression evaluation"));
    m_rankCombo->addItem(QStringLiteral("All Ranks"), -1);

    m_statusBadge = new QLabel(tr("DWARF / C++ EVALUATOR"), m_headerBar);
    auto* statusBadge = m_statusBadge;

    // Compact "+ Watch" action button to promote tested expressions directly to DifferentialGrid.
    m_watchBtn = new QPushButton(tr("+ Watch"), m_headerBar);
    m_watchBtn->setObjectName(QStringLiteral("evaluatorPromoteWatchBtn"));
    m_watchBtn->setToolTip(tr("Promote current expression to Watch Expressions dock"));

    m_clearBtn = new QPushButton(tr("Clear"), m_headerBar);
    m_clearBtn->setObjectName(QStringLiteral("evaluatorClearBtn"));
    m_clearBtn->setToolTip(tr("Clear evaluation history"));

    headerLayout->addWidget(targetLabel);
    headerLayout->addWidget(m_rankCombo);
    headerLayout->addWidget(statusBadge);
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_watchBtn);
    headerLayout->addWidget(m_clearBtn);

    // 2. Flush read-only multi-line history log.
    m_historyArea = new QPlainTextEdit(content);
    m_historyArea->setObjectName(QStringLiteral("evaluatorHistoryArea"));
    m_historyArea->setFrameShape(QFrame::NoFrame);
    m_historyArea->setReadOnly(true);
    m_historyArea->setPlaceholderText(
        tr("Enter an expression below and press Enter to evaluate. Use Up/Down arrows to recall previous expressions."));

    // 3. Docked font-scaled bottom expression prompt bar with 'eval>' prefix and Evaluate button.
    m_promptBar = new QWidget(content);
    m_promptBar->setObjectName(QStringLiteral("evaluatorPromptBar"));

    auto* inputLayout = new QHBoxLayout(m_promptBar);
    inputLayout->setContentsMargins(6, 2, 6, 2);
    inputLayout->setSpacing(6);

    m_promptLabel = new QLabel(tr("eval>"), m_promptBar);
    auto* promptLabel = m_promptLabel;

    m_inputField = new QLineEdit(m_promptBar);
    m_inputField->setObjectName(QStringLiteral("evaluatorInputEdit"));
    m_inputField->setPlaceholderText(tr("Enter C/C++ expression (e.g., data[0].coords.x, rank * sizeof(double))..."));
    m_inputField->setClearButtonEnabled(true);
    m_inputField->installEventFilter(this);

    m_evaluateBtn = new QPushButton(tr("Evaluate"), m_promptBar);
    m_evaluateBtn->setObjectName(QStringLiteral("evaluatorSubmitBtn"));

    inputLayout->addWidget(promptLabel);
    inputLayout->addWidget(m_inputField, 1);
    inputLayout->addWidget(m_evaluateBtn);

    mainLayout->addWidget(m_headerBar);
    mainLayout->addWidget(m_historyArea, 1);
    mainLayout->addWidget(m_promptBar);

    setWidget(content);

    // Lambda to dispatch trimmed expression to connected debugger backend and record history.
    auto triggerEval = [this]() {
        const QString expr = m_inputField->text().trimmed();
        if (!expr.isEmpty()) {
            if (m_commandHistory.isEmpty() || m_commandHistory.last() != expr) {
                m_commandHistory.append(expr);
                if (m_commandHistory.size() > 200) m_commandHistory.removeFirst();
            }
            m_historyCursor = -1;
            m_historyDraft.clear();
            emit evaluateRequested(expr);
            m_inputField->selectAll();
        }
    };

    // Connect evaluate button, Enter key, "+ Watch" promotion button, input change, and Clear button.
    connect(m_evaluateBtn, &QPushButton::clicked, this, triggerEval);
    connect(m_inputField, &QLineEdit::returnPressed, this, triggerEval);
    connect(m_inputField, &QLineEdit::textChanged, this, [this](const QString&) {
        updateInputActionStates();
    });
    connect(m_watchBtn, &QPushButton::clicked, this, &ExpressionEvaluatorWidget::promoteCurrentToWatch);
    connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
        if (m_historyArea) m_historyArea->clear();
        m_historyEntries.clear();
        if (m_batchFlushTimer) m_batchFlushTimer->stop();
        m_pendingBatchExpr.clear();
        m_pendingBatchRanks.clear();
        m_pendingBatchResults.clear();
    });

    m_batchFlushTimer = new QTimer(this);
    m_batchFlushTimer->setSingleShot(true);
    m_batchFlushTimer->setInterval(1200);
    connect(m_batchFlushTimer, &QTimer::timeout, this, &ExpressionEvaluatorWidget::flushPendingMultiRankBatch);
    updateInputActionStates();
    reloadStyle();
}

bool ExpressionEvaluatorWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_inputField && event && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Up) {
            if (!m_commandHistory.isEmpty()) {
                if (m_historyCursor < 0) {
                    m_historyDraft = m_inputField->text();
                    m_historyCursor = static_cast<int>(m_commandHistory.size()) - 1;
                } else if (m_historyCursor > 0) {
                    --m_historyCursor;
                }
                m_inputField->setText(m_commandHistory.at(m_historyCursor));
                m_inputField->end(false);
            }
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            if (m_historyCursor >= 0) {
                if (m_historyCursor + 1 < static_cast<int>(m_commandHistory.size())) {
                    ++m_historyCursor;
                    m_inputField->setText(m_commandHistory.at(m_historyCursor));
                } else {
                    m_historyCursor = -1;
                    m_inputField->setText(m_historyDraft);
                }
                m_inputField->end(false);
                return true;
            }
        }
    }
    return QDockWidget::eventFilter(watched, event);
}

void ExpressionEvaluatorWidget::updateInputActionStates() {
    const bool hasExpr = m_inputField && !m_inputField->text().trimmed().isEmpty();
    if (m_evaluateBtn) {
        m_evaluateBtn->setEnabled(hasExpr);
        m_evaluateBtn->setToolTip(hasExpr
                                      ? tr("Evaluate the current expression (Enter)")
                                      : tr("Enter an expression to evaluate"));
    }
    if (m_watchBtn) {
        m_watchBtn->setEnabled(hasExpr);
        m_watchBtn->setToolTip(hasExpr
                                   ? tr("Promote current expression to Watch Expressions dock")
                                   : tr("Enter an expression to promote to Watch Expressions"));
    }
}

void ExpressionEvaluatorWidget::reloadStyle() {
    auto& tm = gridlock::core::ThemeManager::instance();
    const auto pal = tm.paletteForTheme(tm.activeThemeId());
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);
    if (m_headerBar) {
        m_headerBar->setMinimumHeight(ctrlH + 4);
        m_headerBar->setStyleSheet(QStringLiteral(
            "#evaluatorHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %4; }"
            "#evaluatorHeaderBar QLabel { color: %3; font-family: %4; font-size: %5pt; font-weight: 600; }"
            "#evaluatorHeaderBar QComboBox { background-color: %6; color: %3; border: 1px solid %2; border-radius: 3px; "
            "padding: 1px 6px; font-family: %4; font-size: %5pt; }"
            "#evaluatorHeaderBar QPushButton { background-color: %6; color: %3; border: 1px solid %2; border-radius: 3px; "
            "padding: 1px 8px; font-family: %4; font-size: %5pt; font-weight: 400; }"
            "#evaluatorHeaderBar QPushButton:hover { background-color: %7; border-color: %8; }"
            "#evaluatorHeaderBar QPushButton:focus { border: 1.5px solid %8; outline: none; }"
            "#evaluatorHeaderBar QPushButton:disabled { background-color: %9; color: %10; border-color: %2; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.textHex, uiStack, uiPt,
                                            pal.surfaceHex, pal.hoverHex, pal.accentHex,
                                            pal.disabledBgHex, pal.disabledTextHex));
    }
    for (QWidget* w : {static_cast<QWidget*>(m_rankCombo), static_cast<QWidget*>(m_watchBtn),
                       static_cast<QWidget*>(m_clearBtn), static_cast<QWidget*>(m_inputField),
                       static_cast<QWidget*>(m_evaluateBtn)}) {
        if (w) w->setMinimumHeight(ctrlH);
    }
    if (m_statusBadge) {
        m_statusBadge->setStyleSheet(QStringLiteral("color: %1; font-family: %2; font-size: %3pt; font-weight: 600;")
                                         .arg(pal.mutedTextHex, uiStack, uiPt));
    }
    if (m_historyArea) {
        m_historyArea->setStyleSheet(QStringLiteral(
            "QPlainTextEdit#evaluatorHistoryArea { background-color: %1; color: %2; border: none; "
            "font-family: %3; font-size: %4pt; padding: 4px 6px; }")
                                         .arg(pal.canvasHex, pal.textHex, codeStack, codePt));
    }
    if (m_promptBar) {
        m_promptBar->setMinimumHeight(ctrlH + 4);
        m_promptBar->setStyleSheet(QStringLiteral(
            "#evaluatorPromptBar { background-color: %1; border-top: 1px solid %2; }"
            "#evaluatorPromptBar QLineEdit { background-color: %3; color: %4; border: 1px solid %2; border-radius: 3px; "
            "padding: 1px 6px; font-family: %5; font-size: %6pt; }"
            "#evaluatorPromptBar QLineEdit:focus { border-color: %7; }"
            "#evaluatorPromptBar QPushButton { background-color: %8; color: %4; border: 1px solid %2; border-radius: 3px; "
            "padding: 1px 10px; font-family: %9; font-size: %10pt; font-weight: 500; }"
            "#evaluatorPromptBar QPushButton:hover { background-color: %11; border-color: %7; }"
            "#evaluatorPromptBar QPushButton:focus { border: 1.5px solid %7; outline: none; }"
            "#evaluatorPromptBar QPushButton:disabled { background-color: %12; color: %13; border-color: %2; }")
                                       .arg(pal.headerHex, pal.borderHex, pal.canvasHex, pal.textHex,
                                            codeStack, codePt, pal.accentHex, pal.surfaceHex,
                                            uiStack, uiPt, pal.hoverHex, pal.disabledBgHex, pal.disabledTextHex));
    }
    if (m_promptLabel) {
        m_promptLabel->setStyleSheet(QStringLiteral(
            "color: %1; font-family: %2; font-size: %3pt; font-weight: 600;")
                                         .arg(pal.accentHex, codeStack, codePt));
    }
    rerenderHistory();
}

int ExpressionEvaluatorWidget::headerBarHeight() const {
    return m_headerBar ? m_headerBar->height() : 0;
}

int ExpressionEvaluatorWidget::promptBarHeight() const {
    return m_promptBar ? m_promptBar->height() : 0;
}

void ExpressionEvaluatorWidget::setExpression(const QString& expr) {
    if (m_inputField) m_inputField->setText(expr);
}

bool ExpressionEvaluatorWidget::promoteCurrentToWatch() {
    if (!m_inputField) return false;
    const QString expr = m_inputField->text().trimmed();
    if (expr.isEmpty()) return false;
    emit watchExpressionRequested(expr);
    return true;
}

void ExpressionEvaluatorWidget::setAvailableRankCount(int rankCount) {
    if (!m_rankCombo) return;
    const int prevData = m_rankCombo->currentData().toInt();
    QSignalBlocker sb(m_rankCombo);
    m_rankCombo->clear();
    m_rankCombo->addItem(QStringLiteral("All Ranks"), -1);
    if (rankCount > 1) {
        for (int r = 0; r < rankCount; ++r) {
            m_rankCombo->addItem(QStringLiteral("Rank %1").arg(r), r);
        }
    }
    const int idx = m_rankCombo->findData(prevData);
    m_rankCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

int ExpressionEvaluatorWidget::selectedTargetRank() const {
    return m_rankCombo ? m_rankCombo->currentData().toInt() : -1;
}

void ExpressionEvaluatorWidget::setSelectedTargetRank(int rankId) {
    if (!m_rankCombo) return;
    if (rankId >= 0 && m_rankCombo->findData(rankId) < 0) {
        if (rankId == 0) {
            m_rankCombo->addItem(QStringLiteral("Rank 0"), 0);
        } else {
            setAvailableRankCount(rankId + 1);
        }
    }
    const int idx = m_rankCombo->findData(rankId < 0 ? -1 : rankId);
    if (idx >= 0) m_rankCombo->setCurrentIndex(idx);
}

void ExpressionEvaluatorWidget::beginMultiRankEvaluation(const QString& expr, const QVector<int>& ranks) {
    if (!m_pendingBatchResults.isEmpty()) flushPendingMultiRankBatch();
    m_pendingBatchExpr = expr.trimmed();
    m_pendingBatchRanks.clear();
    m_pendingBatchResults.clear();
    for (int r : ranks) m_pendingBatchRanks.insert(r);
    if (!m_pendingBatchRanks.isEmpty() && m_batchFlushTimer) m_batchFlushTimer->start();
}

void ExpressionEvaluatorWidget::renderHistoryEntry(const HistoryEntry& entry) {
    if (!m_historyArea) return;
    if (!entry.isMultiRank) {
        m_historyArea->appendPlainText(
            QStringLiteral("[Rank %1] %2 = %3").arg(entry.singleRankId).arg(entry.expr, entry.singleResult));
        return;
    }
    const auto pal = gridlock::core::ThemeManager::activePalette();
    QStringList htmlParts;
    for (const auto& kv : entry.multiResults) {
        const QString valEsc = kv.second.toHtmlEscaped();
        const QString color = entry.divergent ? pal.warningHex : pal.successHex;
        htmlParts.append(QStringLiteral("<span style='color:%1;'>[Rank %2]:</span> <span style='color:%3;font-weight:%4;'>%5</span>")
                             .arg(pal.mutedTextHex)
                             .arg(kv.first)
                             .arg(color, entry.divergent ? QStringLiteral("700") : QStringLiteral("400"), valEsc));
    }
    const QString exprEsc = entry.expr.toHtmlEscaped();
    const QString divBadge = entry.divergent
                                 ? QStringLiteral(" <span style='color:%1;font-weight:700;'>[DIVERGENT]</span>").arg(pal.errorHex)
                                 : QString();
    m_historyArea->appendHtml(QStringLiteral("<span style='color:%1;'>%2</span> =&gt; %3%4")
                                  .arg(pal.infoHex, exprEsc, htmlParts.join(QStringLiteral("  |  ")), divBadge));
}

void ExpressionEvaluatorWidget::rerenderHistory() {
    if (!m_historyArea || m_historyEntries.isEmpty()) return;
    m_historyArea->clear();
    for (const auto& entry : m_historyEntries) {
        renderHistoryEntry(entry);
    }
}

void ExpressionEvaluatorWidget::flushPendingMultiRankBatch() {
    if (m_batchFlushTimer) m_batchFlushTimer->stop();
    if (m_pendingBatchResults.isEmpty()) {
        m_pendingBatchExpr.clear();
        m_pendingBatchRanks.clear();
        return;
    }
    QSet<QString> uniqueVals;
    QVector<std::pair<int, QString>> sortedResults;
    sortedResults.reserve(m_pendingBatchResults.size());
    for (auto it = m_pendingBatchResults.constBegin(); it != m_pendingBatchResults.constEnd(); ++it) {
        uniqueVals.insert(it.value().trimmed());
        sortedResults.append(std::make_pair(it.key(), it.value()));
    }
    std::sort(sortedResults.begin(), sortedResults.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    HistoryEntry entry;
    entry.isMultiRank = true;
    entry.expr = m_pendingBatchExpr;
    entry.multiResults = std::move(sortedResults);
    entry.divergent = (uniqueVals.size() > 1);
    if (m_historyEntries.size() >= 500) m_historyEntries.removeFirst();
    m_historyEntries.append(entry);
    renderHistoryEntry(entry);

    m_pendingBatchExpr.clear();
    m_pendingBatchRanks.clear();
    m_pendingBatchResults.clear();
}

void ExpressionEvaluatorWidget::appendResult(int rankId, const QString& expr, const QString& result) {
    if (!m_pendingBatchRanks.isEmpty() && expr.trimmed() == m_pendingBatchExpr && m_pendingBatchRanks.contains(rankId)) {
        m_pendingBatchResults.insert(rankId, result);
        m_pendingBatchRanks.remove(rankId);
        if (m_pendingBatchRanks.isEmpty()) flushPendingMultiRankBatch();
        return;
    }
    HistoryEntry entry;
    entry.isMultiRank = false;
    entry.singleRankId = rankId;
    entry.expr = expr;
    entry.singleResult = result;
    if (m_historyEntries.size() >= 500) m_historyEntries.removeFirst();
    m_historyEntries.append(entry);
    renderHistoryEntry(entry);
}

}  // namespace gridlock::ui

