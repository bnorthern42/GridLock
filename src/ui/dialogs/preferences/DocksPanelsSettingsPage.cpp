/**
 * @file DocksPanelsSettingsPage.cpp
 * @brief Implementation of the PreferencesDialog Docks & Panels tab.
 */

#include "DocksPanelsSettingsPage.hpp"

#include "../../mainwindow/MainWindow.hpp"
#include "../../widgets/DocksAndPanelsGridWidget.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/utils/BufferRecoveryJournal.hpp"

#include <utility>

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

DocksPanelsSettingsPage::DocksPanelsSettingsPage(MainWindow* mainWindow,
                                                 QWidget* parent,
                                                 WindowStateCaptureCallback captureWindowState,
                                                 WindowStateRestoreCallback restoreWindowState)
    : QWidget(parent),
      m_mainWindow(mainWindow),
      m_captureWindowState(std::move(captureWindowState)),
      m_restoreWindowState(std::move(restoreWindowState)) {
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
          [this](int) {
            if (m_profileCombo) m_stagedActiveId = m_profileCombo->currentData().toString();
            m_profileExplicitlySelected = true;
            loadSelectedProfileToGrid();
          });
  connect(m_saveProfileBtn, &QPushButton::clicked, this, [this]() {
    if (!m_profileCombo) return;
    const QString id = m_profileCombo->currentData().toString();
    const QStringList docks = collectVisibleDockNames();
    const QString capturedState = captureWindowStateBase64();
    for (auto& p : m_stagedProfiles) {
      if (p.id == id) {
        p.visibleDocks = docks;
        if (!capturedState.isEmpty()) {
          p.windowStateBase64 = capturedState;
        }
        break;
      }
    }
    m_stagedOps.append({StagedProfileOp::Kind::SaveState, id, QString(), docks, capturedState});
    m_profilesDirty = true;
  });
  connect(m_newProfileBtn, &QPushButton::clicked, this, [this]() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("New Layout Profile"), tr("Profile name:"), QLineEdit::Normal, QString(), &ok);
    const QString trimmed = name.trimmed();
    if (!ok || trimmed.isEmpty()) return;
    for (const auto& existing : std::as_const(m_stagedProfiles)) {
      if (existing.name.compare(trimmed, Qt::CaseInsensitive) == 0) {
        QMessageBox::warning(this, tr("Duplicate Profile"),
                             tr("A layout profile with that name already exists."));
        return;
      }
    }
    const QString tempId = QStringLiteral("__staged_profile_%1").arg(m_nextTempProfileSeq++);
    const QStringList docks = collectVisibleDockNames();
    const QString capturedState = captureWindowStateBase64();
    core::LayoutProfile np;
    np.id = tempId;
    np.name = trimmed;
    np.windowStateBase64 = capturedState;
    np.visibleDocks = docks;
    np.isBuiltIn = false;
    m_stagedProfiles.append(np);
    m_stagedActiveId = tempId;
    m_stagedOps.append({StagedProfileOp::Kind::Add, tempId, trimmed, docks, capturedState});
    m_profilesDirty = true;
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
    const QString trimmed = newName.trimmed();
    if (!ok || trimmed.isEmpty()) return;
    for (const auto& existing : std::as_const(m_stagedProfiles)) {
      if (existing.id != id && existing.name.compare(trimmed, Qt::CaseInsensitive) == 0) {
        QMessageBox::warning(this, tr("Rename Failed"),
                             tr("Profile name cannot be empty or duplicate an existing profile."));
        return;
      }
    }
    for (auto& p : m_stagedProfiles) {
      if (p.id == id) {
        p.name = trimmed;
        break;
      }
    }
    m_stagedOps.append({StagedProfileOp::Kind::Rename, id, trimmed, {}, QString()});
    m_profilesDirty = true;
    refreshProfileList();
  });
  connect(m_deleteProfileBtn, &QPushButton::clicked, this, [this]() {
    if (!m_profileCombo) return;
    const QString id = m_profileCombo->currentData().toString();
    for (int i = 0; i < m_stagedProfiles.size(); ++i) {
      if (m_stagedProfiles.at(i).id == id) {
        if (m_stagedProfiles.at(i).isBuiltIn || m_stagedProfiles.size() <= 1) return;
        m_stagedProfiles.removeAt(i);
        m_stagedOps.append({StagedProfileOp::Kind::Delete, id, QString(), {}, QString()});
        m_profilesDirty = true;
        if (m_stagedActiveId == id) {
          m_stagedActiveId = m_stagedProfiles.isEmpty() ? QStringLiteral("source") : m_stagedProfiles.first().id;
        }
        refreshProfileList();
        loadSelectedProfileToGrid();
        return;
      }
    }
  });
  connect(m_resetProfilesBtn, &QPushButton::clicked, this, [this]() {
    const QString selectedId = m_profileCombo ? m_profileCombo->currentData().toString() : QString();
    const auto fresh = core::ConfigManager::instance().layoutProfiles();
    for (auto& p : m_stagedProfiles) {
      if (!p.isBuiltIn) continue;
      for (const auto& orig : fresh) {
        if (orig.id == p.id) {
          p.visibleDocks = orig.visibleDocks;
          p.windowStateBase64 = orig.windowStateBase64;
          break;
        }
      }
    }
    m_stagedOps.append({StagedProfileOp::Kind::ResetBuiltIns, QString(), QString(), {}, QString()});
    m_profilesDirty = true;
    m_stagedActiveId = selectedId;
    refreshProfileList();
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
                       tr("Git"), tr("Reference Manual")});
    m_gridWidget->syncStatesAndTheme();
    for (QToolButton* btn : m_gridWidget->panelButtons()) {
      if (btn) btn->setEnabled(false);
    }
  }
  root->addWidget(m_gridWidget, 0);
  root->addStretch(1);
  refreshProfilePreview();
}

