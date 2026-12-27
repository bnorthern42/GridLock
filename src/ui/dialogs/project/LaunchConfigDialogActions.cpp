/**
 * @file LaunchConfigDialogActions.cpp
 * @brief Template picker, configuration CRUD, form/provider sync, and persistence for `LaunchConfigDialog`.
 */

#include "LaunchConfigDialog.hpp"

#include "../../../core/execution/ExecutionTargetRegistry.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"
#include "BeforeLaunchStepsWidget.hpp"
#include "EnvVarsEditorWidget.hpp"
#include "ExecutionTargetSettingsWidget.hpp"
#include "MakeAutotoolsProviderSettingsWidget.hpp"
#include "NativeProviderSettingsWidget.hpp"
#include "ProjectDialogStyle.hpp"
#include "RunConfigParallelSections.hpp"
#include "ToolchainProviderSettingsWidget.hpp"
#include "WorkspaceTrustBannerWidget.hpp"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidgetAction>

namespace gridlock::ui {

namespace {

constexpr int kStackNative = 0;
constexpr int kStackToolchain = 1;
constexpr int kStackMakeAutotools = 2;
constexpr int kRoleConfigIndex = Qt::UserRole + 1;

}  // namespace

void LaunchConfigDialog::setupTemplatePickerMenu() {
  m_templateMenu = new QMenu(m_templateMenuBtn);
  m_templateMenu->setObjectName(QStringLiteral("launchConfigTemplateMenu"));

  auto* searchAct = new QWidgetAction(m_templateMenu);
  m_templateSearchEdit = new QLineEdit(m_templateMenu);
  m_templateSearchEdit->setObjectName(QStringLiteral("launchConfigTemplateSearchEdit"));
  m_templateSearchEdit->setAccessibleName(tr("Search configuration templates"));
  m_templateSearchEdit->setPlaceholderText(tr("Search templates..."));
  m_templateSearchEdit->setClearButtonEnabled(true);
  searchAct->setDefaultWidget(m_templateSearchEdit);
  m_templateMenu->addAction(searchAct);
  m_templateMenu->addSeparator();

  m_templateSearchEdit->installEventFilter(this);
  m_templateMenu->installEventFilter(this);

  connect(m_templateSearchEdit, &QLineEdit::textChanged, this,
          &LaunchConfigDialog::rebuildTemplateMenuActions);
  connect(m_templateMenu, &QMenu::aboutToShow, this, [this]() {
    m_templates = core::buildLaunchConfigTemplates(core::BuildSystemRegistry::instance());
    if (m_templateSearchEdit) m_templateSearchEdit->clear();
    rebuildTemplateMenuActions();
    if (m_templateSearchEdit) {
      QTimer::singleShot(0, m_templateSearchEdit,
                         [edit = QPointer<QLineEdit>(m_templateSearchEdit)]() {
                           if (edit) edit->setFocus(Qt::PopupFocusReason);
                         });
    }
  });

  rebuildTemplateMenuActions();
  m_templateMenuBtn->setMenu(m_templateMenu);
}

QAction* LaunchConfigDialog::firstEnabledTemplateAction() const {
  if (!m_templateMenu) return nullptr;
  const QList<QAction*> actions = m_templateMenu->actions();
  for (int i = 2; i < actions.size(); ++i) {
    QAction* act = actions.at(i);
    if (act && act->isVisible() && act->isEnabled() && !act->isSeparator() &&
        !act->data().toString().isEmpty()) {
      return act;
    }
  }
  return nullptr;
}

bool LaunchConfigDialog::eventFilter(QObject* watched, QEvent* event) {
  if (event && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (watched == m_templateSearchEdit) {
      if (ke->key() == Qt::Key_Down) {
        if (QAction* first = firstEnabledTemplateAction(); first && m_templateMenu) {
          m_templateMenu->setActiveAction(first);
          if (m_templateMenu->isVisible()) {
            m_templateMenu->setFocus(Qt::TabFocusReason);
          }
          return true;
        }
      } else if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
        QAction* target = nullptr;
        if (m_templateMenu) {
          QAction* act = m_templateMenu->activeAction();
          if (act && act->isVisible() && act->isEnabled() && !act->isSeparator() &&
              !act->data().toString().isEmpty()) {
            target = act;
          }
        }
        if (!target) target = firstEnabledTemplateAction();
        if (target) {
          if (m_templateMenu) m_templateMenu->close();
          target->trigger();
          return true;
        }
      } else if (ke->key() == Qt::Key_Escape) {
        if (m_templateMenu && m_templateMenu->isVisible()) {
          m_templateMenu->close();
        }
        return true;
      }
    } else if (watched == m_templateMenu &&
               (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
      QAction* act = m_templateMenu ? m_templateMenu->activeAction() : nullptr;
      if (act && act->isVisible() && act->isEnabled() && !act->isSeparator() &&
          !act->data().toString().isEmpty()) {
        m_templateMenu->close();
        act->trigger();
        return true;
      }
    }
  }
  return QDialog::eventFilter(watched, event);
}

void LaunchConfigDialog::updateNameValidationHint() {
  if (!m_nameEdit || !m_nameHintLabel) return;
  if (m_nameEdit->text().trimmed().isEmpty()) {
    updateInlineValidationHint(m_nameHintLabel,
                               tr("Required: configuration name cannot be empty."));
  } else {
    updateInlineValidationHint(m_nameHintLabel, QString());
  }
}

void LaunchConfigDialog::rebuildTemplateMenuActions(const QString& filterText) {
  if (!m_templateMenu) return;
  const QList<QAction*> existing = m_templateMenu->actions();
  // Keep index 0 (search widget) and index 1 (separator).
  for (int i = 2; i < existing.size(); ++i) {
    m_templateMenu->removeAction(existing.at(i));
    existing.at(i)->deleteLater();
  }

  const QString needle = filterText.trimmed();
  int shown = 0;
  for (const auto& tmpl : m_templates) {
    if (!needle.isEmpty() && !tmpl.displayName.contains(needle, Qt::CaseInsensitive) &&
        !tmpl.providerId.contains(needle, Qt::CaseInsensitive) &&
        !tmpl.groupName.contains(needle, Qt::CaseInsensitive)) {
      continue;
    }
    const QString label = tmpl.isPluginProvider
                              ? tr("%1 (Plugin)").arg(tmpl.displayName)
                              : tmpl.displayName;
    QAction* act = m_templateMenu->addAction(label);
    act->setObjectName(QStringLiteral("actionAddTemplate_") + tmpl.templateId);
    act->setData(tmpl.templateId);
    connect(act, &QAction::triggered, this, [this, tid = tmpl.templateId]() {
      addConfigurationFromTemplate(tid);
    });
    ++shown;
  }
  if (shown == 0) {
    QAction* emptyAct = m_templateMenu->addAction(tr("(No matching templates)"));
    emptyAct->setEnabled(false);
  }
}

void LaunchConfigDialog::populateProviderCombo() {
  if (!m_providerCombo) return;
  const QSignalBlocker blocker(m_providerCombo);
  m_providerCombo->clear();
  for (const auto& tmpl : m_templates) {
    const QString label = tmpl.isPluginProvider
                              ? tr("%1 (Plugin)").arg(tmpl.displayName)
                              : tmpl.displayName;
    if (m_providerCombo->findData(tmpl.providerId) < 0) {
      m_providerCombo->addItem(label, tmpl.providerId);
    }
  }
  // Ensure autotools is selectable if only make was added from the combined template.
  if (m_providerCombo->findData(QStringLiteral("autotools")) < 0) {
    m_providerCombo->addItem(tr("GNU Autotools"), QStringLiteral("autotools"));
  }
}

void LaunchConfigDialog::populateExecutionTargetCombo() {
  if (!m_execTargetCombo) return;
  const QSignalBlocker blocker(m_execTargetCombo);
  m_execTargetCombo->clear();
  for (const auto& prov : core::execution::ExecutionTargetRegistry::instance().providers()) {
    if (!prov) continue;
    m_execTargetCombo->addItem(prov->displayName(), prov->id().trimmed().toLower());
  }
}

void LaunchConfigDialog::syncActiveExecutionTargetPage(const QString& targetId) {
  if (!m_execTargetGroup || !m_execTargetStack) return;
  const QString tid = targetId.trimmed().isEmpty() ? QStringLiteral("local")
                                                   : targetId.trimmed().toLower();
  ExecutionTargetSettingsWidget* widget = m_execTargetWidgets.value(tid, nullptr);
  if (!widget || tid == QLatin1String("local")) {
    m_execTargetGroup->setVisible(false);
    return;
  }
  if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
    widget->loadFromConfig(m_configs.at(m_selectedIndex));
  }
  widget->setWorkspaceTrusted(isWorkspaceTrusted());
  m_execTargetStack->setCurrentWidget(widget);
  for (int i = 0; i < m_execTargetStack->count(); ++i) {
    if (QWidget* page = m_execTargetStack->widget(i)) {
      page->setSizePolicy(page == widget ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                          page == widget ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    }
  }
  m_execTargetGroup->setVisible(true);
  m_execTargetStack->setVisible(true);
  m_execTargetStack->updateGeometry();
}

void LaunchConfigDialog::syncContextualTabs(bool autoSwitchToParallel, bool autoSwitchToExecTarget) {
  if (!m_sectionTabs) return;
  bool showParallel = false;
  bool showExec = false;
  if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
    const auto& cfg = m_configs.at(m_selectedIndex);
    showParallel = (cfg.parallel.mode != core::ParallelRuntimeMode::None);
    const QString tid = cfg.executionTarget.targetId.trimmed().toLower();
    showExec = !tid.isEmpty() && tid != QLatin1String("local") && m_execTargetWidgets.contains(tid);
  }
  const int genIdx = m_sectionTabs->indexOf(m_tabGeneral);
  const int parIdx = m_sectionTabs->indexOf(m_tabParallel);
  const int execIdx = m_sectionTabs->indexOf(m_tabExecTarget);
  if (parIdx >= 0) m_sectionTabs->setTabVisible(parIdx, showParallel);
  if (execIdx >= 0) m_sectionTabs->setTabVisible(execIdx, showExec);

