/**
 * @file ProjectWizardRunEnvWidget.cpp
 * @brief Implementation of the ProjectWizard Step 3 Run Environment selector & contextual card.
 */

#include "ProjectWizardRunEnvWidget.hpp"

#include "../../utils/FileDialogHelper.hpp"

#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

namespace gridlock::ui::dialogs {

namespace {

constexpr int kPageContainer = 0;
constexpr int kPageLxdLxc = 1;
constexpr int kPageQemuVm = 2;

QString sanitizeDefaultLxdInstance(const QString &projectName) {
  QString id = core::ProjectScaffolder::sanitizeTargetIdentifier(projectName);
  id.replace(QLatin1Char('_'), QLatin1Char('-'));
  if (id.isEmpty()) id = QStringLiteral("gridlock-app");
  return id + QStringLiteral("-dev");
}

}  // namespace

ProjectWizardRunEnvWidget::ProjectWizardRunEnvWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("wizardRunEnvWidget"));
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(8);

  m_runEnvCombo = new QComboBox(this);
  m_runEnvCombo->setObjectName(QStringLiteral("wizardRunEnvCombo"));
  m_runEnvCombo->setAccessibleName(tr("Run Environment"));
  m_runEnvCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_runEnvCombo->addItem(tr("Local Host"), static_cast<int>(core::ProjectRunEnvironment::LocalHost));
  m_runEnvCombo->addItem(tr("Docker Container"), static_cast<int>(core::ProjectRunEnvironment::Docker));
  m_runEnvCombo->addItem(tr("Podman Container"), static_cast<int>(core::ProjectRunEnvironment::Podman));
  m_runEnvCombo->addItem(tr("LXD / LXC Container"), static_cast<int>(core::ProjectRunEnvironment::LxdLxc));
  m_runEnvCombo->addItem(tr("QEMU Virtual Machine"), static_cast<int>(core::ProjectRunEnvironment::QemuVm));
  root->addWidget(m_runEnvCombo);

  m_detailsCard = new QFrame(this);
  m_detailsCard->setObjectName(QStringLiteral("wizardRunEnvDetailsCard"));
  auto *cardLay = new QVBoxLayout(m_detailsCard);
  cardLay->setContentsMargins(12, 10, 12, 10);
  cardLay->setSpacing(6);

  m_detailsStack = new QStackedWidget(m_detailsCard);
  m_detailsStack->setObjectName(QStringLiteral("wizardRunEnvDetailsStack"));
  m_detailsStack->addWidget(createContainerPage(m_detailsStack));
  m_detailsStack->addWidget(createLxdPage(m_detailsStack));
  m_detailsStack->addWidget(createQemuPage(m_detailsStack));
  cardLay->addWidget(m_detailsStack);

  m_detailsCard->setVisible(false);
  root->addWidget(m_detailsCard);

  connect(m_runEnvCombo, &QComboBox::currentIndexChanged, this, [this]() {
    updateContainerModeLabels();
    updateContextualVisibility();
    updateHintLabel();
    emit changed();
  });

  updateContainerModeLabels();
  updateContextualVisibility();
  updateHintLabel();
}