void DocksPanelsSettingsPage::reloadStagedProfilesFromConfig() {
  auto& cfg = core::ConfigManager::instance();
  m_stagedProfiles = cfg.layoutProfiles();
  m_stagedActiveId = cfg.activeLayoutProfileId();
  if (m_mainWindow) {
    const QString livePerspId = m_mainWindow->workspacePerspective().toLower();
    const bool activeIsBuiltIn =
        (m_stagedActiveId == QLatin1String("source") ||
         m_stagedActiveId == QLatin1String("debug") ||
         m_stagedActiveId == QLatin1String("binary"));
    if (activeIsBuiltIn && !livePerspId.isEmpty()) {
      for (const auto& p : std::as_const(m_stagedProfiles)) {
        if (p.id == livePerspId) {
          m_stagedActiveId = livePerspId;
          break;
        }
      }
    }
  }
  m_stagedOps.clear();
  m_profilesDirty = false;
  m_profileExplicitlySelected = false;
}

void DocksPanelsSettingsPage::refreshProfileList() {
  if (!m_profileCombo) return;
  if (m_stagedProfiles.isEmpty() && !m_profilesDirty) {
    reloadStagedProfilesFromConfig();
  }
  const auto& profiles = m_stagedProfiles;
  const QString activeId = m_stagedActiveId;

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
  for (const auto& p : std::as_const(m_stagedProfiles)) {
    if (p.id == id) {
      if (m_deleteProfileBtn) {
        m_deleteProfileBtn->setEnabled(!p.isBuiltIn && m_stagedProfiles.size() > 1);
      }
      if (m_gridWidget) {
        m_gridWidget->applyCheckedPanelLabels(p.visibleDocks);
      }
      break;
    }
  }
}

