/**
 * @file VariablesDockWidget.cpp
 * @brief Implementation of hierarchical variable tree dock widget.
 *
 * Implements tree view configuration, asynchronous data fetching via
 * VariableTreeModel, rank selector updates, and memory inspector triggers.
 */

#include "VariablesDockWidget.hpp"
#include "CallStackDockWidget.hpp"
#include "../widgets/EmptyStateItemView.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QFont>
#include <QFontMetrics>
#include <QPointer>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QTextOption>
#include <QVBoxLayout>

namespace gridlock {

namespace {

/**
 * @class VariableFilterProxyModel
 * @brief Recursive case-insensitive multi-column filter and sort proxy for variable trees.
 */
class VariableFilterProxyModel final : public QSortFilterProxyModel {
public:
    /** @brief Configures recursive case-insensitive filtering and dynamic column sorting. */
    explicit VariableFilterProxyModel(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent) {
        // Keep matching leaf fields visible together with their parent struct chain.
        setRecursiveFilteringEnabled(true);
        setFilterCaseSensitivity(Qt::CaseInsensitive);
        setSortCaseSensitivity(Qt::CaseInsensitive);
        setDynamicSortFilter(true);
    }

protected:
    /** @brief Accepts a source row when Name, Value, or Type matches the active search pattern. */
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override {
        const QRegularExpression rx = filterRegularExpression();
        if (rx.pattern().isEmpty() || !sourceModel()) {
            return true;
        }
        // Match filter text against Name (0), Value (1), or Type (2) columns.
        for (int col = 0; col < 3; ++col) {
            const QModelIndex idx = sourceModel()->index(sourceRow, col, sourceParent);
            const QString text = sourceModel()->data(idx, Qt::DisplayRole).toString();
            if (text.contains(rx)) {
                return true;
            }
        }
        return false;
    }

    /** @brief Keeps `[Registers & ELF Symbols]` below DWARF locals and preserves canonical order inside it. */
    bool lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const override {
        if (const auto* vtm = qobject_cast<const VariableTreeModel*>(sourceModel())) {
            const bool leftSynth = vtm->isSyntheticNode(sourceLeft);
            const bool rightSynth = vtm->isSyntheticNode(sourceRight);
            if (!sourceLeft.parent().isValid() && !sourceRight.parent().isValid() && leftSynth != rightSynth) {
                return (sortOrder() == Qt::AscendingOrder) ? !leftSynth : leftSynth;
            }
            if (leftSynth && rightSynth) {
                return (sortOrder() == Qt::AscendingOrder)
                           ? (sourceLeft.row() < sourceRight.row())
                           : (sourceLeft.row() > sourceRight.row());
            }
        }
        return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);
    }
};

}  // namespace

/**
 * @brief Constructs the variables widget and initializes default empty tree model.
 * @param parent Optional parent widget.
 */
VariablesDockWidget::VariablesDockWidget(QWidget* parent)
    : QWidget(parent), m_coordinator(nullptr), m_currentRankId(0) {
    // Instantiate initial unattached tree model (kept parented to widget for findChild lookups).
    m_model = new VariableTreeModel(nullptr, this);
    bindModelSignals();
    setupUi();
}

void VariablesDockWidget::bindModelSignals() {
    if (!m_model) return;
    connect(m_model, &VariableTreeModel::variableEditRequested,
            this, &VariablesDockWidget::variableEditRequested);
    connect(m_model, &VariableTreeModel::topLevelLocalsResolved,
            this, [this](int rankId, int dwarfLocalCount) {
                if (rankId != m_currentRankId) return;
                m_localsResolvedForStop = true;
                m_lastResolvedLocalCount = dwarfLocalCount;
                refreshAssemblyInspectionGroup(true);
            });
}

VariablesDockWidget::~VariablesDockWidget() = default;

/**
 * @brief Promotes a local variable name to the Watch Expressions differential grid.
 * @param variableName Local variable or expression string to watch across MPI ranks.
 * @return True if a non-empty variable name was promoted, false otherwise.
 */
bool VariablesDockWidget::promoteVariableToWatch(const QString& variableName) {
    const QString trimmed = variableName.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    emit watchExpressionRequested(trimmed);
    return true;
}

/**
 * @brief Binds a coordinator backend and re-initializes variable tree model.
 * @param coordinator Active IBackendCoordinator instance.
 */
void VariablesDockWidget::setCoordinator(::IBackendCoordinator* coordinator) {
    if (m_coordinator == coordinator && m_model != nullptr) {
        return;
    }
    if (m_coordinator) {
        disconnect(m_coordinator.data(), nullptr, this, nullptr);
    }
    m_lastRankStates.clear();
    if (m_model) {
        if (m_proxyModel) m_proxyModel->setSourceModel(nullptr);
        delete m_model;
        m_model = nullptr;
    }
    m_coordinator = coordinator;
    m_model = new VariableTreeModel(coordinator, this);
    bindModelSignals();
    m_proxyModel->setSourceModel(m_model);
    if (m_pluginBridge) setPluginHostBridge(m_pluginBridge);

    if (m_coordinator) {
        // Wire polymorphic rank and session state change notifications to variable tree refreshes.
        connect(m_coordinator.data(), &IBackendCoordinator::rankStateChanged, this, &VariablesDockWidget::onRankStateChanged);
        connect(m_coordinator.data(), &IBackendCoordinator::sessionStateChanged, this, [this](BackendSessionState state) {
            if (state == BackendSessionState::Paused) {
                RankState rs; rs.setExecutionState(RankExecutionState::Stopped);
                onRankStateChanged(m_currentRankId, rs);
            } else if (state == BackendSessionState::Running || state == BackendSessionState::Disconnected) {
                m_lastRankStates.clear();
            }
        });
        onProcessCountChanged();
    }
    emit coordinatorBound(m_coordinator.data());
}

void VariablesDockWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const int ctrlH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPtStr = QString::number(uiF.pointSizeF(), 'g', 4);
    if (QWidget* headerBar = findChild<QWidget*>(QStringLiteral("variablesHeaderBar"))) {
        headerBar->setMinimumHeight(ctrlH + 4);
        headerBar->setStyleSheet(QStringLiteral(
            "#variablesHeaderBar { background-color: %1; border-bottom: 1px solid %2; font-family: %7; }"
            "#variablesHeaderBar QLabel { color: %3; font-family: %7; font-size: %8pt; font-weight: 600; }"
            "QComboBox#variablesRankSelector { background-color: %4; color: %3; border: 1px solid %2; border-radius: 3px; padding: 0px 6px; font-family: %7; font-size: %8pt; }"
            "QComboBox#variablesRankSelector QAbstractItemView { background-color: %4; color: %3; selection-background-color: %5; selection-color: %6; border: 1px solid %2; }"
            "QLineEdit#variableSearchEdit { background-color: %4; color: %3; border: 1px solid %2; border-radius: 3px; padding: 0px 6px; font-family: %7; font-size: %8pt; }")
                                     .arg(pal.headerHex, pal.borderHex, pal.textHex, pal.canvasHex,
                                          pal.accentHex, pal.accentTextHex, uiStack, uiPtStr));
    }
    if (m_rankSelector) {
        m_rankSelector->setMinimumHeight(ctrlH);
        QPalette cp = m_rankSelector->palette();
        cp.setColor(QPalette::Button, QColor(pal.canvasHex));
        cp.setColor(QPalette::Base, QColor(pal.canvasHex));
        cp.setColor(QPalette::ButtonText, QColor(pal.textHex));
        cp.setColor(QPalette::Text, QColor(pal.textHex));
        cp.setColor(QPalette::WindowText, QColor(pal.textHex));
        m_rankSelector->setPalette(cp);
    }
    if (m_searchEdit) m_searchEdit->setMinimumHeight(ctrlH);
    if (m_variablesTree) {
        m_variablesTree->setFont(uiF);
        if (m_variablesTree->viewport()) m_variablesTree->viewport()->update();
    }
}

void VariablesDockWidget::clear() {
    m_lastRankStates.clear();
    m_hasAssemblyStopContext = false;
    m_localsResolvedForStop = false;
    m_lastResolvedLocalCount = 0;
    m_assemblyCtx.registers.clear();
    if (m_model) m_model->clear();
}

void VariablesDockWidget::setElfInspector(const gridlock::core::ElfBinaryInspector* inspector) {
    m_assemblyCtx.elfInspector = inspector;
    if (!inspector) {
        m_assemblyProvider.invalidateCache();
    }
}

void VariablesDockWidget::setMemoryReader(gridlock::models::AssemblyInspectionContext::MemoryReader reader) {
    m_assemblyCtx.memoryReader = std::move(reader);
}

void VariablesDockWidget::updateAssemblyInspectionContext(
    int rankId,
    bool isAssemblyFrame,
    gridlock::core::hpc::CpuArch arch,
    const QList<std::pair<QString, QString>>& registers) {
    if (rankId != m_currentRankId) return;
    m_assemblyCtx.rankId = rankId;
    m_assemblyCtx.isAssemblyFrame = isAssemblyFrame;
    m_assemblyCtx.arch = arch;
    m_assemblyCtx.registers = registers;
    m_hasAssemblyStopContext = true;
    refreshAssemblyInspectionGroup(true);
}

void VariablesDockWidget::refreshAssemblyInspectionGroup(bool autoExpandRoot) {
    if (!m_model) return;
    const int localsCount = m_model->dwarfLocalCount();
    const bool showSynthetic =
        m_hasAssemblyStopContext &&
        (m_assemblyCtx.isAssemblyFrame ||
         (m_localsResolvedForStop && m_lastResolvedLocalCount == 0 && localsCount == 0));

    if (!showSynthetic) {
        m_model->clearAssemblyInspectionGroup();
        return;
    }

    auto synthRoot = m_assemblyProvider.buildSyntheticRoot(m_assemblyCtx, nullptr);
    m_model->setAssemblyInspectionGroup(std::move(synthRoot));
    if (autoExpandRoot && m_variablesTree && m_proxyModel) {
        const QModelIndex srcRoot = m_model->assemblyInspectionRootIndex();
        if (srcRoot.isValid()) {
            const QModelIndex proxyRoot = m_proxyModel->mapFromSource(srcRoot);
            if (proxyRoot.isValid()) {
                m_variablesTree->expand(proxyRoot);
            }
        }
    }
}

void VariablesDockWidget::setPluginHostBridge(gridlock::core::plugins::PluginHostBridge* bridge) {
    if (m_visualizerConn) QObject::disconnect(m_visualizerConn);
    m_pluginBridge = bridge;
    if (!m_model) return;
    if (m_pluginBridge && m_pluginBridge->typeVisualizerBridge()) {
        auto* visBridge = m_pluginBridge->typeVisualizerBridge();
        m_visualizerConn = connect(
            visBridge, &gridlock::core::plugins::TypeVisualizerBridge::visualizersChanged,
            this, [this]() { if (m_model) m_model->refreshCustomVisualizers(); });
        QPointer<gridlock::core::plugins::TypeVisualizerBridge> safeVisBridge(visBridge);
        m_model->setTypeVisualizerResolver(
            [safeVisBridge](int rankId, const QString& name, const QString& expr,
                            const QString& typeName, const QString& rawValue, uint64_t address) {
                VariableTreeModel::CustomVariableVisualization out;
                if (!safeVisBridge) return out;
                const auto eval = safeVisBridge->evaluate(rankId, name, expr, typeName, rawValue, address);
                if (!eval.matched) return out;
                out.matched = true;
                out.summary = eval.summary;
                out.children.reserve(eval.children.size());
                for (const auto& ch : eval.children) {
                    out.children.append({ch.name, ch.value, ch.type});
                }
                return out;
            });
    } else {
        m_model->setTypeVisualizerResolver(nullptr);
    }
}