QWidget *ProjectWizardRunEnvWidget::createContainerPage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardRunEnvContainerPage"));
  auto *vbox = new QVBoxLayout(page);
  vbox->setContentsMargins(0, 0, 0, 0);
  vbox->setSpacing(8);

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 0, 0, 0);
  form->setHorizontalSpacing(12);
  form->setVerticalSpacing(8);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_containerModeCombo = new QComboBox(page);
  m_containerModeCombo->setObjectName(QStringLiteral("wizardRunEnvContainerModeCombo"));
  m_containerModeCombo->setAccessibleName(tr("Container Setup Mode"));
  m_containerModeCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_containerModeCombo->addItem(tr("Initialize Dockerfile"), static_cast<int>(core::ContainerInitMode::Dockerfile));
  m_containerModeCombo->addItem(tr("Initialize Docker Compose (docker-compose.yml)"),
                                static_cast<int>(core::ContainerInitMode::Compose));
  m_containerModeCombo->addItem(tr("Initialize Dockerfile and Compose"),
                                static_cast<int>(core::ContainerInitMode::DockerfileAndCompose));
  m_containerModeCombo->addItem(tr("Use Existing Image Only"),
                                static_cast<int>(core::ContainerInitMode::ExistingImageOnly));
  form->addRow(tr("Container Setup:"), m_containerModeCombo);

  m_containerImageCombo = new QComboBox(page);
  m_containerImageCombo->setObjectName(QStringLiteral("wizardRunEnvContainerImageCombo"));
  m_containerImageCombo->setAccessibleName(tr("Container Image"));
  m_containerImageCombo->setEditable(true);
  m_containerImageCombo->setInsertPolicy(QComboBox::NoInsert);
  m_containerImageCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_containerImageCombo->addItems({
      QStringLiteral("ubuntu:24.04"),
      QStringLiteral("debian:bookworm"),
      QStringLiteral("fedora:41"),
      QStringLiteral("gcc:14"),
      QStringLiteral("rust:latest"),
      QStringLiteral("alpine:3.20"),
  });
  if (QLineEdit *le = m_containerImageCombo->lineEdit()) {
    le->setPlaceholderText(tr("Paste any image, e.g. ubuntu:24.04 or ghcr.io/org/hpc:latest"));
    le->setClearButtonEnabled(true);
    for (QToolButton *tb : le->findChildren<QToolButton *>()) {
      tb->setAccessibleName(tr("Clear container image"));
    }
  }
  form->addRow(tr("Container Image:"), m_containerImageCombo);
  vbox->addLayout(form);

  m_containerHintLabel = new QLabel(page);
  m_containerHintLabel->setObjectName(QStringLiteral("wizardRunEnvHintLabel"));
  m_containerHintLabel->setWordWrap(true);
  vbox->addWidget(m_containerHintLabel);

  connect(m_containerModeCombo, &QComboBox::currentIndexChanged, this, [this]() {
    updateHintLabel();
    emit changed();
  });
  connect(m_containerImageCombo, &QComboBox::currentTextChanged, this, [this]() {
    if (!m_syncing) m_manualContainerImage = true;
    updateHintLabel();
    emit changed();
  });

  return page;
}