  if (autoSwitchToExecTarget && showExec && execIdx >= 0) {
    m_sectionTabs->setCurrentIndex(execIdx);
  } else if (autoSwitchToParallel && showParallel && parIdx >= 0) {
    m_sectionTabs->setCurrentIndex(parIdx);
  } else {
    const int cur = m_sectionTabs->currentIndex();
    if (cur < 0 || !m_sectionTabs->isTabVisible(cur)) {
      if (genIdx >= 0) m_sectionTabs->setCurrentIndex(genIdx);
    }
  }
}

void LaunchConfigDialog::syncHpcMpiRowVisibility(core::ParallelRuntimeMode mode) {
  const bool showHpcMpiRow = !core::LaunchConfigParallel::hasMpiSection(mode);
  if (m_hpcMpiRowLabel) m_hpcMpiRowLabel->setVisible(showHpcMpiRow);
  if (m_hpcMpiRowWidget) m_hpcMpiRowWidget->setVisible(showHpcMpiRow);
}

void LaunchConfigDialog::refreshParallelPreview() {
  if (!m_parallelSections || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  core::LaunchConfiguration snapshot = m_configs.at(m_selectedIndex);
  snapshot.targetBinary = m_targetCombo ? m_targetCombo->currentText().trimmed() : snapshot.targetBinary;
  snapshot.programArgs = m_argsEdit ? m_argsEdit->text().trimmed() : snapshot.programArgs;
  snapshot.environmentMap = m_envEditor ? m_envEditor->environmentMap() : snapshot.environmentMap;
  snapshot.mpiRanks = m_ranksSpin ? m_ranksSpin->value() : snapshot.mpiRanks;
  snapshot.mpiArgs = m_mpiArgsEdit ? m_mpiArgsEdit->text().trimmed() : snapshot.mpiArgs;
  m_parallelSections->applyToConfig(snapshot);
  m_parallelSections->updatePreview(snapshot);
}

void LaunchConfigDialog::syncTargetBeforeLaunchSteps() {
  if (m_loadingForm || !m_beforeLaunchWidget || m_selectedIndex < 0 ||
      m_selectedIndex >= m_configs.size()) {
    return;
  }
  auto& cfg = m_configs[m_selectedIndex];
  const QString tid = m_execTargetCombo ? m_execTargetCombo->currentData().toString().trimmed().toLower()
                                        : QStringLiteral("local");
  cfg.executionTarget.targetId = tid.isEmpty() ? QStringLiteral("local") : tid;
  if (auto* w = m_execTargetWidgets.value(cfg.executionTarget.targetId, nullptr)) {
    w->applyToConfig(cfg);
  }

  QVector<core::LaunchBeforeStep> steps = m_beforeLaunchWidget->steps();
  auto removeAutoKinds = [&](const QString& keepKind) {
    steps.erase(std::remove_if(steps.begin(), steps.end(),
                               [&](const core::LaunchBeforeStep& st) {
                                 const bool isTargetStep =
                                     (st.kind == QLatin1String("container_build") ||
                                      st.kind == QLatin1String("lxd_push") ||
                                      st.kind == QLatin1String("remote_deploy"));
                                 return isTargetStep && st.kind != keepKind;
                               }),
                steps.end());
  };
  auto ensureStep = [&](const QString& kind, const QString& label, const QString& arg) {
    for (auto& st : steps) {
      if (st.kind == kind) {
        st.label = label;
        st.argument = arg;
        st.enabled = true;
        return;
      }
    }
    steps.append(core::LaunchBeforeStep{kind, label, arg, true});
  };

  QString desiredKind;
  if (cfg.executionTarget.targetId == QLatin1String("container") &&
      cfg.executionTarget.container.sourceMode == QLatin1String("dockerfile")) {
    desiredKind = QStringLiteral("container_build");
    ensureStep(desiredKind, tr("Build Container Image"), cfg.executionTarget.container.dockerfilePath);
  } else if (cfg.executionTarget.targetId == QLatin1String("lxd_lxc") &&
             cfg.executionTarget.lxdLxc.mode != QLatin1String("lxc") &&
             cfg.executionTarget.lxdLxc.pushBinaryBeforeLaunch) {
    desiredKind = QStringLiteral("lxd_push");
    ensureStep(desiredKind, tr("Push Binary to LXD Instance"), cfg.executionTarget.lxdLxc.instanceName);
  } else if (cfg.executionTarget.targetId == QLatin1String("remote") &&
             (cfg.executionTarget.remote.deployMethod == QLatin1String("scp") ||
              cfg.executionTarget.remote.deployMethod == QLatin1String("rsync"))) {
    desiredKind = QStringLiteral("remote_deploy");
    ensureStep(desiredKind, tr("Deploy to Remote Host"), cfg.executionTarget.remote.deployMethod);
  }
  removeAutoKinds(desiredKind);
  m_beforeLaunchWidget->setSteps(steps);
  cfg.beforeLaunchSteps = steps;
}

bool LaunchConfigDialog::isWorkspaceTrusted() const {
  return m_trustBanner ? m_trustBanner->isWorkspaceTrusted() : false;
}

void LaunchConfigDialog::refreshProviderState() {
  if (m_toolchainSettings) m_toolchainSettings->refreshProjectState();
  if (m_makeAutotoolsSettings) m_makeAutotoolsSettings->refreshProjectState();
  syncTrustStateAcrossProviders();
}

void LaunchConfigDialog::syncTrustStateAcrossProviders() {
  const bool trusted = isWorkspaceTrusted();
  if (m_trustBanner) m_trustBanner->setWorkspaceTrusted(trusted);
  if (m_nativeSettings) m_nativeSettings->setWorkspaceTrusted(trusted);
  if (m_toolchainSettings) m_toolchainSettings->setWorkspaceTrusted(trusted);
  if (m_makeAutotoolsSettings) m_makeAutotoolsSettings->setWorkspaceTrusted(trusted);
  for (auto* tw : m_execTargetWidgets) {
    if (tw) tw->setWorkspaceTrusted(trusted);
  }
}

void LaunchConfigDialog::syncActiveProviderPage(const QString& providerId) {
  const QString pid = providerId.trimmed().toLower();
  int activePage = kStackNative;
  if (core::isToolchainProviderId(pid)) {
    activePage = kStackToolchain;
    m_providerStack->setCurrentIndex(kStackToolchain);
    if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
      m_toolchainSettings->loadFromConfig(m_configs.at(m_selectedIndex));
    } else {
      m_toolchainSettings->setActiveProvider(pid);
    }
    if (m_hpcToggle && (pid == QLatin1String("odin") || pid == QLatin1String("zig"))) {
      m_hpcToggle->setChecked(false);
    }
  } else if (core::isMakeAutotoolsProviderId(pid)) {
    activePage = kStackMakeAutotools;
    m_providerStack->setCurrentIndex(kStackMakeAutotools);
    if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
      m_makeAutotoolsSettings->loadFromConfig(m_configs.at(m_selectedIndex));
    }
  } else {
    activePage = kStackNative;
    m_providerStack->setCurrentIndex(kStackNative);
    if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
      m_nativeSettings->loadFromConfig(m_configs.at(m_selectedIndex));
    }
  }
  for (int i = 0; i < m_providerStack->count(); ++i) {
    if (QWidget* page = m_providerStack->widget(i)) {
      page->setSizePolicy(i == activePage ? QSizePolicy::Preferred : QSizePolicy::Ignored,
                          i == activePage ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    }
  }
  m_providerStack->updateGeometry();
}