/**
 * @brief Constructs layout, scope/search header bar, and sortable variable tree view.
 */
void VariablesDockWidget::setupUi() {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Two-row compact header strip so narrow side docks keep rank selector and filter readable.
    QWidget* headerBar = new QWidget(this);
    headerBar->setObjectName(QStringLiteral("variablesHeaderBar"));

    QVBoxLayout* headerStack = new QVBoxLayout(headerBar);
    headerStack->setContentsMargins(6, 3, 6, 3);
    headerStack->setSpacing(4);

    QHBoxLayout* scopeRow = new QHBoxLayout();
    scopeRow->setContentsMargins(0, 0, 0, 0);
    scopeRow->setSpacing(6);
    QLabel* scopeLabel = new QLabel(tr("Scope:"), headerBar);
    scopeLabel->setObjectName(QStringLiteral("variablesScopeLabel"));
    scopeLabel->setVisible(false);
    m_rankSelector = new QComboBox(headerBar);
    m_rankSelector->setObjectName(QStringLiteral("variablesRankSelector"));
    m_rankSelector->setMinimumWidth(118);
    m_rankSelector->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_rankSelector->addItem(QStringLiteral("Rank 0 (Master)"), 0);
    m_rankSelector->setCurrentIndex(0);
    m_rankSelector->setVisible(false);
    scopeRow->addWidget(scopeLabel);
    scopeRow->addWidget(m_rankSelector, 1);
    headerStack->addLayout(scopeRow);

    m_searchEdit = new QLineEdit(headerBar);
    m_searchEdit->setObjectName(QStringLiteral("variableSearchEdit"));
    m_searchEdit->setAccessibleName(tr("Filter variables"));
    m_searchEdit->setPlaceholderText(tr("Filter variables by name, value, or type..."));
    m_searchEdit->setClearButtonEnabled(true);
    headerStack->addWidget(m_searchEdit);
    layout->addWidget(headerBar);
    reloadStyle();
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) { reloadStyle(); });

    // Configure recursive filter/sort proxy wrapping the source VariableTreeModel.
    m_proxyModel = new VariableFilterProxyModel(this);
    m_proxyModel->setSourceModel(m_model);

    // Main Area: Borderless sortable tree view rendering variable names, values, and data types.
    m_variablesTree = new gridlock::ui::EmptyStateItemView<QTreeView>(
        [this]() {
            if (m_searchEdit && !m_searchEdit->text().trimmed().isEmpty()) {
                return tr("No variables match the active filter.");
            }
            return tr("No variables in scope.\nPause execution or select a stack frame to inspect locals.");
        },
        this);
    m_variablesTree->setAccessibleName(tr("Local variables"));
    m_variablesTree->setFrameShape(QFrame::NoFrame);
    m_variablesTree->setAlternatingRowColors(true);
    m_variablesTree->setModel(m_proxyModel);
    m_variablesTree->setRootIsDecorated(true);
    m_variablesTree->setIndentation(16);
    m_variablesTree->setItemsExpandable(true);
    m_variablesTree->setExpandsOnDoubleClick(false);
    m_variablesTree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_variablesTree->setSortingEnabled(true);
    m_variablesTree->sortByColumn(0, Qt::AscendingOrder);
    m_variablesTree->setContextMenuPolicy(Qt::CustomContextMenu);

    // Enable interactive user resizing across all three columns with clean defaults.
    QHeaderView* hdr = m_variablesTree->header();
    hdr->setVisible(true);
    hdr->setMinimumSectionSize(48);
    hdr->setSectionsMovable(false);
    hdr->setStretchLastSection(true);
    hdr->setSectionResizeMode(0, QHeaderView::Interactive);
    hdr->setSectionResizeMode(1, QHeaderView::Interactive);
    hdr->setSectionResizeMode(2, QHeaderView::Interactive);
    m_variablesTree->setColumnWidth(0, 180);
    m_variablesTree->setColumnWidth(1, 220);
    m_variablesTree->setColumnWidth(2, 120);

    layout->addWidget(m_variablesTree, 1);

    // Re-query local variables when user changes active rank selection in combo box.
    connect(m_rankSelector, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &VariablesDockWidget::onRankSelected);

    // Filter rows live across all columns and expand already-fetched subtrees containing matches.
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (!m_proxyModel || !m_variablesTree) return;
        const QString escaped = QRegularExpression::escape(text.trimmed());
        m_proxyModel->setFilterRegularExpression(
            QRegularExpression(escaped, QRegularExpression::CaseInsensitiveOption));
        if (!text.trimmed().isEmpty()) {
            std::function<void(const QModelIndex&)> expandLoadedMatches = [&](const QModelIndex& parentIdx) {
                const int rows = m_proxyModel->rowCount(parentIdx);
                for (int r = 0; r < rows; ++r) {
                    const QModelIndex childProxy = m_proxyModel->index(r, 0, parentIdx);
                    const QModelIndex childSrc = m_proxyModel->mapToSource(childProxy);
                    if (m_model && !m_model->canFetchMore(childSrc) && m_proxyModel->rowCount(childProxy) > 0) {
                        m_variablesTree->expand(childProxy);
                        expandLoadedMatches(childProxy);
                    }
                }
            };
            expandLoadedMatches(QModelIndex());
        }
    });

    // Fetch lazy child members when any parent row expands (mapping proxy -> source index).
    connect(m_variablesTree, &QTreeView::expanded, this, [this](const QModelIndex& proxyIdx) {
        if (m_model && m_proxyModel) {
            m_model->fetchMore(m_proxyModel->mapToSource(proxyIdx));
        }
    });

    // Clicking a pointer value opens Memory View; clicking a {...} composite expands its fields.
    connect(m_variablesTree, &QTreeView::clicked, this, [this](const QModelIndex& proxyIdx) {
        if (!proxyIdx.isValid() || !m_model || !m_proxyModel) return;
        const QModelIndex srcIdx = m_proxyModel->mapToSource(proxyIdx);
        const QModelIndex valueIndex = m_model->index(srcIdx.row(), 1, srcIdx.parent());
        const QString valueStr = m_model->data(valueIndex, Qt::DisplayRole).toString().trimmed();
        const QModelIndex row0 = proxyIdx.siblingAtColumn(0);
        static const QRegularExpression kLeadingHexRe(QStringLiteral("^(0x[0-9a-fA-F]+)"));
        const QRegularExpressionMatch hexMatch = kLeadingHexRe.match(valueStr);
        if (hexMatch.hasMatch() && m_coordinator) {
            m_coordinator->readMemory(m_currentRankId, hexMatch.captured(1), 256);
        } else if (proxyIdx.column() == 1 &&
                   (valueStr == QStringLiteral("{...}") || valueStr.startsWith(QLatin1Char('{'))) &&
                   !m_variablesTree->isExpanded(row0)) {
            m_variablesTree->expand(row0);
        }
    });

    // Double-clicking an expandable composite toggles expansion; double-clicking a synthetic register/ELF/stack
    // leaf promotes it to Watch Expressions / Differential Grid; double-clicking a DWARF leaf opens inline editing.
    connect(m_variablesTree, &QTreeView::doubleClicked, this, [this](const QModelIndex& proxyIdx) {
        if (!proxyIdx.isValid() || !m_proxyModel) return;
        const QModelIndex row0 = proxyIdx.siblingAtColumn(0);
        if (m_proxyModel->hasChildren(row0)) {
            m_variablesTree->setExpanded(row0, !m_variablesTree->isExpanded(row0));
            return;
        }
        if (m_model) {
            const QModelIndex srcIdx = m_proxyModel->mapToSource(row0);
            if (m_model->isSyntheticNode(srcIdx)) {
                const QString typ = m_model->data(srcIdx.siblingAtColumn(2), Qt::DisplayRole).toString().trimmed();
                if (typ != QLatin1String("status") && typ != QLatin1String("group") &&
                    typ != QLatin1String("assembly")) {
                    const QString expr = m_model->expressionPath(srcIdx).trimmed();
                    if (!expr.isEmpty()) {
                        (void)promoteVariableToWatch(expr);
                    }
                }
                return;
            }
        }
        if (proxyIdx.column() != 1) {
            m_variablesTree->edit(proxyIdx.siblingAtColumn(1));
        }
    });

    auto* copyShortcut = new QShortcut(QKeySequence::Copy, m_variablesTree);
    copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(copyShortcut, &QShortcut::activated, this, [this]() { copySelectedVariableValue(); });

    // Right-clicking a variable row opens a context menu including dynamic Plugin Actions.
    connect(m_variablesTree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex proxyIdx = m_variablesTree->indexAt(pos);
        QPointer<QMenu> menu(createContextMenuForIndex(proxyIdx, this));
        if (!menu) return;
        menu->exec(m_variablesTree->viewport()->mapToGlobal(pos));
        if (menu) menu->deleteLater();
    });
}