void DocksPanelsSettingsPage::refreshProfilePreview() {
  if (m_applyingSettings) return;
  if (!m_profilesDirty && !m_profileExplicitlySelected) {
    reloadStagedProfilesFromConfig();
  }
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

void DocksPanelsSettingsPage::setWindowStateCaptureCallback(WindowStateCaptureCallback callback) {
  m_captureWindowState = std::move(callback);
}

void DocksPanelsSettingsPage::setWindowStateRestoreCallback(WindowStateRestoreCallback callback) {
  m_restoreWindowState = std::move(callback);
}

QString DocksPanelsSettingsPage::captureWindowStateBase64() const {
  if (m_captureWindowState) {
    return m_captureWindowState().trimmed();
  }
  if (m_mainWindow) {
    return QString::fromLatin1(m_mainWindow->saveState().toBase64());
  }
  return {};
}

bool DocksPanelsSettingsPage::restoreWindowStateBytes(const QByteArray& rawState) const {
  if (!core::utils::BufferRecoveryJournal::isPlausibleQtStateBlob(rawState)) {
    return false;
  }
  if (m_restoreWindowState) {
    return m_restoreWindowState(rawState);
  }
  if (m_mainWindow) {
    return m_mainWindow->restoreState(rawState);
  }
  return false;
}

void DocksPanelsSettingsPage::applySettings() {
  if (m_applyingSettings) return;
  struct ApplyGuard {
    bool& flag;
    ~ApplyGuard() { flag = false; }
  } guard{m_applyingSettings};
  m_applyingSettings = true;

  auto& cfg = core::ConfigManager::instance();
  QHash<QString, QString> tempToRealId;
  auto resolveId = [&tempToRealId](const QString& id) -> QString {
    return tempToRealId.value(id, id);
  };
  for (const auto& op : std::as_const(m_stagedOps)) {
    switch (op.kind) {
      case StagedProfileOp::Kind::SaveState: {
        QString effectiveState = op.windowStateBase64.trimmed();
        if (effectiveState.isEmpty()) {
          effectiveState = captureWindowStateBase64();
        }
        cfg.updateLayoutProfileState(resolveId(op.id), effectiveState, op.visibleDocks);
        break;
      }
      case StagedProfileOp::Kind::Add: {
        QString effectiveState = op.windowStateBase64.trimmed();
        if (effectiveState.isEmpty()) {
          effectiveState = captureWindowStateBase64();
        }
        const QString createdId = cfg.addLayoutProfile(op.name, effectiveState, op.visibleDocks);
        if (!createdId.isEmpty()) tempToRealId.insert(op.id, createdId);
        break;
      }
      case StagedProfileOp::Kind::Rename:
        cfg.renameLayoutProfile(resolveId(op.id), op.name);
        break;
      case StagedProfileOp::Kind::Delete:
        cfg.deleteLayoutProfile(resolveId(op.id));
        break;
      case StagedProfileOp::Kind::ResetBuiltIns:
        cfg.resetBuiltInLayoutProfiles();
        break;
    }
  }
  const bool applyFullProfile = m_profilesDirty || m_profileExplicitlySelected;
  QString appliedProfileId;
  if (applyFullProfile && m_profileCombo) {
    const QString id = resolveId(m_profileCombo->currentData().toString());
    if (!id.isEmpty()) {
      cfg.setActiveLayoutProfile(id);
      appliedProfileId = id;
    }
  }
  reloadStagedProfilesFromConfig();
  refreshProfileList();
  if (applyFullProfile && !appliedProfileId.isEmpty()) {
    for (const auto& p : std::as_const(m_stagedProfiles)) {
      if (p.id == appliedProfileId && !p.windowStateBase64.isEmpty()) {
        const QByteArray rawState = QByteArray::fromBase64(p.windowStateBase64.toLatin1());
        (void)restoreWindowStateBytes(rawState);
        break;
      }
    }
  }
  if (m_mainWindow) {
    m_mainWindow->syncViewMenuCheckStates();
    if (m_gridWidget) {
      m_gridWidget->applyToggleStatesToActions(!applyFullProfile);
    }
    m_mainWindow->persistWindowLayoutState();
  }
}

void DocksPanelsSettingsPage::revertChanges() {
  reloadStagedProfilesFromConfig();
  refreshProfileList();
  loadSelectedProfileToGrid();
}

void DocksPanelsSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  refreshProfilePreview();
}

}  // namespace gridlock::ui