QTreeWidgetItem* LaunchConfigDialog::treeItemForConfigIndex(int index) const {
  if (!m_configTree || index < 0) return nullptr;
  for (int g = 0; g < m_configTree->topLevelItemCount(); ++g) {
    QTreeWidgetItem* groupItem = m_configTree->topLevelItem(g);
    if (!groupItem) continue;
    for (int c = 0; c < groupItem->childCount(); ++c) {
      QTreeWidgetItem* child = groupItem->child(c);
      if (child && child->data(0, kRoleConfigIndex).toInt() == index) {
        return child;
      }
    }
  }
  return nullptr;
}

void LaunchConfigDialog::selectConfigIndexInTree(int index) {
  if (!m_configTree) return;
  const QSignalBlocker blocker(m_configTree);
  if (QTreeWidgetItem* item = treeItemForConfigIndex(index)) {
    if (QTreeWidgetItem* parent = item->parent()) {
      parent->setExpanded(true);
      m_groupCollapsedState.insert(parent->text(0), false);
    }
    m_configTree->setCurrentItem(item);
    m_configTree->scrollToItem(item);
  }
}

void LaunchConfigDialog::refreshListLabels() {
  if (!m_configTree) return;
  const QSignalBlocker blocker(m_configTree);
  m_configTree->clear();

  QHash<QString, QTreeWidgetItem*> groupMap;
  QFont headerFont = m_configTree->font();
  headerFont.setBold(true);

  for (int i = 0; i < m_configs.size(); ++i) {
    const auto& c = m_configs.at(i);
    const QString groupName = core::templateGroupForProviderId(c.providerId);
    QTreeWidgetItem* groupItem = groupMap.value(groupName, nullptr);
    if (!groupItem) {
      groupItem = new QTreeWidgetItem(m_configTree);
      groupItem->setText(0, groupName);
      groupItem->setFont(0, headerFont);
      groupItem->setData(0, kRoleConfigIndex, -1);
      groupItem->setFlags(Qt::ItemIsEnabled);
      groupItem->setExpanded(!m_groupCollapsedState.value(groupName, false));
      groupMap.insert(groupName, groupItem);
    }
    const QString badge = core::providerDisplayBadge(c.providerId);
    auto* leaf = new QTreeWidgetItem(groupItem);
    leaf->setText(0, QStringLiteral("[%1] %2").arg(badge, c.name));
    leaf->setToolTip(0, tr("%1 (%2)").arg(c.name, groupName));
    leaf->setData(0, kRoleConfigIndex, i);
    leaf->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
  }
  if (m_removeBtn) m_removeBtn->setEnabled(m_configs.size() > 1);
  applyConfigListFilter();
}