QMenu* VariablesDockWidget::createContextMenuForIndex(const QModelIndex& proxyIdx, QWidget* menuParent) {
    if (!proxyIdx.isValid() || !m_model || !m_proxyModel) return nullptr;
    const QModelIndex srcIdx = m_proxyModel->mapToSource(proxyIdx);
    QString exprPath = m_model->expressionPath(srcIdx.siblingAtColumn(0)).trimmed();
    if (exprPath.isEmpty()) exprPath = m_model->data(srcIdx.siblingAtColumn(0), Qt::DisplayRole).toString().trimmed();
    if (exprPath.isEmpty()) return nullptr;
    const QString varName = m_model->data(srcIdx.siblingAtColumn(0), Qt::DisplayRole).toString().trimmed();
    const QString varVal = m_model->data(srcIdx.siblingAtColumn(1), Qt::DisplayRole).toString().trimmed();
    const QString varTyp = m_model->data(srcIdx.siblingAtColumn(2), Qt::DisplayRole).toString().trimmed();
    const bool isSynth = m_model->isSyntheticNode(srcIdx.siblingAtColumn(0));
    const bool isContainerOrStatus = (varTyp == QLatin1String("group") ||
                                      varTyp == QLatin1String("assembly") ||
                                      varTyp == QLatin1String("status"));
    const uint64_t rawMemAddr = m_model->memoryAddressForIndex(srcIdx.siblingAtColumn(0));
    uint64_t resolvedMemAddr = rawMemAddr;
    if (resolvedMemAddr == 0ULL && !varVal.isEmpty()) {
        static const QRegularExpression kHexAddrRe(QStringLiteral("(?:^|[\\s(=])0x([0-9a-fA-F]{4,16})\\b"));
        if (const auto hm = kHexAddrRe.match(varVal); hm.hasMatch()) {
            bool ok = false;
            const uint64_t parsed = hm.captured(1).toULongLong(&ok, 16);
            if (ok && parsed != 0ULL) resolvedMemAddr = parsed;
        }
    }
    auto extractStructTypeName = [](const QString& rawType) -> QString {
        QString cleaned = rawType.trimmed();
        if (cleaned.isEmpty()) return {};
        static const QRegularExpression kQualRe(QStringLiteral("\\b(?:const|volatile|restrict|struct|class|union|enum)\\b"));
        cleaned.remove(kQualRe);
        cleaned.remove(QRegularExpression(QStringLiteral("\\[[^\\]]*\\]")));
        cleaned.remove(QLatin1Char('*'));
        cleaned.remove(QLatin1Char('&'));
        cleaned = cleaned.trimmed();
        if (cleaned.isEmpty()) return {};
        static const QSet<QString> kPrimitives = {
            QStringLiteral("void"), QStringLiteral("bool"), QStringLiteral("char"),
            QStringLiteral("signed char"), QStringLiteral("unsigned char"),
            QStringLiteral("short"), QStringLiteral("unsigned short"), QStringLiteral("short int"),
            QStringLiteral("int"), QStringLiteral("unsigned"), QStringLiteral("unsigned int"),
            QStringLiteral("long"), QStringLiteral("unsigned long"), QStringLiteral("long int"),
            QStringLiteral("long long"), QStringLiteral("unsigned long long"),
            QStringLiteral("float"), QStringLiteral("double"), QStringLiteral("long double"),
            QStringLiteral("size_t"), QStringLiteral("ssize_t"), QStringLiteral("ptrdiff_t"),
            QStringLiteral("int8_t"), QStringLiteral("uint8_t"), QStringLiteral("int16_t"), QStringLiteral("uint16_t"),
            QStringLiteral("int32_t"), QStringLiteral("uint32_t"), QStringLiteral("int64_t"), QStringLiteral("uint64_t"),
            QStringLiteral("intptr_t"), QStringLiteral("uintptr_t"), QStringLiteral("register"),
            QStringLiteral("group"), QStringLiteral("assembly"), QStringLiteral("status")};
        if (kPrimitives.contains(cleaned.toLower())) return {};
        return cleaned;
    };
    const QString structTypeName = (!isSynth && !isContainerOrStatus) ? extractStructTypeName(varTyp) : QString();
    const bool isLeafEditable =
        srcIdx.isValid() && m_model->flags(srcIdx.siblingAtColumn(1)).testFlag(Qt::ItemIsEditable);

    auto* menu = new QMenu(menuParent ? menuParent : this);
    const QPersistentModelIndex persistentProxy(proxyIdx);

    QAction* setValAct = menu->addAction(tr("Set Value..."));
    setValAct->setEnabled(isLeafEditable);
    connect(setValAct, &QAction::triggered, this, [this, persistentProxy, isLeafEditable]() {
        if (isLeafEditable && m_variablesTree && persistentProxy.isValid()) {
            m_variablesTree->edit(QModelIndex(persistentProxy).siblingAtColumn(1));
        }
    });
    QAction* inspectFullAct = menu->addAction(tr("Inspect Full Value..."));
    connect(inspectFullAct, &QAction::triggered, this, [this, exprPath, varTyp, varVal]() {
        inspectFullValue(QStringLiteral("%1 (%2)").arg(exprPath, varTyp.isEmpty() ? QStringLiteral("value") : varTyp),
                         varVal.isEmpty() ? exprPath : varVal);
    });
    menu->addSeparator();
    QAction* copyValAct = menu->addAction(tr("Copy Value (Ctrl+C)"));
    connect(copyValAct, &QAction::triggered, this, [varVal, exprPath]() {
        QApplication::clipboard()->setText(varVal.isEmpty() ? exprPath : varVal);
    });
    QAction* copyExprAct = menu->addAction(tr("Copy Expression"));
    connect(copyExprAct, &QAction::triggered, this, [exprPath]() { QApplication::clipboard()->setText(exprPath); });
    menu->addSeparator();
    QAction* watchAct = menu->addAction(tr("Add to Watch Expressions"));
    connect(watchAct, &QAction::triggered, this, [this, exprPath]() { promoteVariableToWatch(exprPath); });
    if (!isContainerOrStatus && resolvedMemAddr != 0ULL) {
        QAction* jumpMemAct = menu->addAction(tr("Jump in MemView"));
        jumpMemAct->setObjectName(QStringLiteral("varJumpMemViewAction"));
        connect(jumpMemAct, &QAction::triggered, this, [this, resolvedMemAddr]() {
            emit openMemoryAtAddressRequested(resolvedMemAddr);
        });
    }
    menu->addSeparator();

    // Depth-1 Visualize & Inspect submenu (3-4 items).
    QMenu* vizSub = menu->addMenu(tr("Visualize && Inspect"));
    vizSub->setObjectName(QStringLiteral("variableVisualizeInspectMenu"));
    QAction* plotAct = vizSub->addAction(tr("Plot 1D/2D Array..."));
    connect(plotAct, &QAction::triggered, this, [this, exprPath, varTyp]() { emit plotArrayRequested(exprPath, varTyp); });
    QAction* graphAct = vizSub->addAction(tr("Graph Pointer / Struct..."));
    connect(graphAct, &QAction::triggered, this, [this, exprPath, varName, varVal, varTyp]() {
        emit visualizeInPointerGraphRequested(exprPath, varName, varVal, varTyp);
    });
    if (!structTypeName.isEmpty()) {
        QAction* layoutAct = vizSub->addAction(tr("Inspect Struct Layout..."));
        layoutAct->setObjectName(QStringLiteral("varInspectStructLayoutAction"));
        connect(layoutAct, &QAction::triggered, this, [this, structTypeName]() {
            emit inspectStructLayoutRequested(structTypeName);
        });
    }
    QAction* calcAct = vizSub->addAction(tr("Open Value in Programmer's Calculator"));
    connect(calcAct, &QAction::triggered, this, [this, varVal, exprPath]() {
        emit sendToCalculatorRequested(varVal.isEmpty() ? exprPath : varVal);
    });

    // Depth-1 Hardware Watchpoint submenu (3 items).
    QMenu* wpSub = menu->addMenu(tr("Hardware Watchpoint"));
    wpSub->setObjectName(QStringLiteral("variableHardwareWatchpointMenu"));
    for (const auto& [label, mode] : {std::pair{QStringLiteral("Watch Memory Write (Hardware Watchpoint)"), ::WatchpointAccessMode::Write},
                                      std::pair{QStringLiteral("Watch Memory Read (Hardware Watchpoint)"), ::WatchpointAccessMode::Read},
                                      std::pair{QStringLiteral("Watch Memory Read/Write (Hardware Watchpoint)"), ::WatchpointAccessMode::ReadWrite}}) {
        QAction* wpAct = wpSub->addAction(label);
        connect(wpAct, &QAction::triggered, this, [this, exprPath, mode]() {
            if (m_coordinator) m_coordinator->setDataWatchpoint(exprPath, mode, -1);
            emit dataWatchpointRequested(exprPath, static_cast<int>(mode));
        });
    }

    // Conditional Track Across Ranks / Threads submenu (promoted to top level if only 1 applies).
    const bool hasTrackOmp = (!isContainerOrStatus && !exprPath.isEmpty());
    const bool hasTrackSynth = (isSynth && !isContainerOrStatus);
    const int trackCount = (hasTrackOmp ? 1 : 0) + (hasTrackSynth ? 2 : 0);
    if (trackCount >= 1) {
        QMenu* trackHost = menu;
        if (trackCount >= 2) {
            trackHost = menu->addMenu(tr("Track Across Ranks / Threads"));
            trackHost->setObjectName(QStringLiteral("variableTrackMenu"));
        }
        if (hasTrackOmp) {
            QAction* trackOmpAct = trackHost->addAction(tr("Track Across OpenMP Team Threads"));
            trackOmpAct->setObjectName(QStringLiteral("varTrackOmpTeamThreadsAction"));
            connect(trackOmpAct, &QAction::triggered, this, [this, exprPath]() {
                emit trackAcrossOmpTeamThreadsRequested(exprPath);
            });
        }
        if (hasTrackSynth) {
            QAction* trackDiffAct = trackHost->addAction(tr("Track Across Ranks in Differential Grid"));
            trackDiffAct->setObjectName(QStringLiteral("varTrackDifferentialGridAction"));
            connect(trackDiffAct, &QAction::triggered, this, [this, exprPath]() {
                (void)promoteVariableToWatch(exprPath);
            });
            QAction* typedWatchAct = trackHost->addAction(tr("Add Typed Watch..."));
            typedWatchAct->setObjectName(QStringLiteral("varAddTypedWatchAction"));
            connect(typedWatchAct, &QAction::triggered, this, [this, exprPath, varName]() {
                bool ok = false;
                const QString chosen = QInputDialog::getText(
                    this, tr("Add Typed Watch"),
                    tr("Watch expression for '%1':").arg(varName),
                    QLineEdit::Normal, exprPath, &ok).trimmed();
                if (ok && !chosen.isEmpty()) {
                    (void)promoteVariableToWatch(chosen);
                }
            });
        }
    }

    if (m_pluginBridge != nullptr) {
        const auto varMatches = varTyp.isEmpty() ? QVector<gridlock::core::plugins::RegisteredVariableAction>{}
                                                 : m_pluginBridge->matchingVariableActions(varTyp.left(2048));
        const QString ctxTarget = (varTyp.isEmpty() ? varName : varTyp).left(2048);
        const auto ctxMatches = m_pluginBridge->matchingContextActions(GRIDLOCK_SURFACE_VARIABLES, ctxTarget);
        const int totalPluginActions = static_cast<int>(varMatches.size() + ctxMatches.size());
        if (totalPluginActions > 0) {
            menu->addSeparator();
            QMenu* pluginHost = menu;
            if (totalPluginActions >= 2) {
                pluginHost = menu->addMenu(tr("Plugin Actions"));
                pluginHost->setObjectName(QStringLiteral("variablePluginActionsMenu"));
            }
            const QString hexTok = varVal.section(QLatin1Char(' '), 0, 0);
            bool addrOk = false;
            const uint64_t parsedAddr = hexTok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
                                            ? hexTok.mid(2).toULongLong(&addrOk, 16) : 0u;
            for (const auto& m : varMatches) {
                const QString actId = m.actionId;
                QAction* pAct = pluginHost->addAction(m.menuLabel);
                pAct->setObjectName(QStringLiteral("pluginVarAct_") + actId);
                connect(pAct, &QAction::triggered, this,
                        [this, actId, varName, exprPath, varTyp, varVal, parsedAddr]() {
                            if (!m_pluginBridge) return;
                            int activeFrame = 0;
                            if (QWidget* topWin = window()) {
                                if (const auto* csDock = topWin->findChild<gridlock::ui::CallStackDockWidget*>()) {
                                    activeFrame = (std::max)(0, csDock->activeFrameLevel());
                                }
                            }
                            const QByteArray aUtf8 = actId.toUtf8(), nUtf8 = varName.toUtf8();
                            const QByteArray eUtf8 = exprPath.toUtf8(), tUtf8 = varTyp.toUtf8(), vUtf8 = varVal.toUtf8();
                            GridLockVariableContext ctx = {};
                            ctx.struct_size = static_cast<uint32_t>(sizeof(GridLockVariableContext));
                            ctx.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
                            ctx.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
                            ctx.rank = m_currentRankId;
                            ctx.frame_level = static_cast<int32_t>(activeFrame);
                            ctx.address = parsedAddr;
                            ctx.action_id_utf8 = aUtf8.constData();
                            ctx.name_utf8 = nUtf8.constData();
                            ctx.expression_utf8 = eUtf8.constData();
                            ctx.type_utf8 = tUtf8.constData();
                            ctx.value_utf8 = vUtf8.constData();
                            (void)m_pluginBridge->invokeVariableAction(actId, ctx);
                        });
            }
            for (const auto& cAct : ctxMatches) {
                const QString actId = cAct.actionId;
                QAction* pAct = pluginHost->addAction(cAct.menuLabel);
                pAct->setObjectName(QStringLiteral("pluginCtxAct_") + actId);
                connect(pAct, &QAction::triggered, this,
                        [this, actId, exprPath, varTyp, varVal, parsedAddr]() {
                            if (!m_pluginBridge) return;
                            int activeFrame = 0;
                            if (QWidget* topWin = window()) {
                                if (const auto* csDock = topWin->findChild<gridlock::ui::CallStackDockWidget*>()) {
                                    activeFrame = (std::max)(0, csDock->activeFrameLevel());
                                }
                            }
                            const QByteArray symUtf8 = exprPath.toUtf8(), tUtf8 = varTyp.toUtf8(), selUtf8 = varVal.toUtf8();
                            GridLockSurfaceContext ctx = {};
                            ctx.struct_size = static_cast<uint32_t>(sizeof(GridLockSurfaceContext));
                            ctx.abi_major = GRIDLOCK_PLUGIN_ABI_MAJOR;
                            ctx.abi_minor = GRIDLOCK_PLUGIN_ABI_MINOR;
                            ctx.surface = GRIDLOCK_SURFACE_VARIABLES;
                            ctx.rank = m_currentRankId;
                            ctx.frame_level = static_cast<int32_t>(activeFrame);
                            ctx.line = -1;
                            ctx.column = -1;
                            ctx.bp_id = -1;
                            ctx.address = parsedAddr;
                            ctx.symbol_utf8 = symUtf8.isEmpty() ? nullptr : symUtf8.constData();
                            ctx.type_utf8 = tUtf8.isEmpty() ? nullptr : tUtf8.constData();
                            ctx.selected_text_utf8 = selUtf8.isEmpty() ? nullptr : selUtf8.constData();
                            (void)m_pluginBridge->invokeContextAction(actId, ctx);
                        });
            }
        }
    }
    return menu;
}

