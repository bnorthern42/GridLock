/**
 * @file OpenMpTaskWidget.cpp
 * @brief Implementation of the compact OpenMP Task & `depend(in|out|inout)` table and DAG graph widget.
 */

#include "OpenMpTaskWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

#include <QAbstractItemView>
#include <QColor>
#include <QComboBox>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

constexpr int kTaskItemKindRole = Qt::UserRole;
constexpr int kTaskIdRole = Qt::UserRole + 1;
constexpr int kFrameFileRole = Qt::UserRole + 2;
constexpr int kFrameLineRole = Qt::UserRole + 3;
constexpr int kFrameAddrRole = Qt::UserRole + 4;

enum TaskItemKind : int {
    KindTaskNode = 4,
    KindTaskFrameNode = 5
};

enum FilterMode : int {
    FilterAll = 0,
    FilterActive = 1,
    FilterSuspended = 2,
    FilterQueued = 3,
    FilterBlocked = 4
};

QString dependencyLocatorKey(const gridlock::core::hpc::OmpTaskDependency& dep) {
    if (dep.address != 0ULL) {
        return QStringLiteral("0x%1").arg(dep.address, 0, 16);
    }
    return dep.expression.trimmed();
}

QString dependencyDisplayLocator(const gridlock::core::hpc::OmpTaskDependency& dep) {
    if (!dep.expression.trimmed().isEmpty()) return dep.expression.trimmed();
    if (dep.address != 0ULL) return QStringLiteral("0x%1").arg(dep.address, 0, 16);
    return QStringLiteral("<anon>");
}

bool isWriteDependKind(gridlock::core::hpc::OmpTaskDependKind k) {
    using K = gridlock::core::hpc::OmpTaskDependKind;
    return k == K::Out || k == K::InOut || k == K::MutexInOutSet;
}

bool dependenciesConflict(gridlock::core::hpc::OmpTaskDependKind prior,
                          gridlock::core::hpc::OmpTaskDependKind later) {
    // OpenMP depend conflict rules: RAW (out/inout -> in/inout), WAR (in/inout -> out/inout),
    // and WAW (out/inout -> out/inout). Pure in -> in does not conflict.
    return isWriteDependKind(prior) || isWriteDependKind(later);
}

QString formatDependencySummary(const gridlock::core::hpc::OmpTaskInfo& task,
                                const QVector<OmpTaskGraphEdge>& unmetBlockers) {
    QStringList clauseParts;
    for (const auto& dep : task.dependencies) {
        clauseParts.append(QStringLiteral("%1:%2")
                               .arg(OpenMpTaskWidget::dependKindLabel(dep.kind),
                                    dependencyDisplayLocator(dep)));
    }
    QString base;
    if (!clauseParts.isEmpty()) {
        base = QStringLiteral("depend(%1)").arg(clauseParts.join(QStringLiteral(", ")));
    }
    if (!unmetBlockers.isEmpty()) {
        QStringList blockerParts;
        for (const auto& edge : unmetBlockers) {
            blockerParts.append(QStringLiteral("#%1 (%2:%3)")
                                    .arg(edge.fromTaskId)
                                    .arg(OpenMpTaskWidget::dependKindLabel(edge.dependKind), edge.locator));
        }
        const QString blockStr = QStringLiteral("BLOCKED by %1").arg(blockerParts.join(QStringLiteral(", ")));
        return base.isEmpty() ? blockStr : QStringLiteral("%1 | %2").arg(base).arg(blockStr);
    }
    return base;
}

}  // namespace

// -----------------------------------------------------------------------------
// OpenMpTaskGraphView
// -----------------------------------------------------------------------------

OpenMpTaskGraphView::OpenMpTaskGraphView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("openMpTaskGraphView"));
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setMouseTracking(false);
}

QSize OpenMpTaskGraphView::sizeHint() const {
    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const int minH = (std::max)(156, fm.height() * 8 + 40);
    return QSize(420, minH);
}

QSize OpenMpTaskGraphView::minimumSizeHint() const {
    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const int minH = (std::max)(116, fm.height() * 5 + 32);
    return QSize(180, minH);
}

double OpenMpTaskGraphView::minRenderedNodeHeight() const {
    if (m_nodeRects.isEmpty()) return 0.0;
    double minH = m_nodeRects.first().rect.height();
    for (const auto& nl : std::as_const(m_nodeRects)) {
        minH = (std::min)(minH, nl.rect.height());
    }
    return minH;
}

void OpenMpTaskGraphView::setTaskGraph(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks,
                                       const OmpTaskGraphSummary& summary) {
    m_tasks = tasks;
    m_summary = summary;
    m_taskIndexById.clear();
    m_taskIndexById.reserve(m_tasks.size());
    for (qsizetype i = 0; i < m_tasks.size(); ++i) {
        m_taskIndexById.insert(m_tasks.at(i).taskId, i);
    }
    recomputeLayout();
    if (m_selectedTaskId != 0ULL && !m_rectByTaskId.contains(m_selectedTaskId)) {
        m_selectedTaskId = 0;
    }
    update();
}

