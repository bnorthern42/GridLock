/**
 * @file DocksPanelsSettingsPage.cpp
 * @brief Implementation of the PreferencesDialog Docks & Panels tab.
 */

#include "DocksPanelsSettingsPage.hpp"

#include "../../mainwindow/MainWindow.hpp"
#include "../../widgets/DocksAndPanelsGridWidget.hpp"
#include "../../../core/managers/ConfigManager.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QShowEvent>
#include <QToolButton>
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

  // Layout Profiles bar (Source, Debug, Binary, and user-defined custom profiles).
  auto* profileRow = new QHBoxLayout();
  profileRow->setSpacing(6);
  auto* profLabel = new QLabel(tr("Layout Profile:"), this);
  m_profileCombo = new QComboBox(this);
  m_profileCombo->setObjectName(QStringLiteral("layoutProfileCombo"));
  m_profileCombo->setMinimumWidth(140);
  m_saveProfileBtn = new QPushButton(tr("Save"), this);
  m_saveProfileBtn->setObjectName(QStringLiteral("saveLayoutProfileBtn"));
  m_saveProfileBtn->setToolTip(tr("Save current dock layout to the selected profile."));
  m_newProfileBtn = new QPushButton(tr("New..."), this);
  m_newProfileBtn->setObjectName(QStringLiteral("newLayoutProfileBtn"));
  m_newProfileBtn->setToolTip(tr("Create a new custom layout profile."));
  m_renameProfileBtn = new QPushButton(tr("Rename..."), this);
  m_renameProfileBtn->setObjectName(QStringLiteral("renameLayoutProfileBtn"));
  m_renameProfileBtn->setToolTip(tr("Rename the selected custom layout profile."));
  m_deleteProfileBtn = new QPushButton(tr("Delete"), this);
  m_deleteProfileBtn->setObjectName(QStringLiteral("deleteLayoutProfileBtn"));
  m_deleteProfileBtn->setToolTip(tr("Delete the selected custom layout profile."));
  m_resetProfilesBtn = new QPushButton(tr("Reset Defaults"), this);
  m_resetProfilesBtn->setObjectName(QStringLiteral("resetLayoutProfilesBtn"));
  m_resetProfilesBtn->setToolTip(tr("Reset built-in layout profiles to defaults."));
  profileRow->addWidget(profLabel);
  profileRow->addWidget(m_profileCombo);
  profileRow->addWidget(m_saveProfileBtn);
  profileRow->addWidget(m_newProfileBtn);
  profileRow->addWidget(m_renameProfileBtn);
  profileRow->addWidget(m_deleteProfileBtn);
  profileRow->addWidget(m_resetProfilesBtn);
  profileRow->addStretch(1);
  root->addLayout(profileRow);

  connect(m_profileCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { loadSelectedProfileToGrid(); });
  connect(m_saveProfileBtn, &QPushButton::clicked, this, [this]() {
    if (!m_profileCombo) return;
    const QString id = m_profileCombo->currentData().toString();
    core::ConfigManager::instance().updateLayoutProfileState(id, QString(), collectVisibleDockNames());
  });
  connect(m_newProfileBtn, &QPushButton::clicked, this, [this]() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("New Layout Profile"), tr("Profile name:"), QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    auto& cfg = core::ConfigManager::instance();
    const QString newId = cfg.addLayoutProfile(name, QString(), collectVisibleDockNames());
    if (newId.isEmpty()) {
      QMessageBox::warning(this, tr("Duplicate Profile"),
                           tr("A layout profile with that name already exists."));
      return;
    }
    cfg.setActiveLayoutProfile(newId);
    refreshProfileList();
    loadSelectedProfileToGrid();
  });
  connect(m_renameProfileBtn, &QPushButton::clicked, this, [this]() {
    if (!m_profileCombo) return;
    const QString id = m_profileCombo->currentData().toString();
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, tr("Rename Layout Profile"), tr("New profile name:"), QLineEdit::Normal,
        m_profileCombo->currentText(), &ok);
    if (!ok || newName.trimmed().isEmpty()) return;
    if (!core::ConfigManager::instance().renameLayoutProfile(id, newName)) {
      QMessageBox::warning(this, tr("Rename Failed"),
                           tr("Profile name cannot be empty or duplicate an existing profile."));
      return;
    }
    refreshProfileList();
  });
  connect(m_deleteProfileBtn, &QPushButton::clicked, this, [this]() {
    if (!m_profileCombo) return;
    const QString id = m_profileCombo->currentData().toString();
    if (core::ConfigManager::instance().deleteLayoutProfile(id)) {
      refreshProfileList();
      loadSelectedProfileToGrid();
    }
  });
  connect(m_resetProfilesBtn, &QPushButton::clicked, this, [this]() {
    const QString selectedId = m_profileCombo ? m_profileCombo->currentData().toString() : QString();
    core::ConfigManager::instance().resetBuiltInLayoutProfiles();
    refreshProfileList();
    if (m_profileCombo && !selectedId.isEmpty()) {
      const int idx = m_profileCombo->findData(selectedId);
      if (idx >= 0) {
        const QSignalBlocker blocker(m_profileCombo);
        m_profileCombo->setCurrentIndex(idx);
      }
    }
    loadSelectedProfileToGrid();
  });

  m_gridWidget = new DocksAndPanelsGridWidget(this);
  m_gridWidget->setPreviewMode(true);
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
  refreshProfilePreview();
}

