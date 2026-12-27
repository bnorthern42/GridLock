/**
 * @file PolyglotBuildDialog.cpp
 * @brief Interactive Rust/Cargo, Odin, and Zig project build dialog UI construction.
 */

#include "PolyglotBuildDialog.hpp"

#include "../../../core/project/ToolchainBuildRunner.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace gridlock::ui {

PolyglotBuildDialog::PolyglotBuildDialog(const QString& workspaceRoot,
                                         const QString& targetPath,
                                         QWidget* parent)
    : QDialog(parent),
      m_workspaceRoot(workspaceRoot.trimmed()),
      m_targetPath(targetPath.trimmed()) {
  setObjectName(QStringLiteral("PolyglotBuildDialog"));
  setWindowTitle(tr("Rust, Odin & Zig Project Build"));
  resize(820, 560);
  setupUi();
  loadWorkspaceSettingsToUi();
  refreshProjectState();
}

bool PolyglotBuildDialog::isWorkspaceTrusted() const {
  const QString root = !m_workspaceRoot.isEmpty() ? m_workspaceRoot : m_detection.projectRoot;
  return core::ToolchainBuildRunner::checkWorkspaceTrust(root);
}

void PolyglotBuildDialog::setupUi() {
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(10, 8, 10, 8);
  rootLayout->setSpacing(6);

  // Header row: mode badge, root path, subproject selector, build-system override.
  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);
  m_modeBadge = new QLabel(tr("Mode: None"), this);
  m_modeBadge->setObjectName(QStringLiteral("polyglotModeBadge"));
  m_modeBadge->setAccessibleName(tr("Polyglot project build mode"));
  m_rootLabel = new QLabel(this);
  m_rootLabel->setObjectName(QStringLiteral("polyglotRootLabel"));
  m_rootLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_subprojectCombo = new QComboBox(this);
  m_subprojectCombo->setObjectName(QStringLiteral("polyglotSubprojectCombo"));
  m_subprojectCombo->setAccessibleName(tr("Polyglot subproject directory"));
  m_subprojectCombo->setVisible(false);
  m_overrideCombo = new QComboBox(this);
  m_overrideCombo->setObjectName(QStringLiteral("polyglotOverrideCombo"));
  m_overrideCombo->setAccessibleName(tr("Build system override"));
  m_overrideCombo->addItem(tr("Auto"), QStringLiteral("auto"));
  m_overrideCombo->addItem(tr("Cargo (Rust)"), QStringLiteral("cargo"));
  m_overrideCombo->addItem(tr("Rust (Standalone)"), QStringLiteral("rust_standalone"));
  m_overrideCombo->addItem(tr("Odin"), QStringLiteral("odin"));
  m_overrideCombo->addItem(tr("Zig (build.zig)"), QStringLiteral("zig"));
  m_overrideCombo->addItem(tr("Zig (Standalone)"), QStringLiteral("zig_standalone"));
  headerRow->addWidget(m_modeBadge);
  headerRow->addWidget(m_rootLabel, 1);
  headerRow->addWidget(m_subprojectCombo);
  headerRow->addWidget(new QLabel(tr("System:"), this));
  headerRow->addWidget(m_overrideCombo);
  rootLayout->addLayout(headerRow);

  // Trust warning banner (visible whenever workspace is untrusted).
  m_trustBanner = new QFrame(this);
  m_trustBanner->setObjectName(QStringLiteral("polyglotTrustBanner"));
  m_trustBanner->setFrameShape(QFrame::StyledPanel);
  auto* trustRow = new QHBoxLayout(m_trustBanner);
  trustRow->setContentsMargins(8, 5, 8, 5);
  m_trustLabel = new QLabel(
      tr("Workspace is untrusted. Static Cargo.toml, ols.json, and build.zig.zon manifests are readable, "
         "but running rustup, cargo, odin, or zig build subprocesses (including custom tool paths) "
         "requires trusting this workspace."),
      m_trustBanner);
  m_trustLabel->setWordWrap(true);
  m_trustBtn = new QPushButton(tr("Trust Workspace"), m_trustBanner);
  m_trustBtn->setObjectName(QStringLiteral("polyglotTrustBtn"));
  m_trustBtn->setAccessibleName(tr("Trust this workspace for Rust, Odin, and Zig builds"));
  connect(m_trustBtn, &QPushButton::clicked, this, &PolyglotBuildDialog::onTrustWorkspaceClicked);
  trustRow->addWidget(m_trustLabel, 1);
  trustRow->addWidget(m_trustBtn);
  rootLayout->addWidget(m_trustBanner);

  // Contextual per-ecosystem configuration stack.
  m_pages = new QStackedWidget(this);
  m_pages->setObjectName(QStringLiteral("polyglotPagesStack"));
  m_pages->addWidget(buildRustPage());
  m_pages->addWidget(buildOdinPage());
  m_pages->addWidget(buildZigPage());
  rootLayout->addWidget(m_pages, 1);

  // Footer row: status message + Save + Close.
  auto* footerRow = new QHBoxLayout();
  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("polyglotStatusLabel"));
  m_statusLabel->setWordWrap(true);
  auto* saveBtn = new QPushButton(tr("Save Settings"), this);
  saveBtn->setObjectName(QStringLiteral("polyglotSaveBtn"));
  saveBtn->setAccessibleName(tr("Save polyglot build settings to workspace"));
  auto* closeBtn = new QPushButton(tr("Close"), this);
  closeBtn->setObjectName(QStringLiteral("polyglotCloseBtn"));
  closeBtn->setAccessibleName(tr("Close polyglot build dialog"));
  footerRow->addWidget(m_statusLabel, 1);
  footerRow->addWidget(saveBtn);
  footerRow->addWidget(closeBtn);
  rootLayout->addLayout(footerRow);

  connect(m_subprojectCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          &PolyglotBuildDialog::onSubprojectChanged);
  connect(m_overrideCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          &PolyglotBuildDialog::onOverrideChanged);
  connect(saveBtn, &QPushButton::clicked, this, [this]() {
    saveSettingsFromUi();
    showStatusMessage(tr("Saved Rust/Odin/Zig workspace settings to .gridlock/settings.toml."));
  });
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
}

