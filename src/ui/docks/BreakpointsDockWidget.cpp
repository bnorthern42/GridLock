/**
 * @file BreakpointsDockWidget.cpp
 * @brief Implementation of `BreakpointsDockWidget` for line and symbolic C++ function breakpoints.
 */

#include "BreakpointsDockWidget.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../widgets/EmptyStateItemView.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeySequence>
#include <QMenu>
#include <QPointer>
#include <QShortcut>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {
constexpr int kRoleIsSymbolic = Qt::UserRole + 1;
constexpr int kRoleSymbol = Qt::UserRole + 2;
constexpr int kRoleFile = Qt::UserRole + 3;
constexpr int kRoleLine = Qt::UserRole + 4;
}  // namespace

BreakpointsDockWidget::BreakpointsDockWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("BreakpointsDockWidget"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  auto* addRow = new QHBoxLayout();
  addRow->setContentsMargins(0, 0, 0, 0);
  addRow->setSpacing(4);

  m_symbolEdit = new QLineEdit(this);
  m_symbolEdit->setObjectName(QStringLiteral("functionBreakpointInput"));
  m_symbolEdit->setAccessibleName(tr("Function breakpoint symbol"));
  m_symbolEdit->setPlaceholderText(tr("Function symbol (e.g. mfem::GMRESSolver::Mult)"));
  addRow->addWidget(m_symbolEdit, 1);

  m_addBtn = new QPushButton(tr("+ Add"), this);
  m_addBtn->setObjectName(QStringLiteral("addFunctionBreakpointBtn"));
  m_addBtn->setToolTip(tr("Add a symbolic C++ function breakpoint (e.g. mfem::GMRESSolver::Mult)"));
  addRow->addWidget(m_addBtn);
  root->addLayout(addRow);

  m_tree = new EmptyStateItemView<QTreeWidget>(
      []() { return tr("No breakpoints set.\nClick the source gutter or add a function symbol above."); },
      this);
  m_tree->setObjectName(QStringLiteral("breakpointsListWidget"));
  m_tree->setAccessibleName(tr("Breakpoints list"));
  m_tree->setHeaderLabels({tr("Breakpoint"), tr("Scope")});
  m_tree->setRootIsDecorated(false);
  m_tree->setAlternatingRowColors(true);
  m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
  m_tree->header()->setStretchLastSection(false);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  root->addWidget(m_tree, 1);

  connect(m_addBtn, &QPushButton::clicked, this, &BreakpointsDockWidget::submitSymbolInput);
  connect(m_symbolEdit, &QLineEdit::returnPressed, this, &BreakpointsDockWidget::submitSymbolInput);
  connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &BreakpointsDockWidget::showContextMenu);
  connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int col) {
    if (m_rebuilding || !item || col != 0) return;
    const bool en = (item->checkState(0) == Qt::Checked);
    if (item->data(0, kRoleIsSymbolic).toBool()) {
      emit symbolicBreakpointToggled(item->data(0, kRoleSymbol).toString(), en);
    } else {
      emit lineBreakpointToggled(item->data(0, kRoleFile).toString(), item->data(0, kRoleLine).toInt(), en);
    }
  });
  connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
    if (!item || item->data(0, kRoleIsSymbolic).toBool()) return;
    const QString f = item->data(0, kRoleFile).toString();
    const int ln = item->data(0, kRoleLine).toInt();
    if (!f.isEmpty() && ln > 0) emit lineBreakpointNavigateRequested(f, ln);
  });
  auto* deleteShortcut = new QShortcut(QKeySequence::Delete, m_tree, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
  connect(deleteShortcut, &QShortcut::activated, this, [this]() {
    if (!m_tree) return;
    QTreeWidgetItem* item = m_tree->currentItem();
    if (!item) return;
    if (item->data(0, kRoleIsSymbolic).toBool()) {
      emit symbolicBreakpointRemoveRequested(item->data(0, kRoleSymbol).toString());
    } else {
      emit lineBreakpointRemoveRequested(item->data(0, kRoleFile).toString(), item->data(0, kRoleLine).toInt());
    }
  });

  reloadStyle();
}

