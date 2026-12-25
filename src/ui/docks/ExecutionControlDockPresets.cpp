/**
 * @file ExecutionControlDockPresets.cpp
 * @brief ExecutionControlDock Groups & Presets page (named group toggles and workspace TOML presets).
 */

#include "ExecutionControlDock.hpp"

#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

namespace gridlock::ui {
namespace {

QString sanitizePresetFilename(const QString& rawName) {
  QString safe = rawName.trimmed();
  for (QChar& ch : safe) {
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('_') && ch != QLatin1Char('-')) {
      ch = QLatin1Char('_');
    }
  }
  return safe.isEmpty() ? QStringLiteral("preset") : safe;
}

}  // namespace

QString ExecutionControlDock::resolvePresetsDirectory() const {
  if (!m_customPresetDir.trimmed().isEmpty()) return m_customPresetDir.trimmed();
  const QString ws = core::ConfigManager::instance().workspacePath().trimmed();
  if (ws.isEmpty()) return QString();
  return QDir(ws).filePath(QStringLiteral(".gridlock/event_presets"));
}

void ExecutionControlDock::loadPresetsFromDisk() {
  const QString dirPath = resolvePresetsDirectory();
  if (dirPath.isEmpty()) return;
  const QDir dir(dirPath);
  if (!dir.exists()) return;
  const QFileInfoList entries = dir.entryInfoList({QStringLiteral("*.toml")}, QDir::Files | QDir::Readable, QDir::Name);
  for (const QFileInfo& fi : entries) {
    QFile f(fi.absoluteFilePath());
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      m_presetsToml.insert(fi.completeBaseName(), QString::fromUtf8(f.readAll()));
    }
  }
}

void ExecutionControlDock::setPresetDirectoryForTesting(const QString& dirPath) {
  m_customPresetDir = dirPath;
  m_presetsToml.clear();
  loadPresetsFromDisk();
  if (m_uiBuilt) refreshGroupsAndPresetsPage();
}