QWidget *ProjectWizardRunEnvWidget::createLxdPage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardRunEnvLxdPage"));
  auto *vbox = new QVBoxLayout(page);
  vbox->setContentsMargins(0, 0, 0, 0);
  vbox->setSpacing(8);

  m_lxdForm = new QFormLayout();
  m_lxdForm->setContentsMargins(0, 0, 0, 0);
  m_lxdForm->setHorizontalSpacing(12);
  m_lxdForm->setVerticalSpacing(8);
  m_lxdForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_lxdForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_lxdModeCombo = new QComboBox(page);
  m_lxdModeCombo->setObjectName(QStringLiteral("wizardRunEnvLxdModeCombo"));
  m_lxdModeCombo->setAccessibleName(tr("LXD or LXC Backend"));
  m_lxdModeCombo->addItem(tr("LXD (lxc exec)"), QStringLiteral("lxd"));
  m_lxdModeCombo->addItem(tr("LXC (lxc-attach)"), QStringLiteral("lxc"));
  m_lxdForm->addRow(tr("Backend:"), m_lxdModeCombo);

  m_lxdInstanceEdit = new QLineEdit(QStringLiteral("mpi-app-dev"), page);
  m_lxdInstanceEdit->setObjectName(QStringLiteral("wizardRunEnvLxdInstanceEdit"));
  m_lxdInstanceEdit->setAccessibleName(tr("LXD/LXC Instance Name"));
  m_lxdInstanceEdit->setPlaceholderText(tr("e.g., solver-dev"));
  m_lxdForm->addRow(tr("Instance Name:"), m_lxdInstanceEdit);

  m_lxdRemoteProjectRow = new QWidget(page);
  m_lxdRemoteProjectRow->setProperty("role", QStringLiteral("transparentRow"));
  auto *rpLay = new QHBoxLayout(m_lxdRemoteProjectRow);
  rpLay->setContentsMargins(0, 0, 0, 0);
  rpLay->setSpacing(8);
  m_lxdRemoteEdit = new QLineEdit(QStringLiteral("local"), m_lxdRemoteProjectRow);
  m_lxdRemoteEdit->setObjectName(QStringLiteral("wizardRunEnvLxdRemoteEdit"));
  m_lxdRemoteEdit->setAccessibleName(tr("LXD Remote Name"));
  m_lxdRemoteEdit->setPlaceholderText(tr("Remote (local)"));
  m_lxdProjectEdit = new QLineEdit(QStringLiteral("default"), m_lxdRemoteProjectRow);
  m_lxdProjectEdit->setObjectName(QStringLiteral("wizardRunEnvLxdProjectEdit"));
  m_lxdProjectEdit->setAccessibleName(tr("LXD Project Name"));
  m_lxdProjectEdit->setPlaceholderText(tr("Project (default)"));
  rpLay->addWidget(new QLabel(tr("Remote:"), m_lxdRemoteProjectRow), 0);
  rpLay->addWidget(m_lxdRemoteEdit, 1);
  rpLay->addWidget(new QLabel(tr("Project:"), m_lxdRemoteProjectRow), 0);
  rpLay->addWidget(m_lxdProjectEdit, 1);
  m_lxdForm->addRow(tr("LXD Scope:"), m_lxdRemoteProjectRow);
  vbox->addLayout(m_lxdForm);

  m_lxdHintLabel = new QLabel(page);
  m_lxdHintLabel->setObjectName(QStringLiteral("wizardRunEnvHintLabel"));
  m_lxdHintLabel->setWordWrap(true);
  vbox->addWidget(m_lxdHintLabel);

  connect(m_lxdModeCombo, &QComboBox::currentIndexChanged, this, [this]() {
    updateContextualVisibility();
    updateHintLabel();
    emit changed();
  });
  connect(m_lxdInstanceEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_syncing) m_manualLxdInstance = true;
    updateHintLabel();
    emit changed();
  });
  connect(m_lxdRemoteEdit, &QLineEdit::textChanged, this, &ProjectWizardRunEnvWidget::changed);
  connect(m_lxdProjectEdit, &QLineEdit::textChanged, this, &ProjectWizardRunEnvWidget::changed);

  return page;
}