QWidget* PolyglotBuildDialog::buildRustPage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("polyglotRustPage"));
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(2, 4, 2, 2);
  lay->setSpacing(6);

  m_rustShadowWarnLabel = new QLabel(page);
  m_rustShadowWarnLabel->setObjectName(QStringLiteral("rustPathShadowWarning"));
  m_rustShadowWarnLabel->setWordWrap(true);
  m_rustShadowWarnLabel->setVisible(false);
  lay->addWidget(m_rustShadowWarnLabel);

  auto* form = new QFormLayout();
  form->setSpacing(6);

  auto* tcRow = new QHBoxLayout();
  m_rustToolchainCombo = new QComboBox(page);
  m_rustToolchainCombo->setObjectName(QStringLiteral("rustToolchainCombo"));
  m_rustToolchainCombo->setAccessibleName(tr("Rustup toolchain selector"));
  m_rustToolchainCombo->setEditable(true);
  m_rustToolchainCombo->addItem(tr("(Default)"), QString());
  m_rustRefreshBtn = new QPushButton(tr("Refresh Metadata & Toolchains"), page);
  m_rustRefreshBtn->setObjectName(QStringLiteral("rustRefreshMetadataBtn"));
  m_rustRefreshBtn->setAccessibleName(tr("Refresh Cargo metadata and rustup toolchains"));
  tcRow->addWidget(m_rustToolchainCombo, 1);
  tcRow->addWidget(m_rustRefreshBtn);
  form->addRow(tr("Toolchain:"), tcRow);

  auto* tgtRow = new QHBoxLayout();
  m_rustPackageCombo = new QComboBox(page);
  m_rustPackageCombo->setObjectName(QStringLiteral("rustPackageCombo"));
  m_rustPackageCombo->setAccessibleName(tr("Cargo package selector"));
  m_rustPackageCombo->setEditable(true);
  m_rustPackageCombo->addItem(QString());
  m_rustBinCombo = new QComboBox(page);
  m_rustBinCombo->setObjectName(QStringLiteral("rustBinCombo"));
  m_rustBinCombo->setAccessibleName(tr("Cargo binary target selector"));
  m_rustBinCombo->setEditable(true);
  m_rustBinCombo->addItem(QString());
  tgtRow->addWidget(new QLabel(tr("Package:"), page));
  tgtRow->addWidget(m_rustPackageCombo, 1);
  tgtRow->addWidget(new QLabel(tr("Bin:"), page));
  tgtRow->addWidget(m_rustBinCombo, 1);
  form->addRow(tr("Target:"), tgtRow);

  auto* profRow = new QHBoxLayout();
  m_rustProfileCombo = new QComboBox(page);
  m_rustProfileCombo->setObjectName(QStringLiteral("rustProfileCombo"));
  m_rustProfileCombo->setAccessibleName(tr("Cargo build profile"));
  m_rustProfileCombo->setEditable(true);
  m_rustProfileCombo->addItems({QStringLiteral("dev"), QStringLiteral("release")});
  m_rustFeaturesEdit = new QLineEdit(page);
  m_rustFeaturesEdit->setObjectName(QStringLiteral("rustFeaturesEdit"));
  m_rustFeaturesEdit->setAccessibleName(tr("Cargo features list"));
  m_rustFeaturesEdit->setPlaceholderText(tr("comma-separated features"));
  m_rustNoDefaultFeatCheck = new QCheckBox(tr("--no-default-features"), page);
  m_rustNoDefaultFeatCheck->setObjectName(QStringLiteral("rustNoDefaultFeaturesCheck"));
  m_rustNoDefaultFeatCheck->setAccessibleName(tr("Disable default Cargo features"));
  profRow->addWidget(m_rustProfileCombo);
  profRow->addWidget(new QLabel(tr("Features:"), page));
  profRow->addWidget(m_rustFeaturesEdit, 1);
  profRow->addWidget(m_rustNoDefaultFeatCheck);
  form->addRow(tr("Profile / Features:"), profRow);

  auto* extraRow = new QHBoxLayout();
  m_rustTargetEdit = new QLineEdit(page);
  m_rustTargetEdit->setObjectName(QStringLiteral("rustTargetTripleEdit"));
  m_rustTargetEdit->setAccessibleName(tr("Cargo target triple"));
  m_rustTargetEdit->setPlaceholderText(tr("optional --target triple"));
  m_rustExtraArgsEdit = new QLineEdit(page);
  m_rustExtraArgsEdit->setObjectName(QStringLiteral("rustExtraArgsEdit"));
  m_rustExtraArgsEdit->setAccessibleName(tr("Extra Cargo build arguments"));
  m_rustExtraArgsEdit->setPlaceholderText(tr("extra cargo flags"));
  extraRow->addWidget(m_rustTargetEdit, 1);
  extraRow->addWidget(m_rustExtraArgsEdit, 1);
  form->addRow(tr("Target / Extra Args:"), extraRow);

  m_rustDebuggerEdit = new QLineEdit(page);
  m_rustDebuggerEdit->setObjectName(QStringLiteral("rustDebuggerPathEdit"));
  m_rustDebuggerEdit->setAccessibleName(tr("Optional rust-gdb or rust-lldb debugger path"));
  m_rustDebuggerEdit->setPlaceholderText(tr("optional rust-gdb or rust-lldb path (auto-detected if on PATH)"));
  form->addRow(tr("Rust Debugger Helper:"), m_rustDebuggerEdit);

  lay->addLayout(form);

  m_rustManifestSummary = new QLabel(page);
  m_rustManifestSummary->setObjectName(QStringLiteral("rustManifestSummaryLabel"));
  m_rustManifestSummary->setWordWrap(true);
  lay->addWidget(m_rustManifestSummary);

  auto* actRow = new QHBoxLayout();
  m_rustCheckBtn = new QPushButton(tr("Check"), page);
  m_rustCheckBtn->setObjectName(QStringLiteral("rustCheckBtn"));
  m_rustCheckBtn->setAccessibleName(tr("Run cargo check"));
  m_rustBuildBtn = new QPushButton(tr("Build"), page);
  m_rustBuildBtn->setObjectName(QStringLiteral("rustBuildBtn"));
  m_rustBuildBtn->setAccessibleName(tr("Build Rust project"));
  m_rustBuildTestsBtn = new QPushButton(tr("Build Tests (--no-run)"), page);
  m_rustBuildTestsBtn->setObjectName(QStringLiteral("rustBuildTestsBtn"));
  m_rustBuildTestsBtn->setAccessibleName(tr("Compile Cargo test binaries without running"));
  m_rustCleanBtn = new QPushButton(tr("Clean"), page);
  m_rustCleanBtn->setObjectName(QStringLiteral("rustCleanBtn"));
  m_rustCleanBtn->setAccessibleName(tr("Clean Cargo target artifacts"));
  actRow->addWidget(m_rustCheckBtn);
  actRow->addWidget(m_rustBuildBtn);
  actRow->addWidget(m_rustBuildTestsBtn);
  actRow->addWidget(m_rustCleanBtn);
  actRow->addStretch(1);
  lay->addLayout(actRow);
  lay->addStretch(1);

  connect(m_rustRefreshBtn, &QPushButton::clicked, this, &PolyglotBuildDialog::onRefreshRustMetadata);
  connect(m_rustCheckBtn, &QPushButton::clicked, this,
          [this]() { onRunCargoAction(core::ToolchainBuildAction::Check); });
  connect(m_rustBuildBtn, &QPushButton::clicked, this,
          [this]() { onRunCargoAction(core::ToolchainBuildAction::Build); });
  connect(m_rustBuildTestsBtn, &QPushButton::clicked, this,
          [this]() { onRunCargoAction(core::ToolchainBuildAction::TestNoRun); });
  connect(m_rustCleanBtn, &QPushButton::clicked, this,
          [this]() { onRunCargoAction(core::ToolchainBuildAction::Clean); });
  return page;
}