QDialog* VariablesDockWidget::inspectFullValue(const QString& title, const QString& fullText) {
    m_lastInspectedFullValue = fullText;
    auto* dlg = findChild<QDialog*>(QStringLiteral("fullValueInspectorDialog"));
    if (!dlg) {
        dlg = new QDialog(this); dlg->setObjectName(QStringLiteral("fullValueInspectorDialog")); dlg->resize(520, 260);
        auto* v = new QVBoxLayout(dlg); v->setContentsMargins(10, 10, 10, 10); v->setSpacing(8);
        auto* te = new QPlainTextEdit(dlg); te->setObjectName(QStringLiteral("fullValueInspectorTextEdit"));
        te->setReadOnly(true); te->setWordWrapMode(QTextOption::WrapAnywhere);
        te->setFont(gridlock::core::ThemeManager::codeFont());
        v->addWidget(te, 1);
        auto* hb = new QHBoxLayout(); hb->addStretch(1);
        auto* copyBtn = new QPushButton(tr("Copy to Clipboard"), dlg); copyBtn->setObjectName(QStringLiteral("fullValueInspectorCopyBtn"));
        auto* closeBtn = new QPushButton(tr("Close"), dlg); closeBtn->setObjectName(QStringLiteral("fullValueInspectorCloseBtn"));
        connect(copyBtn, &QPushButton::clicked, dlg, [te]() { QApplication::clipboard()->setText(te->toPlainText()); });
        connect(closeBtn, &QPushButton::clicked, dlg, &QDialog::close);
        hb->addWidget(copyBtn); hb->addWidget(closeBtn); v->addLayout(hb);
    }
    dlg->setWindowTitle(tr("Inspect Full Value - %1").arg(title));
    if (auto* te = dlg->findChild<QPlainTextEdit*>(QStringLiteral("fullValueInspectorTextEdit"))) te->setPlainText(fullText);
    dlg->show();
    return dlg;
}