void BreakpointsDockWidget::setSymbolicBreakpoints(const QList<core::BreakpointConfig>& symbolic) {
  m_symbolic = symbolic;
  rebuildTree();
}

void BreakpointsDockWidget::setLineBreakpoints(const QList<core::BreakpointConfig>& lineBreakpoints) {
  m_lineBps = lineBreakpoints;
  rebuildTree();
}

void BreakpointsDockWidget::submitSymbolInput() {
  if (!m_symbolEdit) return;
  const QString sym = m_symbolEdit->text().trimmed();
  if (sym.isEmpty()) return;
  m_symbolEdit->clear();
  emit symbolicBreakpointAddRequested(sym);
}

void BreakpointsDockWidget::promptAddFunctionBreakpoint() {
  bool ok = false;
  const QString sym = QInputDialog::getText(
      this, tr("Add Function Breakpoint"),
      tr("C++ function symbol or signature (e.g. mfem::GMRESSolver::Mult):"),
      QLineEdit::Normal, QString(), &ok).trimmed();
  if (ok && !sym.isEmpty()) {
    emit symbolicBreakpointAddRequested(sym);
  }
}

void BreakpointsDockWidget::promptAddLogpoint() {
  bool okTarget = false;
  const QString target = QInputDialog::getText(
      this, tr("Add Logpoint"),
      tr("Target file:line or C++ symbol (e.g. solver.cpp:42 or mfem::GMRESSolver::Mult):"),
      QLineEdit::Normal, QString(), &okTarget).trimmed();
  if (!okTarget || target.isEmpty()) return;
  bool okExpr = false;
  const QString tpl = QInputDialog::getText(
      this, tr("Add Logpoint"),
      tr("Log template with {expr} placeholders (e.g. iter={iter}, norm={norm}):"),
      QLineEdit::Normal, QString(), &okExpr).trimmed();
  if (!okExpr || tpl.isEmpty()) return;
  int line = 0;
  QString fileOrSym = target;
  const int colon = target.lastIndexOf(QLatin1Char(':'));
  if (colon > 0 && colon + 1 < target.size() && target.at(colon - 1) != QLatin1Char(':')) {
    bool isNum = false;
    const int parsed = target.mid(colon + 1).toInt(&isNum);
    if (isNum && parsed > 0) {
      fileOrSym = target.left(colon);
      line = parsed;
    }
  }
  emit logpointAddRequested(fileOrSym, line, tpl);
}

void BreakpointsDockWidget::rebuildTree() {
  if (!m_tree) return;
  m_rebuilding = true;
  m_tree->clear();

  for (const auto& bc : m_symbolic) {
    if (bc.symbol.trimmed().isEmpty()) continue;
    auto* item = new QTreeWidgetItem(m_tree);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(0, bc.enabled ? Qt::Checked : Qt::Unchecked);
    item->setText(0, QStringLiteral("[fn] %1").arg(bc.symbol));
    item->setToolTip(0, bc.symbol);
    item->setText(1, bc.rankFilter < 0 ? tr("All") : tr("Rank %1").arg(bc.rankFilter));
    item->setData(0, kRoleIsSymbolic, true);
    item->setData(0, kRoleSymbol, bc.symbol);
  }

  QList<gridlock::core::BreakpointConfig> sortedLineBps = m_lineBps;
  std::sort(sortedLineBps.begin(), sortedLineBps.end(),
            [](const gridlock::core::BreakpointConfig& a, const gridlock::core::BreakpointConfig& b) {
              const QString aNorm = QFileInfo(a.file).absoluteFilePath();
              const QString bNorm = QFileInfo(b.file).absoluteFilePath();
              if (aNorm != bNorm) return aNorm < bNorm;
              return a.line < b.line;
            });
  for (const auto& bc : sortedLineBps) {
    if (bc.file.trimmed().isEmpty() || bc.line <= 0) continue;
    auto* item = new QTreeWidgetItem(m_tree);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(0, bc.enabled ? Qt::Checked : Qt::Unchecked);
    const QString label = (bc.isLogpoint || !bc.logMessage.isEmpty())
                              ? QStringLiteral("[log] %1:%2 -> \"%3\"")
                                    .arg(QFileInfo(bc.file).fileName())
                                    .arg(bc.line)
                                    .arg(!bc.logTemplate.isEmpty() ? bc.logTemplate : bc.logMessage)
                              : QStringLiteral("%1:%2").arg(QFileInfo(bc.file).fileName()).arg(bc.line);
    item->setText(0, label);
    item->setToolTip(0, QStringLiteral("%1:%2").arg(bc.file).arg(bc.line));
    item->setText(1, bc.rankFilter < 0 ? tr("All") : tr("Rank %1").arg(bc.rankFilter));
    item->setData(0, kRoleIsSymbolic, false);
    item->setData(0, kRoleFile, bc.file);
    item->setData(0, kRoleLine, bc.line);
  }
  m_rebuilding = false;
}