QWidget* PolyglotBuildDialog::buildOdinPage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("polyglotOdinPage"));
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(2, 4, 2, 2);
  lay->setSpacing(6);

  auto* form = new QFormLayout();
  form->setSpacing(6);

  auto* exeRow = new QHBoxLayout();
  m_odinExeEdit = new QLineEdit(page);
  m_odinExeEdit->setObjectName(QStringLiteral("odinExecutableEdit"));
  m_odinExeEdit->setAccessibleName(tr("Odin executable path"));
  m_odinExeEdit->setPlaceholderText(tr("odin (PATH or /opt/odin/odin)"));
  m_odinBrowseBtn = new QPushButton(tr("Browse..."), page);
  m_odinBrowseBtn->setObjectName(QStringLiteral("odinExecutableBrowseBtn"));
  m_odinBrowseBtn->setAccessibleName(tr("Browse for Odin executable"));
  exeRow->addWidget(m_odinExeEdit, 1);
  exeRow->addWidget(m_odinBrowseBtn);
  form->addRow(tr("Odin Executable:"), exeRow);

  m_odinVersionBadge = new QLabel(page);
  m_odinVersionBadge->setObjectName(QStringLiteral("odinVersionStatusBadge"));
  m_odinVersionBadge->setAccessibleName(tr("Odin compiler version status"));
  m_odinVersionBadge->setWordWrap(true);
  form->addRow(tr("Version Status:"), m_odinVersionBadge);

  auto* modeRow = new QHBoxLayout();
  m_odinModeCombo = new QComboBox(page);
  m_odinModeCombo->setObjectName(QStringLiteral("odinBuildScopeCombo"));
  m_odinModeCombo->setAccessibleName(tr("Odin build scope mode"));
  m_odinModeCombo->addItem(tr("Package (.)"), false);
  m_odinModeCombo->addItem(tr("Single File (-file)"), true);
  m_odinSingleFileEdit = new QLineEdit(page);
  m_odinSingleFileEdit->setObjectName(QStringLiteral("odinSingleFileEdit"));
  m_odinSingleFileEdit->setAccessibleName(tr("Odin single source file path"));
  m_odinSingleFileEdit->setPlaceholderText(tr("main.odin (used when Single File mode is selected)"));
  modeRow->addWidget(m_odinModeCombo);
  modeRow->addWidget(m_odinSingleFileEdit, 1);
  form->addRow(tr("Mode:"), modeRow);

  auto* optRow = new QHBoxLayout();
  m_odinDebugPresetCheck = new QCheckBox(tr("Debug for GDB (-debug -o:none)"), page);
  m_odinDebugPresetCheck->setObjectName(QStringLiteral("odinDebugPresetCheck"));
  m_odinDebugPresetCheck->setAccessibleName(tr("Enable Odin GDB debug preset"));
  m_odinDebugPresetCheck->setChecked(true);
  m_odinOptCombo = new QComboBox(page);
  m_odinOptCombo->setObjectName(QStringLiteral("odinOptModeCombo"));
  m_odinOptCombo->setAccessibleName(tr("Odin optimization level"));
  m_odinOptCombo->addItems({QStringLiteral("none"), QStringLiteral("minimal"), QStringLiteral("size"),
                            QStringLiteral("speed"), QStringLiteral("aggressive")});
  m_odinBuildModeCombo = new QComboBox(page);
  m_odinBuildModeCombo->setObjectName(QStringLiteral("odinBuildModeCombo"));
  m_odinBuildModeCombo->setAccessibleName(tr("Odin build output mode"));
  m_odinBuildModeCombo->addItems({QStringLiteral("exe"), QStringLiteral("test"), QStringLiteral("shared"),
                                  QStringLiteral("static")});
  optRow->addWidget(m_odinDebugPresetCheck);
  optRow->addWidget(new QLabel(tr("-o:"), page));
  optRow->addWidget(m_odinOptCombo);
  optRow->addWidget(new QLabel(tr("Build Mode:"), page));
  optRow->addWidget(m_odinBuildModeCombo);
  form->addRow(tr("Optimization / Mode:"), optRow);

  auto* flagsRow = new QHBoxLayout();
  m_odinVetCheck = new QCheckBox(tr("-vet"), page);
  m_odinVetCheck->setObjectName(QStringLiteral("odinVetCheck"));
  m_odinVetCheck->setAccessibleName(tr("Enable Odin vet checks"));
  m_odinStrictStyleCheck = new QCheckBox(tr("-strict-style"), page);
  m_odinStrictStyleCheck->setObjectName(QStringLiteral("odinStrictStyleCheck"));
  m_odinStrictStyleCheck->setAccessibleName(tr("Enable Odin strict style checks"));
  m_odinJsonErrorsCheck = new QCheckBox(tr("-json-errors"), page);
  m_odinJsonErrorsCheck->setObjectName(QStringLiteral("odinJsonErrorsCheck"));
  m_odinJsonErrorsCheck->setAccessibleName(tr("Emit Odin JSON diagnostics"));
  m_odinJsonErrorsCheck->setChecked(true);
  m_odinKeepTestExeCheck = new QCheckBox(tr("-keep-executable (tests)"), page);
  m_odinKeepTestExeCheck->setObjectName(QStringLiteral("odinKeepTestExecutableCheck"));
  m_odinKeepTestExeCheck->setAccessibleName(tr("Keep Odin test executable for debugging"));
  m_odinKeepTestExeCheck->setChecked(true);
  flagsRow->addWidget(m_odinVetCheck);
  flagsRow->addWidget(m_odinStrictStyleCheck);
  flagsRow->addWidget(m_odinJsonErrorsCheck);
  flagsRow->addWidget(m_odinKeepTestExeCheck);
  flagsRow->addStretch(1);
  form->addRow(tr("Diagnostics / Style:"), flagsRow);

  auto* outRow = new QHBoxLayout();
  m_odinOutputEdit = new QLineEdit(page);
  m_odinOutputEdit->setObjectName(QStringLiteral("odinOutputBinaryEdit"));
  m_odinOutputEdit->setAccessibleName(tr("Odin output executable path"));
  m_odinOutputEdit->setPlaceholderText(tr("default: <project_dir>/<name>"));
  m_odinExtraCollectionsEdit = new QLineEdit(page);
  m_odinExtraCollectionsEdit->setObjectName(QStringLiteral("odinExtraCollectionsEdit"));
  m_odinExtraCollectionsEdit->setAccessibleName(tr("Extra Odin collection mappings"));
  m_odinExtraCollectionsEdit->setPlaceholderText(tr("extra name=path collections"));
  m_odinExtraArgsEdit = new QLineEdit(page);
  m_odinExtraArgsEdit->setObjectName(QStringLiteral("odinExtraArgsEdit"));
  m_odinExtraArgsEdit->setAccessibleName(tr("Extra Odin build arguments"));
  m_odinExtraArgsEdit->setPlaceholderText(tr("extra odin flags"));
  outRow->addWidget(m_odinOutputEdit, 1);
  outRow->addWidget(m_odinExtraCollectionsEdit, 1);
  outRow->addWidget(m_odinExtraArgsEdit, 1);
  form->addRow(tr("Output / Collections / Args:"), outRow);
  lay->addLayout(form);

  m_odinCollectionsTable = new QTableWidget(0, 2, page);
  m_odinCollectionsTable->setObjectName(QStringLiteral("odinCollectionsTable"));
  m_odinCollectionsTable->setAccessibleName(tr("Odin collections from ols.json"));
  m_odinCollectionsTable->setHorizontalHeaderLabels({tr("Collection"), tr("Path (ols.json)")});
  m_odinCollectionsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_odinCollectionsTable->verticalHeader()->setVisible(false);
  m_odinCollectionsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_odinCollectionsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  lay->addWidget(m_odinCollectionsTable, 1);

  auto* actRow = new QHBoxLayout();
  m_odinCheckBtn = new QPushButton(tr("Check"), page);
  m_odinCheckBtn->setObjectName(QStringLiteral("odinCheckBtn"));
  m_odinCheckBtn->setAccessibleName(tr("Run odin check"));
  m_odinBuildBtn = new QPushButton(tr("Build"), page);
  m_odinBuildBtn->setObjectName(QStringLiteral("odinBuildBtn"));
  m_odinBuildBtn->setAccessibleName(tr("Build Odin target"));
  m_odinBuildTestsBtn = new QPushButton(tr("Build Tests"), page);
  m_odinBuildTestsBtn->setObjectName(QStringLiteral("odinBuildTestsBtn"));
  m_odinBuildTestsBtn->setAccessibleName(tr("Build Odin test executable"));
  m_odinCleanBtn = new QPushButton(tr("Clean"), page);
  m_odinCleanBtn->setObjectName(QStringLiteral("odinCleanBtn"));
  m_odinCleanBtn->setAccessibleName(tr("Remove Odin output executable"));
  actRow->addWidget(m_odinCheckBtn);
  actRow->addWidget(m_odinBuildBtn);
  actRow->addWidget(m_odinBuildTestsBtn);
  actRow->addWidget(m_odinCleanBtn);
  actRow->addStretch(1);
  lay->addLayout(actRow);

  connect(m_odinBrowseBtn, &QPushButton::clicked, this, &PolyglotBuildDialog::onBrowseOdinExecutable);
  connect(m_odinExeEdit, &QLineEdit::editingFinished, this, [this]() {
    m_tools = core::ToolchainBuildRunner::detectTools(m_odinExeEdit->text().trimmed(),
                                                     m_zigExeEdit->text().trimmed(), isWorkspaceTrusted());
    updateOdinVersionBanner();
  });
  connect(m_odinDebugPresetCheck, &QCheckBox::toggled, this, [this](bool on) {
    if (on && m_odinOptCombo) m_odinOptCombo->setCurrentText(QStringLiteral("none"));
  });
  connect(m_odinCheckBtn, &QPushButton::clicked, this,
          [this]() { onRunOdinAction(core::ToolchainBuildAction::Check); });
  connect(m_odinBuildBtn, &QPushButton::clicked, this,
          [this]() { onRunOdinAction(core::ToolchainBuildAction::Build); });
  connect(m_odinBuildTestsBtn, &QPushButton::clicked, this,
          [this]() { onRunOdinAction(core::ToolchainBuildAction::TestNoRun); });
  connect(m_odinCleanBtn, &QPushButton::clicked, this,
          [this]() { onRunOdinAction(core::ToolchainBuildAction::Clean); });
  return page;
}