void ExecutionControlDock::buildGroupsAndPresetsPage(QVBoxLayout* v) {
  if (!v) return;
  QWidget* host = v->parentWidget();

  m_groupsSummaryLabel = new QLabel(tr("Active groups: (none)"), host);
  m_groupsSummaryLabel->setObjectName(QStringLiteral("execGroupsSummaryLabel"));
  m_groupsSummaryLabel->setAccessibleName(tr("Active event-point groups summary"));
  v->addWidget(m_groupsSummaryLabel);

  auto* split = new QSplitter(Qt::Horizontal, host);
  split->setObjectName(QStringLiteral("execGroupsPresetsSplitter"));
  split->setChildrenCollapsible(false);

  auto* leftPane = new QWidget(split);
  auto* leftLay = new QVBoxLayout(leftPane);
  leftLay->setContentsMargins(0, 0, 4, 0);
  leftLay->setSpacing(4);
  auto* grpBtnRow = new QHBoxLayout();
  m_toggleGroupBtn = new QPushButton(tr("Toggle Group"), leftPane);
  m_toggleGroupBtn->setObjectName(QStringLiteral("execGroupToggleBtn"));
  m_toggleGroupBtn->setAccessibleName(tr("Toggle selected group enabled"));
  m_removeGroupBtn = new QPushButton(tr("Remove Group"), leftPane);
  m_removeGroupBtn->setObjectName(QStringLiteral("execGroupRemoveBtn"));
  m_removeGroupBtn->setAccessibleName(tr("Remove selected group"));
  grpBtnRow->addWidget(m_toggleGroupBtn);
  grpBtnRow->addWidget(m_removeGroupBtn);
  grpBtnRow->addStretch(1);
  leftLay->addLayout(grpBtnRow);

  m_groupsTable = new QTableWidget(0, 3, leftPane);
  m_groupsTable->setObjectName(QStringLiteral("execGroupsTable"));
  m_groupsTable->setAccessibleName(tr("Event point groups table"));
  m_groupsTable->setHorizontalHeaderLabels({tr("Group"), tr("State"), tr("Count")});
  m_groupsTable->verticalHeader()->setVisible(false);
  m_groupsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_groupsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_groupsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_groupsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  leftLay->addWidget(m_groupsTable, 1);

  auto* rightPane = new QWidget(split);
  auto* rightLay = new QVBoxLayout(rightPane);
  rightLay->setContentsMargins(4, 0, 0, 0);
  rightLay->setSpacing(4);
  auto* presetRow = new QHBoxLayout();
  m_presetNameEdit = new QLineEdit(rightPane);
  m_presetNameEdit->setObjectName(QStringLiteral("execPresetNameEdit"));
  m_presetNameEdit->setAccessibleName(tr("Preset name"));
  m_presetNameEdit->setPlaceholderText(tr("Preset name..."));
  m_savePresetBtn = new QPushButton(tr("Save"), rightPane);
  m_savePresetBtn->setObjectName(QStringLiteral("execPresetSaveBtn"));
  m_savePresetBtn->setAccessibleName(tr("Save preset from current event points"));
  m_applyPresetBtn = new QPushButton(tr("Apply"), rightPane);
  m_applyPresetBtn->setObjectName(QStringLiteral("execPresetApplyBtn"));
  m_applyPresetBtn->setAccessibleName(tr("Apply selected preset"));
  m_removePresetBtn = new QPushButton(tr("Remove"), rightPane);
  m_removePresetBtn->setObjectName(QStringLiteral("execPresetRemoveBtn"));
  m_removePresetBtn->setAccessibleName(tr("Remove selected preset"));
  presetRow->addWidget(m_presetNameEdit, 1);
  presetRow->addWidget(m_savePresetBtn);
  presetRow->addWidget(m_applyPresetBtn);
  presetRow->addWidget(m_removePresetBtn);
  rightLay->addLayout(presetRow);

  m_presetsTable = new QTableWidget(0, 2, rightPane);
  m_presetsTable->setObjectName(QStringLiteral("execPresetsTable"));
  m_presetsTable->setAccessibleName(tr("Execution control presets table"));
  m_presetsTable->setHorizontalHeaderLabels({tr("Preset"), tr("Items")});
  m_presetsTable->verticalHeader()->setVisible(false);
  m_presetsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_presetsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_presetsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_presetsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  rightLay->addWidget(m_presetsTable, 1);
  v->addWidget(split, 1);

  connect(m_toggleGroupBtn, &QPushButton::clicked, this, [this]() {
    if (!m_registry || !m_groupsTable) return;
    const int row = m_groupsTable->currentRow();
    const auto* it = row >= 0 ? m_groupsTable->item(row, 0) : nullptr;
    const QString grp = it ? it->data(Qt::UserRole).toString() : QString();
    if (grp.isEmpty()) return;
    bool anyEnabled = false;
    QVector<uint64_t> ids;
    for (const auto& ep : m_registry->allEventPoints()) {
      if (ep.groupName.trimmed() == grp) {
        ids.append(ep.id);
        if (ep.enabled) anyEnabled = true;
      }
    }
    for (uint64_t id : ids) {
      (void)m_registry->setEventPointEnabled(id, !anyEnabled);
      if (const auto sp = m_registry->eventPoint(id); sp && m_coordinator) {
        EventPointEditorDialog::syncSpecToCoordinator(*sp, m_coordinator);
      }
    }
    refreshFromRegistry();
  });

  connect(m_removeGroupBtn, &QPushButton::clicked, this, [this]() {
    if (!m_registry || !m_groupsTable) return;
    const int row = m_groupsTable->currentRow();
    const auto* it = row >= 0 ? m_groupsTable->item(row, 0) : nullptr;
    const QString grp = it ? it->data(Qt::UserRole).toString() : QString();
    if (grp.isEmpty()) return;
    QVector<uint64_t> ids;
    for (const auto& ep : m_registry->allEventPoints()) {
      if (ep.groupName.trimmed() == grp) ids.append(ep.id);
    }
    for (uint64_t id : ids) (void)m_registry->removeEventPoint(id);
    refreshFromRegistry();
  });

  connect(m_savePresetBtn, &QPushButton::clicked, this, [this]() {
    if (!m_registry || !m_presetNameEdit) return;
    QString name = m_presetNameEdit->text().trimmed();
    if (name.isEmpty()) name = QStringLiteral("preset_%1").arg(m_presetsToml.size() + 1);
    const QString toml = m_registry->exportToToml(name);
    m_presetsToml.insert(name, toml);
    if (const QString dir = resolvePresetsDirectory(); !dir.isEmpty()) {
      QDir().mkpath(dir);
      QSaveFile sf(QDir(dir).filePath(sanitizePresetFilename(name) + QStringLiteral(".toml")));
      if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
        sf.write(toml.toUtf8());
        (void)sf.commit();
      }
    }
    m_presetNameEdit->clear();
    refreshGroupsAndPresetsPage();
  });

  connect(m_applyPresetBtn, &QPushButton::clicked, this, [this]() {
    if (!m_registry || !m_presetsTable) return;
    const int row = m_presetsTable->currentRow();
    const auto* it = row >= 0 ? m_presetsTable->item(row, 0) : nullptr;
    const QString name = it ? it->data(Qt::UserRole).toString() : QString();
    if (name.isEmpty() || !m_presetsToml.contains(name)) return;
    QString err;
    if (m_registry->importFromToml(m_presetsToml.value(name), /*replaceExisting=*/true, &err)) {
      if (m_coordinator) {
        for (const auto& ep : m_registry->allEventPoints()) {
          if (ep.enabled) EventPointEditorDialog::syncSpecToCoordinator(ep, m_coordinator);
        }
      }
      refreshFromRegistry();
    }
  });

  connect(m_removePresetBtn, &QPushButton::clicked, this, [this]() {
    if (!m_presetsTable) return;
    const int row = m_presetsTable->currentRow();
    const auto* it = row >= 0 ? m_presetsTable->item(row, 0) : nullptr;
    const QString name = it ? it->data(Qt::UserRole).toString() : QString();
    if (name.isEmpty()) return;
    m_presetsToml.remove(name);
    if (const QString dir = resolvePresetsDirectory(); !dir.isEmpty()) {
      QFile::remove(QDir(dir).filePath(sanitizePresetFilename(name) + QStringLiteral(".toml")));
    }
    refreshGroupsAndPresetsPage();
  });

  loadPresetsFromDisk();
}