void OpenMpTaskGraphView::setSelectedTaskId(uint64_t taskId) {
    if (m_selectedTaskId == taskId) return;
    m_selectedTaskId = taskId;
    update();
}

void OpenMpTaskGraphView::refreshLayout() {
    recomputeLayout();
    update();
}

void OpenMpTaskGraphView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    recomputeLayout();
}

void OpenMpTaskGraphView::recomputeLayout() {
    m_nodeRects.clear();
    m_rectByTaskId.clear();
    if (m_tasks.isEmpty()) return;

    // Assign topological layers from parent-child and dependency edges (bounded for safety).
    QHash<uint64_t, int> layerById;
    for (const auto& tk : std::as_const(m_tasks)) layerById.insert(tk.taskId, 0);

    const int maxPasses = (std::min)(static_cast<int>(m_tasks.size()), 12);
    for (int pass = 0; pass < maxPasses; ++pass) {
        bool changed = false;
        auto relax = [&](const QVector<OmpTaskGraphEdge>& edges) {
            for (const auto& e : edges) {
                if (!layerById.contains(e.fromTaskId) || !layerById.contains(e.toTaskId)) continue;
                if (e.fromTaskId == e.toTaskId) continue;
                const int nextLayer = (std::min)(layerById.value(e.fromTaskId) + 1, 8);
                if (nextLayer > layerById.value(e.toTaskId)) {
                    layerById[e.toTaskId] = nextLayer;
                    changed = true;
                }
            }
        };
        relax(m_summary.parentEdges);
        relax(m_summary.dependencyEdges);
        if (!changed) break;
    }

    QHash<int, QVector<uint64_t>> columns;
    int maxLayer = 0;
    for (const auto& tk : std::as_const(m_tasks)) {
        const int l = layerById.value(tk.taskId, 0);
        maxLayer = (std::max)(maxLayer, l);
        columns[l].append(tk.taskId);
    }

    QFont smallF = gridlock::core::ThemeManager::codeFont();
    smallF.setPointSizeF((std::max)(7.5, smallF.pointSizeF() - 1.0));
    const QFontMetrics fm(smallF);
    const double minNodeH = static_cast<double>((std::max)(36, fm.height() * 2 + 14));
    const double maxNodeH = static_cast<double>((std::max)(52, fm.height() * 2 + 24));

    const int viewW = (width() > 0) ? width() : sizeHint().width();
    const int viewH = (height() > 0) ? height() : sizeHint().height();
    const double padX = 12.0;
    const double padY = 8.0;
    const int colCount = maxLayer + 1;
    const double availW = (std::max)(40.0, static_cast<double>(viewW) - 2.0 * padX);
    const double colStep = availW / static_cast<double>(colCount);
    const double maxColNodeW = (std::max)(48.0, colStep - 16.0);
    const double nodeW = (std::min)(maxColNodeW, 184.0);

    for (int c = 0; c <= maxLayer; ++c) {
        const QVector<uint64_t> ids = columns.value(c);
        const int rows = (std::max)(1, static_cast<int>(ids.size()));
        const double availH = (std::max)(minNodeH * rows + 6.0 * (rows - 1),
                                         static_cast<double>(viewH) - 2.0 * padY);
        const double rowStep = availH / static_cast<double>(rows);
        const double nodeH = (std::max)(minNodeH, (std::min)(rowStep - 8.0, maxNodeH));
        const double x = padX + c * colStep + (std::max)(0.0, (colStep - nodeW) * 0.5);

        for (int r = 0; r < ids.size(); ++r) {
            const double y = padY + r * rowStep + (std::max)(0.0, (rowStep - nodeH) * 0.5);
            const QRectF rect(x, y, nodeW, nodeH);
            m_nodeRects.append(NodeLayout{ids.at(r), rect, c});
            m_rectByTaskId.insert(ids.at(r), rect);
        }
    }
}