QWidget *ProjectWizardRunEnvWidget::createQemuPage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardRunEnvQemuPage"));
  auto *vbox = new QVBoxLayout(page);
  vbox->setContentsMargins(0, 0, 0, 0);
  vbox->setSpacing(8);

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 0, 0, 0);
  form->setHorizontalSpacing(12);
  form->setVerticalSpacing(8);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_qemuArchCombo = new QComboBox(page);
  m_qemuArchCombo->setObjectName(QStringLiteral("wizardRunEnvQemuArchCombo"));
  m_qemuArchCombo->setAccessibleName(tr("QEMU Target Architecture"));
  m_qemuArchCombo->addItem(tr("x86_64 (64-bit PC)"), QStringLiteral("x86_64"));
  m_qemuArchCombo->addItem(tr("aarch64 (ARM64 virt)"), QStringLiteral("aarch64"));
  m_qemuArchCombo->addItem(tr("riscv64 (RISC-V 64 virt)"), QStringLiteral("riscv64"));
  m_qemuArchCombo->addItem(tr("arm (32-bit ARM virt)"), QStringLiteral("arm"));
  form->addRow(tr("Architecture:"), m_qemuArchCombo);

  auto *portsRow = new QWidget(page);
  portsRow->setProperty("role", QStringLiteral("transparentRow"));
  auto *portsLay = new QHBoxLayout(portsRow);
  portsLay->setContentsMargins(0, 0, 0, 0);
  portsLay->setSpacing(8);
  m_qemuGdbPortSpin = new QSpinBox(portsRow);
  m_qemuGdbPortSpin->setObjectName(QStringLiteral("wizardRunEnvQemuGdbPortSpin"));
  m_qemuGdbPortSpin->setAccessibleName(tr("QEMU GDB Stub Port"));
  m_qemuGdbPortSpin->setRange(1, 65535);
  m_qemuGdbPortSpin->setValue(1234);
  m_qemuSshPortSpin = new QSpinBox(portsRow);
  m_qemuSshPortSpin->setObjectName(QStringLiteral("wizardRunEnvQemuSshPortSpin"));
  m_qemuSshPortSpin->setAccessibleName(tr("QEMU Forwarded SSH Port"));
  m_qemuSshPortSpin->setRange(1, 65535);
  m_qemuSshPortSpin->setValue(2222);
  portsLay->addWidget(new QLabel(tr("GDB:"), portsRow), 0);
  portsLay->addWidget(m_qemuGdbPortSpin, 0);
  portsLay->addSpacing(8);
  portsLay->addWidget(new QLabel(tr("SSH:"), portsRow), 0);
  portsLay->addWidget(m_qemuSshPortSpin, 0);
  portsLay->addStretch(1);
  form->addRow(tr("VM Ports:"), portsRow);

  auto *imgRow = new QWidget(page);
  imgRow->setProperty("role", QStringLiteral("transparentRow"));
  auto *imgLay = new QHBoxLayout(imgRow);
  imgLay->setContentsMargins(0, 0, 0, 0);
  imgLay->setSpacing(8);
  m_qemuImageEdit = new QLineEdit(imgRow);
  m_qemuImageEdit->setObjectName(QStringLiteral("wizardRunEnvQemuImageEdit"));
  m_qemuImageEdit->setAccessibleName(tr("QEMU VM Disk Image Path"));
  m_qemuImageEdit->setPlaceholderText(tr("Optional .qcow2 / .img disk (empty = qemu-user stub)"));
  m_qemuImageBrowseBtn = new QPushButton(tr("Browse..."), imgRow);
  m_qemuImageBrowseBtn->setObjectName(QStringLiteral("wizardRunEnvQemuImageBrowseBtn"));
  m_qemuImageBrowseBtn->setAccessibleName(tr("Browse QEMU VM disk image"));
  m_qemuImageBrowseBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_qemuImageBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_qemuImageBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString chosen = FileDialogHelper::getOpenFileName(
        this, tr("Select QEMU VM Disk Image"), QDir::homePath(),
        tr("VM Disk Images (*.qcow2 *.img *.raw *.vmdk);;All Files (*)"));
    if (!chosen.isEmpty()) m_qemuImageEdit->setText(chosen);
  });
  imgLay->addWidget(m_qemuImageEdit, 1);
  imgLay->addWidget(m_qemuImageBrowseBtn, 0);
  form->addRow(tr("VM Disk Image:"), imgRow);
  vbox->addLayout(form);

  m_qemuHintLabel = new QLabel(page);
  m_qemuHintLabel->setObjectName(QStringLiteral("wizardRunEnvHintLabel"));
  m_qemuHintLabel->setWordWrap(true);
  vbox->addWidget(m_qemuHintLabel);

  connect(m_qemuArchCombo, &QComboBox::currentIndexChanged, this, [this]() {
    if (!m_syncing) m_manualQemuArch = true;
    updateHintLabel();
    emit changed();
  });
  connect(m_qemuGdbPortSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
    updateHintLabel();
    emit changed();
  });
  connect(m_qemuSshPortSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
    updateHintLabel();
    emit changed();
  });
  connect(m_qemuImageEdit, &QLineEdit::textChanged, this, [this]() {
    updateHintLabel();
    emit changed();
  });

  return page;
}

