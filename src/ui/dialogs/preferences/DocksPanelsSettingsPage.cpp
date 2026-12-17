/**
 * @file DocksPanelsSettingsPage.cpp
 * @brief Implementation of the PreferencesDialog Docks & Panels tab.
 */

#include "DocksPanelsSettingsPage.hpp"

#include "../../mainwindow/MainWindow.hpp"
#include "../../widgets/DocksAndPanelsGridWidget.hpp"

#include <QLabel>
#include <QShowEvent>
#include <QVBoxLayout>

namespace gridlock::ui {

DocksPanelsSettingsPage::DocksPanelsSettingsPage(MainWindow* mainWindow, QWidget* parent)
    : QWidget(parent), m_mainWindow(mainWindow) {
  setObjectName(QStringLiteral("preferencesDocksPanelsPage"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 16, 20, 24);
  root->setSpacing(12);

  auto* heading = new QLabel(tr("<b>Docks &amp; Panels</b>"), this);
  heading->setObjectName(QStringLiteral("heading"));
  root->addWidget(heading);

  auto* sep = new QLabel(this);
  sep->setFixedHeight(1);
  sep->setObjectName(QStringLiteral("separator"));
  root->addWidget(sep);

  auto* desc = new QLabel(
      tr("Toggle which side docks, low-level views, and bottom workspace tabs are shown on screen. "
         "Active panels appear shaded and bold; hiding every panel in a bottom category also hides "
         "its icon on the bottom-left activity rail."),
      this);
  desc->setWordWrap(true);
  root->addWidget(desc);

  m_gridWidget = new DocksAndPanelsGridWidget(this);
  if (m_mainWindow) {
    m_mainWindow->populateDocksAndPanelsGrid(m_gridWidget);
  } else {
    auto addPlaceholderCol = [&](const QString& title, const QStringList& labels) {
      QVector<DocksAndPanelsGridWidget::PanelItemSpec> specs;
      specs.reserve(labels.size());
      for (const QString& lbl : labels) {
        specs.append(DocksAndPanelsGridWidget::PanelItemSpec{
            QStringLiteral("placeholder_") + lbl, lbl, QString(), lbl, nullptr});
      }
      m_gridWidget->addColumn(title, specs);
    };
    addPlaceholderCol(tr("Core & Side Docks"),
                      {tr("Project / Files"), tr("Variables"), tr("Watch"), tr("Call Stack"),
                       tr("Breakpoints"), tr("Symbols"), tr("Server Rack")});
    addPlaceholderCol(tr("Code, Memory & Low-Level"),
                      {tr("Disassembly / CFG"), tr("Registers & SIMD"), tr("Memory View"),
                       tr("GDB / LLDB Console"), tr("Evaluator"), tr("Differential Grid")});
    addPlaceholderCol(tr("Runtimes & Output"),
                      {tr("MPI Diagnostics"), tr("MPI Message Queue"), tr("Collective Alignment"),
                       tr("OpenMP Inspector"), tr("Caliper Report"), tr("Package Manager"), tr("Build Output"),
                       tr("Code Diagnostics"), tr("Program Output"), tr("Find in Files"), tr("Terminal"),
                       tr("Reference Manual")});
    m_gridWidget->syncStatesAndTheme();
    for (QToolButton* btn : m_gridWidget->panelButtons()) {
      if (btn) btn->setEnabled(false);
    }
  }
  root->addWidget(m_gridWidget, 0);
  root->addStretch(1);
}

void DocksPanelsSettingsPage::syncFromMainWindow() {
  if (m_mainWindow) {
    m_mainWindow->syncViewMenuCheckStates();
  }
  if (m_gridWidget) {
    m_gridWidget->syncStatesAndTheme();
  }
}

void DocksPanelsSettingsPage::applySettings() {
  if (m_mainWindow) {
    m_mainWindow->persistWindowLayoutState();
  }
}

void DocksPanelsSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  syncFromMainWindow();
}

}  // namespace gridlock::ui