QWidget* PolyglotBuildDialog::buildZigPage() {
  auto* page = new QWidget(this);
  page->setObjectName(QStringLiteral("polyglotZigPage"));
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(2, 4, 2, 2);
  lay->setSpacing(6);

  auto* form = new QFormLayout();
  form->setSpacing(6);

  auto* exeRow = new QHBoxLayout();
  m_zigExeEdit = new QLineEdit(page);
  m_zigExeEdit->setObjectName(QStringLiteral("zigExecutableEdit"));
  m_zigExeEdit->setAccessibleName(tr("Zig executable path"));
  m_zigExeEdit->setPlaceholderText(tr("zig (PATH, anyzig, zvm, zigup, or /opt/zig/zig)"));
  m_zigBrowseBtn = new QPushButton(tr("Browse..."), page);
  m_zigBrowseBtn->setObjectName(QStringLiteral("zigExecutableBrowseBtn"));
  m_zigBrowseBtn->setAccessibleName(tr("Browse for Zig executable"));
  exeRow->addWidget(m_zigExeEdit, 1);
  exeRow->addWidget(m_zigBrowseBtn);
  form->addRow(tr("Zig Executable:"), exeRow);

  m_zigVersionBadge = new QLabel(page);
  m_zigVersionBadge->setObjectName(QStringLiteral("zigVersionStatusBadge"));
  m_zigVersionBadge->setAccessibleName(tr("Zig version compatibility status"));
  m_zigVersionBadge->setWordWrap(true);
  form->addRow(tr("Version Status:"), m_zigVersionBadge);

  auto* stepRow = new QHBoxLayout();
  m_zigStepCombo = new QComboBox(page);
  m_zigStepCombo->setObjectName(QStringLiteral("zigStepCombo"));
  m_zigStepCombo->setAccessibleName(tr("Zig build step selector"));
  m_zigStepCombo->setEditable(true);
  m_zigStepCombo->addItem(QStringLiteral("install"));
  m_zigRefreshStepsBtn = new QPushButton(tr("Refresh Steps"), page);
  m_zigRefreshStepsBtn->setObjectName(QStringLiteral("zigRefreshStepsBtn"));
  m_zigRefreshStepsBtn->setAccessibleName(tr("Discover steps via zig build --list-steps"));
  stepRow->addWidget(m_zigStepCombo, 1);
  stepRow->addWidget(m_zigRefreshStepsBtn);
  form->addRow(tr("Build Step:"), stepRow);

  auto* optRow = new QHBoxLayout();
  m_zigOptimizeCombo = new QComboBox(page);
  m_zigOptimizeCombo->setObjectName(QStringLiteral("zigOptimizeCombo"));
  m_zigOptimizeCombo->setAccessibleName(tr("Zig optimize mode"));
  m_zigOptimizeCombo->addItems({QStringLiteral("Debug"), QStringLiteral("ReleaseSafe"),
                                QStringLiteral("ReleaseFast"), QStringLiteral("ReleaseSmall")});
  m_zigTargetEdit = new QLineEdit(page);
  m_zigTargetEdit->setObjectName(QStringLiteral("zigTargetTripleEdit"));
  m_zigTargetEdit->setAccessibleName(tr("Zig target triple"));
  m_zigTargetEdit->setPlaceholderText(tr("optional -Dtarget triple"));
  optRow->addWidget(m_zigOptimizeCombo);
  optRow->addWidget(new QLabel(tr("Target:"), page));
  optRow->addWidget(m_zigTargetEdit, 1);
  form->addRow(tr("Optimize / Target:"), optRow);

  m_zigExtraArgsEdit = new QLineEdit(page);
  m_zigExtraArgsEdit->setObjectName(QStringLiteral("zigExtraArgsEdit"));
  m_zigExtraArgsEdit->setAccessibleName(tr("Extra Zig -D build arguments"));
  m_zigExtraArgsEdit->setPlaceholderText(tr("e.g. -Dmpi=true -Dcpu=native"));
  form->addRow(tr("Extra -D Args:"), m_zigExtraArgsEdit);
  lay->addLayout(form);

  m_zigZonSummaryLabel = new QLabel(page);
  m_zigZonSummaryLabel->setObjectName(QStringLiteral("zigZonSummaryLabel"));
  m_zigZonSummaryLabel->setWordWrap(true);
  lay->addWidget(m_zigZonSummaryLabel);

  auto* actRow = new QHBoxLayout();
  m_zigBuildBtn = new QPushButton(tr("Build"), page);
  m_zigBuildBtn->setObjectName(QStringLiteral("zigBuildBtn"));
  m_zigBuildBtn->setAccessibleName(tr("Build Zig project"));
  m_zigTestBtn = new QPushButton(tr("Test"), page);
  m_zigTestBtn->setObjectName(QStringLiteral("zigTestBtn"));
  m_zigTestBtn->setAccessibleName(tr("Run Zig tests"));
  m_zigCleanBtn = new QPushButton(tr("Clean"), page);
  m_zigCleanBtn->setObjectName(QStringLiteral("zigCleanBtn"));
  m_zigCleanBtn->setAccessibleName(tr("Clean Zig build outputs"));
  actRow->addWidget(m_zigBuildBtn);
  actRow->addWidget(m_zigTestBtn);
  actRow->addWidget(m_zigCleanBtn);
  actRow->addStretch(1);
  lay->addLayout(actRow);
  lay->addStretch(1);

  connect(m_zigBrowseBtn, &QPushButton::clicked, this, &PolyglotBuildDialog::onBrowseZigExecutable);
  connect(m_zigRefreshStepsBtn, &QPushButton::clicked, this, &PolyglotBuildDialog::onRefreshZigSteps);
  connect(m_zigExeEdit, &QLineEdit::editingFinished, this, [this]() {
    m_tools = core::ToolchainBuildRunner::detectTools(m_odinExeEdit->text().trimmed(),
                                                     m_zigExeEdit->text().trimmed(), isWorkspaceTrusted());
    updateZigVersionBanner();
  });
  connect(m_zigBuildBtn, &QPushButton::clicked, this,
          [this]() { onRunZigAction(core::ToolchainBuildAction::Build); });
  connect(m_zigTestBtn, &QPushButton::clicked, this,
          [this]() { onRunZigAction(core::ToolchainBuildAction::Test); });
  connect(m_zigCleanBtn, &QPushButton::clicked, this,
          [this]() { onRunZigAction(core::ToolchainBuildAction::Clean); });
  return page;
}

}  // namespace gridlock::ui