void BreakpointsDockWidget::showContextMenu(const QPoint& pos) {
  if (!m_tree) return;
  QTreeWidgetItem* item = m_tree->itemAt(pos);
  QPointer<QMenu> menu(new QMenu(this));
  menu->addAction(tr("Add Function Breakpoint..."), this, &BreakpointsDockWidget::promptAddFunctionBreakpoint);
  menu->addAction(tr("Add Logpoint..."), this, &BreakpointsDockWidget::promptAddLogpoint);
  if (item) {
    menu->addSeparator();
    const bool isSym = item->data(0, kRoleIsSymbolic).toBool();
    const bool en = (item->checkState(0) == Qt::Checked);
    const QString sym = item->data(0, kRoleSymbol).toString();
    const QString file = item->data(0, kRoleFile).toString();
    const int line = item->data(0, kRoleLine).toInt();
    menu->addAction(en ? tr("Disable Breakpoint") : tr("Enable Breakpoint"), this, [this, isSym, en, sym, file, line]() {
      if (isSym) emit symbolicBreakpointToggled(sym, !en);
      else emit lineBreakpointToggled(file, line, !en);
    });
    menu->addAction(tr("Remove Breakpoint"), this, [this, isSym, sym, file, line]() {
      if (isSym) emit symbolicBreakpointRemoveRequested(sym);
      else emit lineBreakpointRemoveRequested(file, line);
    });
  }
  menu->exec(m_tree->viewport()->mapToGlobal(pos));
  if (menu) menu->deleteLater();
}

void BreakpointsDockWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  setStyleSheet(QStringLiteral(
      "QWidget#BreakpointsDockWidget { background-color: %1; color: %2; }"
      "QLineEdit#functionBreakpointInput { background-color: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 3px 6px; }"
      "QPushButton#addFunctionBreakpointBtn { background-color: %5; color: %6; border: 1px solid %5; border-radius: 3px; padding: 3px 8px; }"
      "QPushButton#addFunctionBreakpointBtn:hover { background-color: %7; color: %2; border-color: %5; }"
      "QPushButton#addFunctionBreakpointBtn:disabled { background-color: %11; color: %12; border-color: %4; }"
      "QTreeWidget#breakpointsListWidget { background-color: %1; alternate-background-color: %8; color: %2; border: 1px solid %4; }"
      "QTreeWidget#breakpointsListWidget::item:hover { background-color: %7; }"
      "QTreeWidget#breakpointsListWidget::item:selected { background-color: %9; color: %10; }"
      "QTreeWidget#breakpointsListWidget QHeaderView::section { background-color: %13; color: %2; border: none; border-right: 1px solid %4; border-bottom: 1px solid %4; padding: 3px 6px; font-weight: 600; }")
                    .arg(pal.canvasHex, pal.textHex, pal.inputHex, pal.borderHex, pal.accentHex,
                         pal.accentTextHex, pal.hoverHex, pal.altRowHex, pal.selectionBgHex,
                         pal.selectionTextHex, pal.disabledBgHex, pal.disabledTextHex, pal.headerHex));
}

}  // namespace gridlock::ui