void OpenMpTaskGraphView::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.fillRect(rect(), QColor(pal.canvasHex));

    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    QFont smallF = codeF;
    smallF.setPointSizeF((std::max)(7.5, codeF.pointSizeF() - 1.0));
    p.setFont(smallF);

    if (m_tasks.isEmpty()) {
        p.setPen(QColor(pal.mutedTextHex));
        p.drawText(rect(), Qt::AlignCenter, tr("No active, suspended, or queued OpenMP tasks"));
        return;
    }

    auto drawEdge = [&](const OmpTaskGraphEdge& e, const QColor& color, Qt::PenStyle style, const QString& tag) {
        if (!m_rectByTaskId.contains(e.fromTaskId) || !m_rectByTaskId.contains(e.toTaskId)) return;
        const QRectF rFrom = m_rectByTaskId.value(e.fromTaskId);
        const QRectF rTo = m_rectByTaskId.value(e.toTaskId);
        const QPointF p1(rFrom.right(), rFrom.center().y());
        const QPointF p2(rTo.left(), rTo.center().y());

        QPen pen(color, e.isUnmetBlocker ? 1.8 : 1.2, style);
        p.setPen(pen);
        QPainterPath path;
        path.moveTo(p1);
        const double midX = (p1.x() + p2.x()) * 0.5;
        path.cubicTo(QPointF(midX, p1.y()), QPointF(midX, p2.y()), p2);
        p.drawPath(path);

        // Compact arrowhead at target node edge.
        const double angle = std::atan2(p2.y() - p1.y(), (std::max)(1.0, p2.x() - p1.x()));
        constexpr double kArrow = 6.0;
        const QPointF a1 = p2 - QPointF(std::cos(angle - 0.45) * kArrow, std::sin(angle - 0.45) * kArrow);
        const QPointF a2 = p2 - QPointF(std::cos(angle + 0.45) * kArrow, std::sin(angle + 0.45) * kArrow);
        p.drawLine(p2, a1);
        p.drawLine(p2, a2);

        if (!tag.isEmpty()) {
            const QPointF labelPt((p1.x() + p2.x()) * 0.5 - 16.0, (p1.y() + p2.y()) * 0.5 - 3.0);
            p.setPen(color);
            p.drawText(labelPt, tag);
        }
    };

    const QColor parentEdgeColor(pal.mutedTextHex);
    const QColor depOkColor(pal.accentHex);
    const QColor depBlockedColor(pal.errorHex);
    for (const auto& pe : std::as_const(m_summary.parentEdges)) {
        drawEdge(pe, parentEdgeColor, Qt::DashLine, QString());
    }
    for (const auto& de : std::as_const(m_summary.dependencyEdges)) {
        const QString tag = OpenMpTaskWidget::dependKindLabel(de.dependKind);
        drawEdge(de, de.isUnmetBlocker ? depBlockedColor : depOkColor, Qt::SolidLine, tag);
    }

    const QColor activeBorder(pal.successHex);
    const QColor suspBorder(pal.warningHex);
    const QColor queuedBorder(pal.infoHex);
    const QColor blockedBorder(pal.errorHex);
    const QColor nodeFill(pal.headerHex);
    const QColor textCol(pal.textHex);
    const QColor accentCol(pal.accentHex);
    const QFontMetrics fm(smallF);

    for (const auto& nl : std::as_const(m_nodeRects)) {
        const auto idxIt = m_taskIndexById.constFind(nl.taskId);
        if (idxIt == m_taskIndexById.constEnd() || idxIt.value() < 0 || idxIt.value() >= m_tasks.size()) continue;
        const gridlock::core::hpc::OmpTaskInfo* tk = &m_tasks.at(idxIt.value());
        const bool isBlocked = m_summary.unmetBlockersByTaskId.contains(tk->taskId);
        const auto cat = OpenMpTaskWidget::classifyTaskState(tk->state);

        QColor border = activeBorder;
        if (isBlocked) border = blockedBorder;
        else if (cat == OmpTaskStateCategory::Suspended) border = suspBorder;
        else if (cat == OmpTaskStateCategory::Queued) border = queuedBorder;

        const bool selected = (m_selectedTaskId == tk->taskId);
        p.setBrush(nodeFill);
        p.setPen(QPen(selected ? accentCol : border, selected ? 2.2 : 1.4));
        p.drawRoundedRect(nl.rect, 4.0, 4.0);

        const QString flags = OpenMpTaskWidget::formatTaskFlags(*tk);
        const QString title = QStringLiteral("#%1 %2").arg(tk->taskId).arg(tk->label);
        const QString sub = QStringLiteral("%1 %2").arg(tk->state).arg(flags).trimmed();
        const int innerW = (std::max)(24, static_cast<int>(nl.rect.width()) - 12);
        const double lineH = static_cast<double>(fm.height() + 2);
        const double topY = nl.rect.top() + (std::max)(3.0, (nl.rect.height() - lineH * 2.0) * 0.5);
        const QRectF topLine(nl.rect.left() + 6.0, topY, innerW, lineH);
        const QRectF botLine(nl.rect.left() + 6.0, topY + lineH, innerW, lineH);

        p.setPen(textCol);
        p.drawText(topLine, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(title, Qt::ElideRight, innerW));
        p.setPen(border);
        p.drawText(botLine, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(sub, Qt::ElideRight, innerW));
    }
    if (hasFocus()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accentCol, 2.0));
        p.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