bool VariablesDockWidget::copySelectedVariableValue() const {
    if (!m_variablesTree || !m_model || !m_proxyModel) return false;
    const QModelIndex proxyIdx = m_variablesTree->currentIndex();
    if (!proxyIdx.isValid()) return false;
    const QModelIndex srcIdx = m_proxyModel->mapToSource(proxyIdx);
    QString val = m_model->data(srcIdx.siblingAtColumn(1), Qt::DisplayRole).toString().trimmed();
    if (val.isEmpty()) val = m_model->expressionPath(srcIdx.siblingAtColumn(0)).trimmed();
    if (val.isEmpty()) return false;
    QApplication::clipboard()->setText(val);
    return true;
}

void VariablesDockWidget::setFocusedRank(int rankId, int rankCount) {
    const int target = (std::max)(0, rankId);
    const int coordCount = m_coordinator ? m_coordinator->processCount() : 0;
    const int desiredCount = (std::max)((std::max)(coordCount, rankCount), target + 1);
    if (m_rankSelector) {
        QSignalBlocker sb(m_rankSelector);
        if (m_rankSelector->count() < desiredCount || m_rankSelector->findData(target) < 0) {
            m_rankSelector->clear();
            for (int i = 0; i < desiredCount; ++i) {
                m_rankSelector->addItem(i == 0 ? QStringLiteral("Rank 0 (Master)") : QStringLiteral("Rank %1").arg(i), i);
            }
        }
        m_rankSelector->setVisible(desiredCount > 1);
        if (auto* sl = findChild<QLabel*>(QStringLiteral("variablesScopeLabel"))) sl->setVisible(desiredCount > 1);
        const int idx = m_rankSelector->findData(target);
        if (idx >= 0) m_rankSelector->setCurrentIndex(idx);
    }
    const bool rankChanged = (m_currentRankId != target);
    m_currentRankId = target;
    if (rankChanged && m_model && m_coordinator) m_model->loadLocals(m_currentRankId);
}