core::ProjectRunEnvironment ProjectWizardRunEnvWidget::runEnvironment() const {
  if (!m_runEnvCombo) return core::ProjectRunEnvironment::LocalHost;
  return static_cast<core::ProjectRunEnvironment>(m_runEnvCombo->currentData().toInt());
}

void ProjectWizardRunEnvWidget::setRunEnvironment(core::ProjectRunEnvironment env) {
  if (!m_runEnvCombo) return;
  const int idx = m_runEnvCombo->findData(static_cast<int>(env));
  if (idx >= 0) m_runEnvCombo->setCurrentIndex(idx);
}

core::ContainerInitMode ProjectWizardRunEnvWidget::containerInitMode() const {
  if (!m_containerModeCombo) return core::ContainerInitMode::Dockerfile;
  return static_cast<core::ContainerInitMode>(m_containerModeCombo->currentData().toInt());
}

void ProjectWizardRunEnvWidget::setContainerInitMode(core::ContainerInitMode mode) {
  if (!m_containerModeCombo) return;
  const int idx = m_containerModeCombo->findData(static_cast<int>(mode));
  if (idx >= 0) m_containerModeCombo->setCurrentIndex(idx);
}

QString ProjectWizardRunEnvWidget::containerImage() const {
  return m_containerImageCombo ? m_containerImageCombo->currentText().trimmed() : QString();
}

void ProjectWizardRunEnvWidget::setContainerImage(const QString &image, bool markManual) {
  if (!m_containerImageCombo) return;
  m_syncing = !markManual;
  m_containerImageCombo->setEditText(image.trimmed());
  m_syncing = false;
  if (markManual) m_manualContainerImage = true;
}

QString ProjectWizardRunEnvWidget::lxdBackendMode() const {
  return m_lxdModeCombo ? m_lxdModeCombo->currentData().toString() : QStringLiteral("lxd");
}

void ProjectWizardRunEnvWidget::setLxdBackendMode(const QString &mode) {
  if (!m_lxdModeCombo) return;
  const int idx = m_lxdModeCombo->findData(mode.trimmed().toLower());
  if (idx >= 0) m_lxdModeCombo->setCurrentIndex(idx);
}

QString ProjectWizardRunEnvWidget::lxdInstanceName() const {
  return m_lxdInstanceEdit ? m_lxdInstanceEdit->text().trimmed() : QString();
}

void ProjectWizardRunEnvWidget::setLxdInstanceName(const QString &name, bool markManual) {
  if (!m_lxdInstanceEdit) return;
  m_syncing = !markManual;
  m_lxdInstanceEdit->setText(name.trimmed());
  m_syncing = false;
  if (markManual) m_manualLxdInstance = true;
}

QString ProjectWizardRunEnvWidget::lxdRemote() const {
  return m_lxdRemoteEdit ? m_lxdRemoteEdit->text().trimmed() : QStringLiteral("local");
}

QString ProjectWizardRunEnvWidget::lxdProject() const {
  return m_lxdProjectEdit ? m_lxdProjectEdit->text().trimmed() : QStringLiteral("default");
}

QString ProjectWizardRunEnvWidget::qemuArch() const {
  return m_qemuArchCombo ? m_qemuArchCombo->currentData().toString() : QStringLiteral("x86_64");
}

void ProjectWizardRunEnvWidget::setQemuArch(const QString &arch, bool markManual) {
  if (!m_qemuArchCombo) return;
  const int idx = m_qemuArchCombo->findData(arch.trimmed().toLower());
  if (idx >= 0) {
    m_syncing = !markManual;
    m_qemuArchCombo->setCurrentIndex(idx);
    m_syncing = false;
    if (markManual) m_manualQemuArch = true;
  }
}

int ProjectWizardRunEnvWidget::qemuGdbPort() const {
  return m_qemuGdbPortSpin ? m_qemuGdbPortSpin->value() : 1234;
}