void OpenMpTaskGraphView::keyPressEvent(QKeyEvent* event) {
    if (!event || m_nodeRects.isEmpty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    int curIdx = -1;
    for (int i = 0; i < m_nodeRects.size(); ++i) {
        if (m_nodeRects.at(i).taskId == m_selectedTaskId) {
            curIdx = i;
            break;
        }
    }
    switch (event->key()) {
        case Qt::Key_Right:
        case Qt::Key_Down: {
            const int nextIdx = (curIdx < 0) ? 0 : (curIdx + 1) % m_nodeRects.size();
            setSelectedTaskId(m_nodeRects.at(nextIdx).taskId);
            event->accept();
            return;
        }
        case Qt::Key_Left:
        case Qt::Key_Up: {
            const int prevIdx = (curIdx <= 0) ? (m_nodeRects.size() - 1) : (curIdx - 1);
            setSelectedTaskId(m_nodeRects.at(prevIdx).taskId);
            event->accept();
            return;
        }
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            if (m_selectedTaskId != 0) {
                emit taskNodeClicked(static_cast<quint64>(m_selectedTaskId));
                event->accept();
                return;
            }
            break;
        case Qt::Key_Escape:
            setSelectedTaskId(0);
            event->accept();
            return;
        default:
            break;
    }
    QWidget::keyPressEvent(event);
}

void OpenMpTaskGraphView::mousePressEvent(QMouseEvent* event) {
    if (event && event->button() == Qt::LeftButton) {
        const QPointF pt = event->position();
        for (const auto& nl : std::as_const(m_nodeRects)) {
            if (nl.rect.contains(pt)) {
                setSelectedTaskId(nl.taskId);
                emit taskNodeClicked(static_cast<quint64>(nl.taskId));
                event->accept();
                return;
            }
        }
    }
    QWidget::mousePressEvent(event);
}

// -----------------------------------------------------------------------------
// OpenMpTaskWidget
// -----------------------------------------------------------------------------

OpenMpTaskWidget::OpenMpTaskWidget(QWidget* parent) : QWidget(parent) {
    setupUi();
    reloadStyle();
    clearTasks();
}

OmpTaskStateCategory OpenMpTaskWidget::classifyTaskState(const QString& stateText) {
    const QString s = stateText.trimmed().toLower();
    if (s.contains(QStringLiteral("suspend")) || s.contains(QStringLiteral("yield")) ||
        s.contains(QStringLiteral("pause"))) {
        return OmpTaskStateCategory::Suspended;
    }
    if (s.contains(QStringLiteral("queue")) || s.contains(QStringLiteral("defer")) ||
        s.contains(QStringLiteral("wait")) || s.contains(QStringLiteral("pend")) ||
        s.contains(QStringLiteral("ready")) || s.contains(QStringLiteral("block"))) {
        return OmpTaskStateCategory::Queued;
    }
    return OmpTaskStateCategory::Active;
}

QString OpenMpTaskWidget::dependKindLabel(gridlock::core::hpc::OmpTaskDependKind kind) {
    using K = gridlock::core::hpc::OmpTaskDependKind;
    switch (kind) {
        case K::In: return QStringLiteral("in");
        case K::Out: return QStringLiteral("out");
        case K::InOut: return QStringLiteral("inout");
        case K::MutexInOutSet: return QStringLiteral("mutexinoutset");
        case K::DepObj: return QStringLiteral("depobj");
    }
    return QStringLiteral("in");
}

QString OpenMpTaskWidget::formatTaskFlags(const gridlock::core::hpc::OmpTaskInfo& task) {
    QStringList flags;
    flags.append(task.isTied ? QStringLiteral("tied") : QStringLiteral("untied"));
    if (task.isFinal) flags.append(QStringLiteral("final"));
    if (task.isImplicit) flags.append(QStringLiteral("implicit"));
    return QStringLiteral("[%1]").arg(flags.join(QStringLiteral(", ")));
}

OmpTaskGraphSummary OpenMpTaskWidget::analyzeTaskGraph(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks) {
    OmpTaskGraphSummary summary;
    QSet<uint64_t> knownIds;
    for (const auto& tk : tasks) {
        knownIds.insert(tk.taskId);
        switch (classifyTaskState(tk.state)) {
            case OmpTaskStateCategory::Active: ++summary.activeCount; break;
            case OmpTaskStateCategory::Suspended: ++summary.suspendedCount; break;
            case OmpTaskStateCategory::Queued: ++summary.queuedCount; break;
        }
    }

    // 1. Parent-child lineage edges for tasks whose generating/parent task is present in the snapshot.
    for (const auto& tk : tasks) {
        const uint64_t parentId = (tk.generatingTaskId != 0ULL) ? tk.generatingTaskId : tk.parentTaskId;
        if (parentId != 0ULL && parentId != tk.taskId && knownIds.contains(parentId)) {
            OmpTaskGraphEdge pe;
            pe.fromTaskId = parentId;
            pe.toTaskId = tk.taskId;
            pe.isParentChild = true;
            summary.parentEdges.append(std::move(pe));
        }
    }

    // 2. OpenMP depend(in|out|inout) edges and unmet dependency blockers.
    QSet<QString> emittedEdgeKeys;
    for (qsizetype i = 0; i < tasks.size(); ++i) {
        const auto& tk = tasks.at(i);
        for (const auto& dep : tk.dependencies) {
            const QString key = dependencyLocatorKey(dep);
            const QString displayLoc = dependencyDisplayLocator(dep);

            auto recordEdge = [&](uint64_t predId) {
                if (predId == 0ULL || predId == tk.taskId) return;
                const QString sig = QStringLiteral("%1->%2:%3:%4")
                                        .arg(predId)
                                        .arg(tk.taskId)
                                        .arg(static_cast<int>(dep.kind))
                                        .arg(displayLoc);
                if (emittedEdgeKeys.contains(sig)) return;
                emittedEdgeKeys.insert(sig);

                OmpTaskGraphEdge edge;
                edge.fromTaskId = predId;
                edge.toTaskId = tk.taskId;
                edge.isParentChild = false;
                edge.isUnmetBlocker = !dep.satisfied;
                edge.dependKind = dep.kind;
                edge.locator = displayLoc;
                if (edge.isUnmetBlocker) {
                    summary.unmetBlockersByTaskId[tk.taskId].append(edge);
                    ++summary.unmetBlockerEdgeCount;
                }
                summary.dependencyEdges.append(std::move(edge));
            };

            if (dep.blockerTaskId != 0ULL) {
                recordEdge(dep.blockerTaskId);
                continue;
            }

            if (key.isEmpty()) continue;
            // Resolve conflicting earlier tasks sharing the same dependency locator (OpenMP sibling ordering).
            for (qsizetype p = i; p > 0; --p) {
                const auto& prior = tasks.at(p - 1);
                if (prior.taskId == tk.taskId) continue;
                bool matchedConflict = false;
                for (const auto& priorDep : prior.dependencies) {
                    if (dependencyLocatorKey(priorDep) != key) continue;
                    if (dependenciesConflict(priorDep.kind, dep.kind)) {
                        recordEdge(prior.taskId);
                        matchedConflict = true;
                        break;
                    }
                }
                // Stop scanning past the latest writer barrier on this locator (latest write serializes earlier ops).
                if (matchedConflict) {
                    bool priorWasWrite = false;
                    for (const auto& priorDep : prior.dependencies) {
                        if (dependencyLocatorKey(priorDep) == key && isWriteDependKind(priorDep.kind)) {
                            priorWasWrite = true;
                            break;
                        }
                    }
                    if (priorWasWrite) break;
                }
            }
        }
    }

    summary.blockedTaskCount = summary.unmetBlockersByTaskId.size();
    return summary;
}

void OpenMpTaskWidget::setupUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_headerBar = new QWidget(this);
    m_headerBar->setObjectName(QStringLiteral("openMpTaskHeaderBar"));
    auto* hdrLay = new QHBoxLayout(m_headerBar);
    hdrLay->setContentsMargins(6, 2, 6, 2);
    hdrLay->setSpacing(6);

    auto* titleLbl = new QLabel(tr("TASKS & DEPENDENCIES"), m_headerBar);
    titleLbl->setObjectName(QStringLiteral("openMpTaskTitleLabel"));

    m_summaryLabel = new QLabel(m_headerBar);
    m_summaryLabel->setObjectName(QStringLiteral("openMpTaskSummaryLabel"));

    m_stateFilter = new QComboBox(m_headerBar);
    m_stateFilter->setObjectName(QStringLiteral("openMpTaskStateFilter"));
    m_stateFilter->setToolTip(tr("Filter OpenMP tasks by execution state or unmet depend() blockers"));
    m_stateFilter->addItem(tr("All Tasks"), FilterAll);
    m_stateFilter->addItem(tr("Active"), FilterActive);
    m_stateFilter->addItem(tr("Suspended"), FilterSuspended);
    m_stateFilter->addItem(tr("Queued"), FilterQueued);
    m_stateFilter->addItem(tr("Blocked"), FilterBlocked);

    m_graphToggleBtn = new QPushButton(tr("DAG"), m_headerBar);
    m_graphToggleBtn->setObjectName(QStringLiteral("openMpTaskGraphToggleBtn"));
    m_graphToggleBtn->setCheckable(true);
    m_graphToggleBtn->setChecked(true);
    m_graphToggleBtn->setToolTip(tr("Show or hide the compact OpenMP task dependency DAG"));

    hdrLay->addWidget(titleLbl);
    hdrLay->addWidget(m_summaryLabel, 1);
    hdrLay->addWidget(m_stateFilter);
    hdrLay->addWidget(m_graphToggleBtn);
    root->addWidget(m_headerBar);

    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setObjectName(QStringLiteral("openMpTaskSplitter"));
    m_splitter->setChildrenCollapsible(false);

    m_taskTree = new QTreeWidget(m_splitter);
    m_taskTree->setObjectName(QStringLiteral("openMpTaskTree"));
    m_taskTree->setColumnCount(4);
    m_taskTree->setHeaderLabels({QStringLiteral("OpenMP Task / Lineage & Creation Backtrace"),
                                 QStringLiteral("State / Flags / Thread"),
                                 QStringLiteral("Dependencies & Blockers"),
                                 QStringLiteral("Location")});
    m_taskTree->setFrameShape(QFrame::NoFrame);
    m_taskTree->setAlternatingRowColors(true);
    m_taskTree->setUniformRowHeights(true);
    m_taskTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    QHeaderView* hdr = m_taskTree->header();
    hdr->setMinimumSectionSize(56);
    hdr->setStretchLastSection(true);
    hdr->setSectionResizeMode(0, QHeaderView::Stretch);
    hdr->setSectionResizeMode(1, QHeaderView::Interactive);
    hdr->setSectionResizeMode(2, QHeaderView::Interactive);
    hdr->setSectionResizeMode(3, QHeaderView::Interactive);

    m_graphView = new OpenMpTaskGraphView(m_splitter);

    m_splitter->addWidget(m_taskTree);
    m_splitter->addWidget(m_graphView);
    m_splitter->setStretchFactor(0, 62);
    m_splitter->setStretchFactor(1, 38);
    root->addWidget(m_splitter, 1);

    connect(m_stateFilter, &QComboBox::currentIndexChanged, this, [this](int) { populateTaskTree(); });
    connect(m_graphToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        if (m_graphView) m_graphView->setVisible(checked && !m_tasks.isEmpty());
    });
    connect(m_taskTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (!item) return;
        const int kind = item->data(0, kTaskItemKindRole).toInt();
        if (kind == KindTaskFrameNode) {
            emit taskCreationFrameActivated(item->data(0, kFrameFileRole).toString(),
                                            item->data(0, kFrameLineRole).toInt(),
                                            item->data(0, kFrameAddrRole).toULongLong());
        } else if (kind == KindTaskNode) {
            const uint64_t tid = item->data(0, kTaskIdRole).toULongLong();
            if (m_graphView) m_graphView->setSelectedTaskId(tid);
            emit taskSelected(static_cast<quint64>(tid));
        }
    });
    connect(m_taskTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
        if (!cur || cur->data(0, kTaskItemKindRole).toInt() != KindTaskNode) return;
        const uint64_t tid = cur->data(0, kTaskIdRole).toULongLong();
        if (m_graphView) m_graphView->setSelectedTaskId(tid);
    });
    connect(m_graphView, &OpenMpTaskGraphView::taskNodeClicked, this, [this](quint64 taskId) {
        selectTaskInTree(static_cast<uint64_t>(taskId));
        emit taskSelected(taskId);
    });
}