void DocksPanelsSettingsPage::refreshProfileList() {
  if (!m_profileCombo) return;
  auto& cfg = core::ConfigManager::instance();
  const auto profiles = cfg.layoutProfiles();
  const QString activeId = cfg.activeLayoutProfileId();

  m_profileCombo->blockSignals(true);
  m_profileCombo->clear();
  int activeIdx = 0;
  bool activeIsBuiltIn = true;
  for (int i = 0; i < profiles.size(); ++i) {
    m_profileCombo->addItem(profiles.at(i).name, profiles.at(i).id);
    if (profiles.at(i).id == activeId) {
      activeIdx = i;
      activeIsBuiltIn = profiles.at(i).isBuiltIn;
    }
  }
  if (m_profileCombo->count() > 0) {
    m_profileCombo->setCurrentIndex(activeIdx);
  }
  m_profileCombo->blockSignals(false);
  if (m_deleteProfileBtn) {
    m_deleteProfileBtn->setEnabled(!activeIsBuiltIn && profiles.size() > 1);
  }
}

void DocksPanelsSettingsPage::loadSelectedProfileToGrid() {
  if (!m_profileCombo) return;
  const QString id = m_profileCombo->currentData().toString();
  if (id.isEmpty()) return;
  const auto profiles = core::ConfigManager::instance().layoutProfiles();
  for (const auto& p : profiles) {
    if (p.id == id) {
      if (m_deleteProfileBtn) {
        m_deleteProfileBtn->setEnabled(!p.isBuiltIn && profiles.size() > 1);
      }
      if (m_gridWidget) {
        m_gridWidget->applyCheckedPanelLabels(p.visibleDocks);
      }
      break;
    }
  }
}

void DocksPanelsSettingsPage::refreshProfilePreview() {
  refreshProfileList();
  loadSelectedProfileToGrid();
}

void DocksPanelsSettingsPage::reloadTheme() {
  if (m_gridWidget) {
    m_gridWidget->syncStatesAndTheme();
  }
}

QStringList DocksPanelsSettingsPage::collectVisibleDockNames() const {
  QStringList out;
  if (!m_gridWidget) return out;
  for (QToolButton* btn : m_gridWidget->panelButtons()) {
    if (btn && btn->isChecked()) {
      out.append(btn->text());
    }
  }
  return out;
}

void DocksPanelsSettingsPage::syncFromMainWindow() {
  if (m_mainWindow) {
    m_mainWindow->syncViewMenuCheckStates();
  }
  if (m_gridWidget) {
    m_gridWidget->syncFromActions();
  }
}

void DocksPanelsSettingsPage::applySettings() {
  auto& cfg = core::ConfigManager::instance();
  if (m_profileCombo) {
    const QString id = m_profileCombo->currentData().toString();
    if (!id.isEmpty()) {
      cfg.setActiveLayoutProfile(id);
    }
  }
  if (m_mainWindow) {
    m_mainWindow->syncViewMenuCheckStates();
    if (m_gridWidget) {
      m_gridWidget->applyToggleStatesToActions();
    }
    m_mainWindow->persistWindowLayoutState();
  }
}

void DocksPanelsSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  refreshProfilePreview();
}

}  // namespace gridlock::ui