void LaunchConfigDialog::applyConfigListFilter() {
  if (!m_configFilterEdit || !m_configTree) return;
  const QString needle = m_configFilterEdit->text().trimmed();
  for (int g = 0; g < m_configTree->topLevelItemCount(); ++g) {
    QTreeWidgetItem* groupItem = m_configTree->topLevelItem(g);
    if (!groupItem) continue;
    const bool groupMatches = !needle.isEmpty() &&
                              groupItem->text(0).contains(needle, Qt::CaseInsensitive);
    int visibleChildren = 0;
    for (int c = 0; c < groupItem->childCount(); ++c) {
      QTreeWidgetItem* child = groupItem->child(c);
      if (!child) continue;
      const bool match = needle.isEmpty() || groupMatches ||
                         child->text(0).contains(needle, Qt::CaseInsensitive);
      child->setHidden(!match);
      if (match) ++visibleChildren;
    }
    groupItem->setHidden(visibleChildren == 0);
    if (!needle.isEmpty() && visibleChildren > 0) {
      groupItem->setExpanded(true);
    } else if (needle.isEmpty()) {
      QTreeWidgetItem* sel = treeItemForConfigIndex(m_selectedIndex);
      const bool hasSelectedChild = (sel && sel->parent() == groupItem);
      groupItem->setExpanded(hasSelectedChild || !m_groupCollapsedState.value(groupItem->text(0), false));
    }
  }
}