void ExecutionControlDock::refreshGroupsAndPresetsPage() {
  const auto pal = core::managers::ThemeManager::activePalette();

  if (m_registry && m_groupsTable) {
    struct GroupStat {
      int total = 0;
      int enabled = 0;
    };
    QHash<QString, GroupStat> stats;
    for (const auto& ep : m_registry->allEventPoints()) {
      const QString g = ep.groupName.trimmed();
      if (g.isEmpty()) continue;
      auto& st = stats[g];
      ++st.total;
      if (ep.enabled) ++st.enabled;
    }
    QStringList sortedGroups = stats.keys();
    sortedGroups.sort(Qt::CaseInsensitive);

    if (m_groupsSummaryLabel) {
      m_groupsSummaryLabel->setText(sortedGroups.isEmpty()
                                        ? tr("Active groups: (none)")
                                        : tr("Active groups (%1): %2")
                                              .arg(sortedGroups.size())
                                              .arg(sortedGroups.join(QStringLiteral(", "))));
    }
    m_groupsTable->clearContents();
    if (sortedGroups.isEmpty()) {
      m_groupsTable->setRowCount(1);
      auto* emptyItem = new QTableWidgetItem(tr("(No event-point groups)"));
      emptyItem->setForeground(QBrush(QColor(pal.mutedTextHex)));
      m_groupsTable->setItem(0, 0, emptyItem);
      m_groupsTable->setItem(0, 1, new QTableWidgetItem(QString()));
      m_groupsTable->setItem(0, 2, new QTableWidgetItem(QString()));
      if (m_toggleGroupBtn) m_toggleGroupBtn->setEnabled(false);
      if (m_removeGroupBtn) m_removeGroupBtn->setEnabled(false);
    } else {
      m_groupsTable->setRowCount(sortedGroups.size());
      for (int i = 0; i < sortedGroups.size(); ++i) {
        const QString& g = sortedGroups[i];
        const GroupStat st = stats.value(g);
        auto* nameIt = new QTableWidgetItem(g);
        nameIt->setData(Qt::UserRole, g);
        const QString stateStr = (st.enabled == st.total)
                                     ? tr("Enabled")
                                     : (st.enabled == 0 ? tr("Disabled") : tr("Partial (%1/%2)").arg(st.enabled).arg(st.total));
        m_groupsTable->setItem(i, 0, nameIt);
        m_groupsTable->setItem(i, 1, new QTableWidgetItem(stateStr));
        m_groupsTable->setItem(i, 2, new QTableWidgetItem(QString::number(st.total)));
      }
      if (m_groupsTable->currentRow() < 0) m_groupsTable->selectRow(0);
      if (m_toggleGroupBtn) m_toggleGroupBtn->setEnabled(true);
      if (m_removeGroupBtn) m_removeGroupBtn->setEnabled(true);
    }
  }

  if (m_presetsTable) {
    QStringList sortedPresets = m_presetsToml.keys();
    sortedPresets.sort(Qt::CaseInsensitive);
    m_presetsTable->clearContents();
    if (sortedPresets.isEmpty()) {
      m_presetsTable->setRowCount(1);
      auto* emptyItem = new QTableWidgetItem(tr("(No saved presets)"));
      emptyItem->setForeground(QBrush(QColor(pal.mutedTextHex)));
      m_presetsTable->setItem(0, 0, emptyItem);
      m_presetsTable->setItem(0, 1, new QTableWidgetItem(QString()));
      if (m_applyPresetBtn) m_applyPresetBtn->setEnabled(false);
      if (m_removePresetBtn) m_removePresetBtn->setEnabled(false);
    } else {
      m_presetsTable->setRowCount(sortedPresets.size());
      for (int i = 0; i < sortedPresets.size(); ++i) {
        const QString& name = sortedPresets[i];
        const QString& toml = m_presetsToml.value(name);
        const int epCount = static_cast<int>(toml.count(QStringLiteral("[[event_points]]")));
        auto* nameIt = new QTableWidgetItem(name);
        nameIt->setData(Qt::UserRole, name);
        m_presetsTable->setItem(i, 0, nameIt);
        m_presetsTable->setItem(i, 1, new QTableWidgetItem(QString::number(epCount)));
      }
      if (m_presetsTable->currentRow() < 0) m_presetsTable->selectRow(0);
      if (m_applyPresetBtn) m_applyPresetBtn->setEnabled(true);
      if (m_removePresetBtn) m_removePresetBtn->setEnabled(true);
    }
  }
}

}  // namespace gridlock::ui