void OpenMpTaskWidget::setTasks(const QVector<gridlock::core::hpc::OmpTaskInfo>& tasks) {
    m_tasks = tasks;
    m_summary = analyzeTaskGraph(m_tasks);

    if (m_summaryLabel) {
        if (m_tasks.isEmpty()) {
            m_summaryLabel->setText(tr("0 tasks"));
        } else {
            const QString blockedPart =
                (m_summary.unmetBlockerEdgeCount > 0)
                    ? QStringLiteral(" | %1 unmet dep(s)").arg(m_summary.unmetBlockerEdgeCount)
                    : QString();
            m_summaryLabel->setText(QStringLiteral("%1 active | %2 suspended | %3 queued%4")
                                        .arg(m_summary.activeCount)
                                        .arg(m_summary.suspendedCount)
                                        .arg(m_summary.queuedCount)
                                        .arg(blockedPart));
        }
    }

    populateTaskTree();
    if (m_graphView) {
        m_graphView->setTaskGraph(m_tasks, m_summary);
        const bool showGraph = (m_graphToggleBtn ? m_graphToggleBtn->isChecked() : true) && !m_tasks.isEmpty();
        m_graphView->setVisible(showGraph);
    }
}

void OpenMpTaskWidget::clearTasks() {
    setTasks({});
}