void ProjectWizardRunEnvWidget::setQemuGdbPort(int port) {
  if (m_qemuGdbPortSpin) m_qemuGdbPortSpin->setValue(port);
}

int ProjectWizardRunEnvWidget::qemuSshPort() const {
  return m_qemuSshPortSpin ? m_qemuSshPortSpin->value() : 2222;
}

void ProjectWizardRunEnvWidget::setQemuSshPort(int port) {
  if (m_qemuSshPortSpin) m_qemuSshPortSpin->setValue(port);
}

QString ProjectWizardRunEnvWidget::qemuVmImagePath() const {
  return m_qemuImageEdit ? m_qemuImageEdit->text().trimmed() : QString();
}

void ProjectWizardRunEnvWidget::setQemuVmImagePath(const QString &path) {
  if (m_qemuImageEdit) m_qemuImageEdit->setText(path.trimmed());
}

void ProjectWizardRunEnvWidget::syncDefaults(core::ProjectTemplateId tmpl, const QString &projectName) {
  m_syncing = true;
  if (!m_manualContainerImage && m_containerImageCombo) {
    QSignalBlocker b(m_containerImageCombo);
    m_containerImageCombo->setEditText(core::ProjectScaffolder::defaultContainerImageForTemplate(tmpl));
  }
  if (!m_manualLxdInstance && m_lxdInstanceEdit) {
    QSignalBlocker b(m_lxdInstanceEdit);
    m_lxdInstanceEdit->setText(sanitizeDefaultLxdInstance(projectName));
  }
  if (!m_manualQemuArch && m_qemuArchCombo) {
    QSignalBlocker b(m_qemuArchCombo);
    const int idx = m_qemuArchCombo->findData(core::ProjectScaffolder::defaultQemuArchForTemplate(tmpl));
    if (idx >= 0) m_qemuArchCombo->setCurrentIndex(idx);
  }
  m_syncing = false;
  updateHintLabel();
}

void ProjectWizardRunEnvWidget::applyToSpec(core::ProjectScaffoldSpec &spec) const {
  spec.runEnvironment = runEnvironment();
  spec.containerInitMode = containerInitMode();
  spec.containerImage = containerImage();
  spec.lxdBackendMode = lxdBackendMode();
  spec.lxdInstanceName = lxdInstanceName();
  spec.lxdRemote = lxdRemote();
  spec.lxdProject = lxdProject();
  spec.qemuArch = qemuArch();
  spec.qemuGdbPort = qemuGdbPort();
  spec.qemuSshPort = qemuSshPort();
  spec.qemuVmImagePath = qemuVmImagePath();
}

void ProjectWizardRunEnvWidget::updateContainerModeLabels() {
  if (!m_containerModeCombo) return;
  const bool isPodman = (runEnvironment() == core::ProjectRunEnvironment::Podman);
  QSignalBlocker b(m_containerModeCombo);
  m_containerModeCombo->setItemText(
      0, isPodman ? tr("Initialize Containerfile") : tr("Initialize Dockerfile"));
  m_containerModeCombo->setItemText(
      1, isPodman ? tr("Initialize Compose (compose.yaml)") : tr("Initialize Docker Compose (docker-compose.yml)"));
  m_containerModeCombo->setItemText(
      2, isPodman ? tr("Initialize Containerfile and Compose") : tr("Initialize Dockerfile and Compose"));
  m_containerModeCombo->setItemText(3, tr("Use Existing Image Only"));
}