void LaunchConfigDialog::loadCurrentSelectionToForm() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  m_loadingForm = true;
  const auto& cfg = m_configs.at(m_selectedIndex);
  m_nameEdit->setText(cfg.name);
  updateNameValidationHint();

  const QString pid = cfg.providerId.trimmed().isEmpty() ? QStringLiteral("native")
                                                         : cfg.providerId.trimmed().toLower();
  int provIdx = m_providerCombo->findData(pid);
  if (provIdx < 0) {
    // Native subtypes (cmake/meson/ninja/bazel/xmake/spack/single_file_mpi) map to "native" in the top combo.
    if (pid == QLatin1String("cmake") || pid == QLatin1String("meson") ||
        pid == QLatin1String("ninja") || pid == QLatin1String("bazel") ||
        pid == QLatin1String("xmake") || pid == QLatin1String("spack") ||
        pid == QLatin1String("single_file_mpi")) {
      provIdx = m_providerCombo->findData(QStringLiteral("native"));
    } else {
      m_providerCombo->addItem(core::providerDisplayBadge(pid), pid);
      provIdx = m_providerCombo->count() - 1;
    }
  }
  if (provIdx >= 0) m_providerCombo->setCurrentIndex(provIdx);

  m_targetCombo->setCurrentText(cfg.targetBinary);
  m_argsEdit->setText(cfg.programArgs);
  m_workDirEdit->setText(cfg.workingDirectory);
  m_ranksSpin->setValue((std::max)(1, cfg.mpiRanks));
  m_mpiArgsEdit->setText(cfg.mpiArgs);
  if (m_pmpiSidecarCheck) m_pmpiSidecarCheck->setChecked(cfg.enablePmpiQueueSidecar);
  if (m_pthreadTraceCheck) m_pthreadTraceCheck->setChecked(cfg.enablePthreadTracing);
  if (m_replayModeCombo) {
    const int rIdx = m_replayModeCombo->findData(cfg.mpiReplayMode.trimmed().toLower());
    m_replayModeCombo->setCurrentIndex(rIdx >= 0 ? rIdx : 0);
  }
  m_envEditor->setEnvironmentMap(cfg.environmentMap);
  m_beforeLaunchWidget->setSteps(cfg.beforeLaunchSteps);
  if (m_parallelSections) {
    m_parallelSections->loadFromConfig(cfg);
  }
  syncHpcMpiRowVisibility(cfg.parallel.mode);
  if (m_execTargetCombo) {
    const QString tid = cfg.executionTarget.targetId.trimmed().isEmpty()
                            ? QStringLiteral("local")
                            : cfg.executionTarget.targetId.trimmed().toLower();
    const int etIdx = m_execTargetCombo->findData(tid);
    const QSignalBlocker eb(m_execTargetCombo);
    m_execTargetCombo->setCurrentIndex(etIdx >= 0 ? etIdx : 0);
    syncActiveExecutionTargetPage(tid);
  }
  syncActiveProviderPage(pid);
  syncContextualTabs(false, false);
  m_loadingForm = false;
}