void OpenMpTaskWidget::populateTaskTree() {
    if (!m_taskTree) return;
    const QSignalBlocker sb(m_taskTree);
    m_taskTree->clear();

    const int filter = m_stateFilter ? m_stateFilter->currentData().toInt() : FilterAll;
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QColor activeFg(pal.successHex);
    const QColor warnFg(pal.warningHex);
    const QColor queuedFg(pal.infoHex);
    const QColor alertFg(pal.errorHex);
    const QColor mutedFg(pal.mutedTextHex);

    QHash<uint64_t, const gridlock::core::hpc::OmpTaskInfo*> taskById;
    QVector<uint64_t> visibleIds;
    QSet<uint64_t> visibleSet;
    for (const auto& tk : std::as_const(m_tasks)) {
        taskById.insert(tk.taskId, &tk);
        const auto cat = classifyTaskState(tk.state);
        const bool isBlocked = m_summary.unmetBlockersByTaskId.contains(tk.taskId);
        bool keep = true;
        if (filter == FilterActive) keep = (cat == OmpTaskStateCategory::Active);
        else if (filter == FilterSuspended) keep = (cat == OmpTaskStateCategory::Suspended);
        else if (filter == FilterQueued) keep = (cat == OmpTaskStateCategory::Queued);
        else if (filter == FilterBlocked) keep = isBlocked;
        if (keep) {
            visibleIds.append(tk.taskId);
            visibleSet.insert(tk.taskId);
        }
    }

    QHash<uint64_t, QVector<uint64_t>> childIdsByParent;
    QVector<uint64_t> rootIds;
    for (uint64_t id : std::as_const(visibleIds)) {
        const auto* tk = taskById.value(id, nullptr);
        if (!tk) continue;
        const uint64_t pid = (tk->generatingTaskId != 0ULL) ? tk->generatingTaskId : tk->parentTaskId;
        if (pid != 0ULL && pid != id && visibleSet.contains(pid)) {
            childIdsByParent[pid].append(id);
        } else {
            rootIds.append(id);
        }
    }

    QSet<uint64_t> inserted;
    std::function<void(uint64_t, QTreeWidgetItem*)> addTaskNode = [&](uint64_t id, QTreeWidgetItem* parentItem) {
        if (inserted.contains(id)) return;
        const auto* tk = taskById.value(id, nullptr);
        if (!tk) return;
        inserted.insert(id);

        auto* tkItem = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_taskTree);
        QString lineageNote;
        const uint64_t genId = (tk->generatingTaskId != 0ULL) ? tk->generatingTaskId : tk->parentTaskId;
        if (genId > 0 && tk->schedulingTaskId > 0) {
            lineageNote = QStringLiteral(" (gen #%1, sched #%2)").arg(genId).arg(tk->schedulingTaskId);
        } else if (genId > 0) {
            lineageNote = QStringLiteral(" (parent #%1)").arg(genId);
        } else if (tk->schedulingTaskId > 0) {
            lineageNote = QStringLiteral(" (sched #%1)").arg(tk->schedulingTaskId);
        }

        const QString flagsTag = formatTaskFlags(*tk);
        tkItem->setText(0, QStringLiteral("Task #%1%2 %3: %4")
                               .arg(tk->taskId)
                               .arg(lineageNote, flagsTag, tk->label));

        const QString threadTag =
            (tk->ompThreadNum >= 0) ? QStringLiteral("OMP #%1").arg(tk->ompThreadNum) : QStringLiteral("unbound");
        const QString teamTag = (tk->teamId > 0) ? QStringLiteral(", Team #%1").arg(tk->teamId) : QString();
        tkItem->setText(1, QStringLiteral("%1 (%2%3)").arg(tk->state).arg(threadTag).arg(teamTag));

        const QVector<OmpTaskGraphEdge> blockers = m_summary.unmetBlockersByTaskId.value(tk->taskId);
        const QString depSummary = formatDependencySummary(*tk, blockers);
        tkItem->setText(2, depSummary.isEmpty() ? QStringLiteral("-") : depSummary);
        tkItem->setText(3, QStringLiteral("%1 creator frame(s)").arg(tk->creationBacktrace.size()));
        tkItem->setData(0, kTaskItemKindRole, KindTaskNode);
        tkItem->setData(0, kTaskIdRole, static_cast<qulonglong>(tk->taskId));

        const auto cat = classifyTaskState(tk->state);
        if (cat == OmpTaskStateCategory::Suspended) tkItem->setForeground(1, warnFg);
        else if (cat == OmpTaskStateCategory::Queued) tkItem->setForeground(1, queuedFg);
        else tkItem->setForeground(1, activeFg);

        if (!blockers.isEmpty()) {
            tkItem->setForeground(2, alertFg);
            QFont bf = tkItem->font(2);
            bf.setBold(true);
            tkItem->setFont(2, bf);
        } else if (depSummary.isEmpty()) {
            tkItem->setForeground(2, mutedFg);
        }

        // Attach creation backtrace frames first so existing child(0) indexing for leaf tasks stays intact.
        for (int fi = 0; fi < tk->creationBacktrace.size(); ++fi) {
            const auto& fr = tk->creationBacktrace.at(fi);
            auto* frItem = new QTreeWidgetItem(tkItem);
            const QString base = fr.file.isEmpty() ? QString() : QFileInfo(fr.file).fileName();
            frItem->setText(0, QStringLiteral("#%1 %2").arg(fi).arg(fr.function));
            frItem->setText(1, QStringLiteral("created at"));
            frItem->setText(2, QString());
            frItem->setText(3, (!base.isEmpty() && fr.line > 0) ? QStringLiteral("%1:%2").arg(base).arg(fr.line) : base);
            frItem->setData(0, kTaskItemKindRole, KindTaskFrameNode);
            frItem->setData(0, kFrameFileRole, fr.file);
            frItem->setData(0, kFrameLineRole, fr.line);
            frItem->setData(0, kFrameAddrRole, static_cast<qulonglong>(fr.address));
        }

        // Attach child tasks under this parent task to visualize parent-child lineage.
        const QVector<uint64_t> kids = childIdsByParent.value(id);
        for (uint64_t kidId : kids) {
            addTaskNode(kidId, tkItem);
        }
    };

    for (uint64_t rootId : std::as_const(rootIds)) addTaskNode(rootId, nullptr);
    // Surface any cyclic parent references cleanly.
    for (uint64_t id : std::as_const(visibleIds)) addTaskNode(id, nullptr);

    m_taskTree->expandAll();
}