void ProjectWizardRunEnvWidget::updateContextualVisibility() {
  const auto env = runEnvironment();
  const bool showCard = (env != core::ProjectRunEnvironment::LocalHost);
  if (m_detailsCard) m_detailsCard->setVisible(showCard);
  if (!m_detailsStack || !showCard) return;

  int pageIdx = kPageContainer;
  if (env == core::ProjectRunEnvironment::Docker || env == core::ProjectRunEnvironment::Podman) {
    pageIdx = kPageContainer;
  } else if (env == core::ProjectRunEnvironment::LxdLxc) {
    pageIdx = kPageLxdLxc;
    if (m_lxdForm && m_lxdRemoteProjectRow) {
      m_lxdForm->setRowVisible(m_lxdRemoteProjectRow, lxdBackendMode() != QLatin1String("lxc"));
    }
  } else if (env == core::ProjectRunEnvironment::QemuVm) {
    pageIdx = kPageQemuVm;
  }
  for (int i = 0; i < m_detailsStack->count(); ++i) {
    if (QWidget *w = m_detailsStack->widget(i)) {
      w->setSizePolicy(QSizePolicy::Expanding, i == pageIdx ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    }
  }
  m_detailsStack->setCurrentIndex(pageIdx);
  m_detailsStack->updateGeometry();
  if (m_detailsCard) {
    m_detailsCard->updateGeometry();
    m_detailsCard->adjustSize();
  }
  updateGeometry();
}

void ProjectWizardRunEnvWidget::updateHintLabel() {
  const auto env = runEnvironment();
  if (env == core::ProjectRunEnvironment::Docker || env == core::ProjectRunEnvironment::Podman) {
    if (!m_containerHintLabel) return;
    const bool isPodman = (env == core::ProjectRunEnvironment::Podman);
    const QString rt = isPodman ? QStringLiteral("Podman") : QStringLiteral("Docker");
    const QString df = isPodman ? QStringLiteral("Containerfile") : QStringLiteral("Dockerfile");
    const QString cf = isPodman ? QStringLiteral("compose.yaml") : QStringLiteral("docker-compose.yml");
    const QString img = containerImage().isEmpty() ? tr("<image>") : containerImage();
    switch (containerInitMode()) {
      case core::ContainerInitMode::Dockerfile:
        m_containerHintLabel->setText(
            tr("Creates %1 (FROM %2) and saves a %3 Run/Debug target.").arg(df, img, rt));
        break;
      case core::ContainerInitMode::Compose:
        m_containerHintLabel->setText(
            tr("Creates %1 using image %2 (with SYS_PTRACE for GDB) and saves a %3 Run/Debug target.")
                .arg(cf, img, rt));
        break;
      case core::ContainerInitMode::DockerfileAndCompose:
        m_containerHintLabel->setText(
            tr("Creates both %1 (FROM %2) and %3, and saves a %4 Run/Debug target.").arg(df, img, cf, rt));
        break;
      case core::ContainerInitMode::ExistingImageOnly:
        m_containerHintLabel->setText(
            tr("Runs directly in %1 using image %2 without creating container manifest files.").arg(rt, img));
        break;
    }
  } else if (env == core::ProjectRunEnvironment::LxdLxc) {
    if (!m_lxdHintLabel) return;
    const bool isLxc = (lxdBackendMode() == QLatin1String("lxc"));
    const QString inst = lxdInstanceName().isEmpty() ? tr("<instance>") : lxdInstanceName();
    m_lxdHintLabel->setText(
        isLxc ? tr("Creates scripts/lxd-setup.sh and configures an LXC (lxc-attach) target for '%1'.").arg(inst)
              : tr("Creates scripts/lxd-setup.sh and configures an LXD (lxc exec) target for '%1'.").arg(inst));
  } else if (env == core::ProjectRunEnvironment::QemuVm) {
    if (!m_qemuHintLabel) return;
    const QString modeText = qemuVmImagePath().isEmpty()
                                 ? tr("qemu-%1 user-mode GDB stub").arg(qemuArch())
                                 : tr("qemu-system-%1 VM").arg(qemuArch());
    m_qemuHintLabel->setText(
        tr("Creates remote.toml, scripts/run-qemu.sh (%1), and a Remote GDB/SSH launch target on ports %2 / %3.")
            .arg(modeText)
            .arg(qemuGdbPort())
            .arg(qemuSshPort()));
  }
}

}  // namespace gridlock::ui::dialogs