void LaunchConfigDialog::commitFormToSelected() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  auto& cfg = m_configs[m_selectedIndex];
  const QString nm = m_nameEdit->text().trimmed();
  if (!nm.isEmpty()) cfg.name = nm;
  const QString comboPid = m_providerCombo->currentData().toString().trimmed().toLower();
  if (!comboPid.isEmpty()) cfg.providerId = comboPid;
  cfg.targetBinary = m_targetCombo->currentText().trimmed();
  cfg.programArgs = m_argsEdit->text().trimmed();
  cfg.workingDirectory = m_workDirEdit->text().trimmed();
  cfg.mpiRanks = m_ranksSpin->value();
  cfg.mpiArgs = m_mpiArgsEdit->text().trimmed();
  cfg.enablePmpiQueueSidecar = m_pmpiSidecarCheck ? m_pmpiSidecarCheck->isChecked() : false;
  cfg.enablePthreadTracing = m_pthreadTraceCheck ? m_pthreadTraceCheck->isChecked() : false;
  cfg.mpiReplayMode = m_replayModeCombo ? m_replayModeCombo->currentData().toString() : QStringLiteral("off");
  if (cfg.mpiReplayMode != QLatin1String("off")) {
    cfg.enablePmpiQueueSidecar = true;
  }
  cfg.environmentMap = m_envEditor->environmentMap();
  cfg.beforeLaunchSteps = m_beforeLaunchWidget->steps();
  if (m_parallelSections) {
    m_parallelSections->applyToConfig(cfg);
  }

  if (m_execTargetCombo) {
    const QString tid = m_execTargetCombo->currentData().toString().trimmed().toLower();
    cfg.executionTarget.targetId = tid.isEmpty() ? QStringLiteral("local") : tid;
    if (auto* tw = m_execTargetWidgets.value(cfg.executionTarget.targetId, nullptr)) {
      tw->applyToConfig(cfg);
    }
  }

  const int stackIdx = m_providerStack->currentIndex();
  if (stackIdx == kStackToolchain) {
    m_toolchainSettings->applyToConfig(cfg);
  } else if (stackIdx == kStackMakeAutotools) {
    m_makeAutotoolsSettings->applyToConfig(cfg);
  } else {
    m_nativeSettings->applyToConfig(cfg);
  }
}