bool VariablesDockWidget::applyLocalsForRank(int rankId, const QJsonArray& locals) {
    if (rankId != m_currentRankId || !m_model) return false;
    m_model->onLocalsUpdated(rankId, 0, locals);
    return true;
}

/**
 * @brief Rebuilds rank selector dropdown items to match active MPI cluster size.
 */
void VariablesDockWidget::onProcessCountChanged() {
    if (!m_coordinator) return;
    const int count = m_coordinator->processCount();
    const int target = (count > 0 && m_currentRankId >= 0 && m_currentRankId < count) ? m_currentRankId : 0;
    {
        QSignalBlocker sb(m_rankSelector);
        m_rankSelector->clear();
        const int itemCount = (std::max)(1, count);
        for (int i = 0; i < itemCount; ++i) {
            m_rankSelector->addItem(i == 0 ? QStringLiteral("Rank 0 (Master)") : QStringLiteral("Rank %1").arg(i), i);
        }
        m_rankSelector->setVisible(count > 1);
        if (auto* sl = findChild<QLabel*>(QStringLiteral("variablesScopeLabel"))) sl->setVisible(count > 1);
        const int idx = m_rankSelector->findData(target);
        m_rankSelector->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (count > 0) {
        m_currentRankId = target;
        if (m_model) m_model->loadLocals(target);
    }
}

/**
 * @brief Updates focused rank ID and requests frame locals from tree model.
 * @param index Selected index in combobox.
 */
void VariablesDockWidget::onRankSelected(int index) {
    if (index < 0 || !m_rankSelector) return;
    const int rankId = (std::max)(0, m_rankSelector->itemData(index).toInt());
    m_currentRankId = rankId;
    if (m_coordinator && m_model) m_model->loadLocals(rankId);
    emit rankSelectionChanged(rankId);
}

void VariablesDockWidget::clearForRunningRank(int rankId, const QString& statusLabel) {
    if (rankId != m_currentRankId || !m_model) return;
    m_hasAssemblyStopContext = false;
    m_localsResolvedForStop = false;
    m_lastResolvedLocalCount = 0;
    m_model->showRunningPlaceholder(rankId, statusLabel);
}

/**
 * @brief Handles state changes on MPI ranks to refresh variable trees upon suspension.
 * @param rankId Zero-based rank index.
 * @param state State snapshot.
 */
void VariablesDockWidget::onRankStateChanged(int rankId, const RankState& state) {
    if (!m_coordinator) return;
    // Re-sync process count if rank topology changed.
    if (m_rankSelector->count() != (std::max)(1, m_coordinator->processCount())) {
        onProcessCountChanged();
    }

    if (rankId == m_currentRankId) {
        if (state.isRunning()) {
            clearForRunningRank(rankId, tr("Rank %1 is running...").arg(rankId));
        } else if (state.isFinalizing()) {
            clearForRunningRank(rankId, tr("Rank %1 is finalizing (MPI_Finalize)...").arg(rankId));
        } else if (state.isExited()) {
            clearForRunningRank(rankId, tr("Rank %1 exited").arg(rankId));
        } else if (state.isStopped()) {
            if (rankExecutionStateFromString(m_lastRankStates.value(rankId)) != RankExecutionState::Stopped) {
                m_localsResolvedForStop = false;
                m_lastResolvedLocalCount = 0;
                m_model->loadLocals(rankId);
                if (m_hasAssemblyStopContext && m_assemblyCtx.rankId == rankId && m_assemblyCtx.isAssemblyFrame) {
                    refreshAssemblyInspectionGroup(true);
                }
            }
        }
    }
    m_lastRankStates[rankId] = state.stateString();
}

void VariablesDockWidget::setHybridContextBadge(const QString& badgeText) {
    m_hybridContextBadge = badgeText.trimmed();
    if (m_rankSelector) {
        m_rankSelector->setToolTip(m_hybridContextBadge.isEmpty()
                                       ? tr("Active rank/thread variable scope")
                                       : tr("Hybrid Context: %1").arg(m_hybridContextBadge));
    }
}

}  // namespace gridlock