void OpenMpTaskWidget::selectTaskInTree(uint64_t taskId) {
    if (!m_taskTree || taskId == 0ULL) return;
    std::function<QTreeWidgetItem*(QTreeWidgetItem*)> findNode = [&](QTreeWidgetItem* item) -> QTreeWidgetItem* {
        if (!item) return nullptr;
        if (item->data(0, kTaskItemKindRole).toInt() == KindTaskNode &&
            item->data(0, kTaskIdRole).toULongLong() == taskId) {
            return item;
        }
        for (int i = 0; i < item->childCount(); ++i) {
            if (QTreeWidgetItem* found = findNode(item->child(i))) return found;
        }
        return nullptr;
    };
    for (int i = 0; i < m_taskTree->topLevelItemCount(); ++i) {
        if (QTreeWidgetItem* found = findNode(m_taskTree->topLevelItem(i))) {
            m_taskTree->setCurrentItem(found);
            m_taskTree->scrollToItem(found);
            return;
        }
    }
}

void OpenMpTaskWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const QFontMetrics uiFm(uiF);
    const QFontMetrics codeFm(codeF);
    const int ctrlH = (std::max)(22, uiFm.height() + 6);
    const int minSectionW = (std::max)(56, uiFm.horizontalAdvance(QStringLiteral("State")) + 20);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString codePt = QString::number(codeF.pointSizeF(), 'g', 4);

    if (m_headerBar) m_headerBar->setMinimumHeight(ctrlH + 2);
    if (m_stateFilter) m_stateFilter->setMinimumHeight(ctrlH);
    if (m_graphToggleBtn) m_graphToggleBtn->setMinimumHeight(ctrlH);
    if (m_taskTree && m_taskTree->header()) {
        m_taskTree->header()->setMinimumSectionSize(minSectionW);
        m_taskTree->setColumnWidth(1, (std::max)(126, codeFm.horizontalAdvance(QStringLiteral("suspended (OMP #0)")) + 18));
        m_taskTree->setColumnWidth(2, (std::max)(150, codeFm.horizontalAdvance(QStringLiteral("depend(inout:A) | BLOCKED")) + 16));
        m_taskTree->setColumnWidth(3, (std::max)(100, codeFm.horizontalAdvance(QStringLiteral("9 creator frame(s)")) + 14));
    }

    setStyleSheet(QStringLiteral(
        "#openMpTaskHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %8; } "
        "#openMpTaskTitleLabel { color: %3; font-family: %8; font-size: %10pt; font-weight: 700; background: transparent; } "
        "#openMpTaskSummaryLabel { color: %5; font-family: %8; font-size: %10pt; font-weight: 600; background: transparent; } "
        "QComboBox#openMpTaskStateFilter, QPushButton#openMpTaskGraphToggleBtn { background-color: %4; color: %3; "
        "border: 1px solid %2; border-radius: 3px; padding: 2px 8px; font-family: %8; font-size: %10pt; font-weight: 600; } "
        "QPushButton#openMpTaskGraphToggleBtn:checked { background-color: %5; color: %7; border-color: %5; } "
        "QTreeWidget#openMpTaskTree { background-color: %4; alternate-background-color: %6; color: %3; "
        "border: none; font-family: %9; font-size: %11pt; } "
        "QTreeWidget#openMpTaskTree::item:selected { background-color: %5; color: %7; }")
        .arg(pal.headerHex)
        .arg(pal.borderHex)
        .arg(pal.textHex)
        .arg(pal.canvasHex)
        .arg(pal.accentHex)
        .arg(pal.altRowHex)
        .arg(pal.accentTextHex)
        .arg(uiStack)
        .arg(codeStack)
        .arg(uiPt)
        .arg(codePt));

    populateTaskTree();
    if (m_graphView) m_graphView->refreshLayout();
}

}  // namespace gridlock::ui