QString LaunchConfigDialog::generateUniqueId(const QString& basePrefix) const {
  auto hasId = [this](const QString& candidate) {
    for (const auto& existing : m_configs) {
      if (existing.id == candidate) return true;
    }
    return false;
  };
  int seq = static_cast<int>(m_configs.size()) + 1;
  QString candidate = QStringLiteral("%1_%2").arg(basePrefix).arg(seq);
  while (hasId(candidate)) {
    ++seq;
    candidate = QStringLiteral("%1_%2").arg(basePrefix).arg(seq);
  }
  return candidate;
}

void LaunchConfigDialog::addNewConfiguration() {
  commitFormToSelected();
  gridlock::core::LaunchConfiguration cfg;
  const QString uniqueId = generateUniqueId(QStringLiteral("config"));
  cfg.id = uniqueId;
  cfg.name = tr("Configuration %1").arg(m_configs.size() + 1);
  cfg.providerId = QStringLiteral("native");
  cfg.workingDirectory = m_workspacePath;
  cfg.mpiRanks = 1;
  cfg.buildProfile = QStringLiteral("Debug");
  cfg.beforeLaunchSteps = core::LaunchConfigManager::defaultBeforeLaunchStepsForProvider(cfg.providerId);
  m_configs.append(std::move(cfg));
  m_selectedIndex = static_cast<int>(m_configs.size()) - 1;
  refreshListLabels();
  selectConfigIndexInTree(m_selectedIndex);
  loadCurrentSelectionToForm();
}

void LaunchConfigDialog::addConfigurationFromTemplate(const QString& templateId) {
  commitFormToSelected();
  const QString needle = templateId.trimmed().toLower();
  core::LaunchConfigTemplate chosen;
  bool found = false;
  for (const auto& t : m_templates) {
    if (t.templateId.toLower() == needle || t.providerId.toLower() == needle) {
      chosen = t;
      found = true;
      break;
    }
  }
  if (!found) {
    chosen.templateId = needle.isEmpty() ? QStringLiteral("native_cpp") : needle;
    chosen.providerId = needle.isEmpty() ? QStringLiteral("native") : needle;
    chosen.displayName = core::providerDisplayBadge(chosen.providerId);
    chosen.defaultConfigName = chosen.displayName;
    chosen.defaultBuildBeforeLaunch = (chosen.providerId != QLatin1String("attach_remote"));
  }

  const QString uniqueId = generateUniqueId(chosen.providerId);
  auto cfg = core::createConfigurationFromTemplate(chosen, m_workspacePath, uniqueId);
  const bool isParallel = (cfg.parallel.mode != core::ParallelRuntimeMode::None);
  m_configs.append(std::move(cfg));
  m_selectedIndex = static_cast<int>(m_configs.size()) - 1;
  refreshListLabels();
  selectConfigIndexInTree(m_selectedIndex);
  loadCurrentSelectionToForm();
  if (isParallel) {
    syncContextualTabs(true, false);
  }
}

void LaunchConfigDialog::selectOrCreateProviderConfig(const QString& providerId) {
  const QString target = providerId.trimmed().toLower();
  if (target.isEmpty()) return;
  for (int i = 0; i < m_configs.size(); ++i) {
    const QString cid = m_configs.at(i).providerId.trimmed().toLower();
    if (cid == target ||
        (core::isMakeAutotoolsProviderId(target) && core::isMakeAutotoolsProviderId(cid))) {
      commitFormToSelected();
      m_selectedIndex = i;
      selectConfigIndexInTree(i);
      loadCurrentSelectionToForm();
      return;
    }
  }
  addConfigurationFromTemplate(target);
}

void LaunchConfigDialog::duplicateSelectedConfiguration() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  commitFormToSelected();
  auto copy = m_configs.at(m_selectedIndex);
  copy.id = generateUniqueId(copy.id + QStringLiteral("_copy"));
  copy.name = tr("%1 (Copy)").arg(copy.name);
  m_configs.append(std::move(copy));
  m_selectedIndex = static_cast<int>(m_configs.size()) - 1;
  refreshListLabels();
  selectConfigIndexInTree(m_selectedIndex);
  loadCurrentSelectionToForm();
}

void LaunchConfigDialog::removeSelectedConfiguration() {
  if (m_configs.size() <= 1 || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  commitFormToSelected();
  const auto removedCfg = m_configs.at(m_selectedIndex);
  const int removedIdx = m_selectedIndex;
  m_lastDeletedConfig = std::make_pair(removedIdx, removedCfg);
  m_configs.removeAt(removedIdx);
  const int nextIdx = (std::min)(removedIdx, static_cast<int>(m_configs.size()) - 1);
  m_selectedIndex = nextIdx;
  refreshListLabels();
  selectConfigIndexInTree(m_selectedIndex);
  loadCurrentSelectionToForm();
  if (m_undoDeleteBtn) m_undoDeleteBtn->setVisible(true);
  showStatusMessage(tr("Removed '%1'.").arg(removedCfg.name), false);
}

void LaunchConfigDialog::undoRemoveConfiguration() {
  if (!m_lastDeletedConfig.has_value()) {
    clearPendingUndoDelete();
    return;
  }
  commitFormToSelected();
  const int insertAt = std::clamp(m_lastDeletedConfig->first, 0, static_cast<int>(m_configs.size()));
  const auto restoredCfg = m_lastDeletedConfig->second;
  m_configs.insert(insertAt, restoredCfg);
  clearPendingUndoDelete();
  m_selectedIndex = insertAt;
  refreshListLabels();
  selectConfigIndexInTree(m_selectedIndex);
  loadCurrentSelectionToForm();
  showStatusMessage(tr("Restored '%1'.").arg(restoredCfg.name), false);
}

void LaunchConfigDialog::clearPendingUndoDelete() {
  m_lastDeletedConfig.reset();
  if (m_undoDeleteBtn) m_undoDeleteBtn->setVisible(false);
}

QString LaunchConfigDialog::activeConfigId() const {
  if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
    return m_configs.at(m_selectedIndex).id;
  }
  return m_configs.isEmpty() ? QString() : m_configs.first().id;
}

void LaunchConfigDialog::showStatusMessage(const QString& text, bool isError) {
  if (!m_statusLabel) return;
  QString display = text.trimmed();
  if (isError && !display.isEmpty() &&
      !display.startsWith(QStringLiteral("Error:"), Qt::CaseInsensitive)) {
    display = tr("Error: %1").arg(display);
  }
  m_statusLabel->setText(display);
  m_statusLabel->setProperty("isError", isError);
  if (QStyle* st = m_statusLabel->style()) {
    st->unpolish(m_statusLabel);
    st->polish(m_statusLabel);
  }
  m_statusLabel->update();
}

void LaunchConfigDialog::persistAllChanges() {
  commitFormToSelected();
  clearPendingUndoDelete();
  const int stackIdx = m_providerStack ? m_providerStack->currentIndex() : -1;
  if (stackIdx == kStackToolchain && m_toolchainSettings) {
    m_toolchainSettings->saveWorkspaceSettings();
  } else if (stackIdx == kStackMakeAutotools && m_makeAutotoolsSettings) {
    m_makeAutotoolsSettings->saveWorkspaceSettings();
  }
  const QString chosenId = activeConfigId();
  gridlock::core::LaunchConfigManager::instance().saveForWorkspace(m_workspacePath, m_configs, chosenId);
}

void LaunchConfigDialog::triggerFooterAction(LaunchDialogAction action) {
  m_requestedAction = action;
  accept();
}

void LaunchConfigDialog::accept() {
  persistAllChanges();
  QDialog::accept();
}

}  // namespace gridlock::ui
