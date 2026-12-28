/**
 * @file ProjectWizardRunEnvWidget.hpp
 * @brief Contextual Run Environment selector and configuration card for ProjectWizard
 *        (Local Host, Docker, Podman, LXD/LXC, and QEMU Virtual Machine).
 */

#pragma once

#include "../../../core/project/ProjectScaffolder.hpp"

#include <QComboBox>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QWidget>

class QFormLayout;

namespace gridlock::ui::dialogs {

/**
 * @class ProjectWizardRunEnvWidget
 * @brief Progressive-disclosure Run Environment sub-widget embedded in ProjectWizard Step 3.
 *
 * Displays only a single `Run Environment` combo when `Local Host` is active, and reveals a
 * compact bordered configuration card for Docker, Podman, LXD/LXC, or QEMU Virtual Machine.
 */
class ProjectWizardRunEnvWidget : public QWidget {
  Q_OBJECT

 public:
  explicit ProjectWizardRunEnvWidget(QWidget *parent = nullptr);
  ~ProjectWizardRunEnvWidget() override = default;

  /** @brief Returns the active `ProjectRunEnvironment`. */
  [[nodiscard]] core::ProjectRunEnvironment runEnvironment() const;

  /** @brief Programmatically selects @p env and updates contextual fields. */
  void setRunEnvironment(core::ProjectRunEnvironment env);

  /** @brief Returns the selected container scaffolding mode (Dockerfile / Compose / Both / Existing Image). */
  [[nodiscard]] core::ContainerInitMode containerInitMode() const;

  /** @brief Programmatically selects @p mode in the Docker/Podman setup combo. */
  void setContainerInitMode(core::ContainerInitMode mode);

  /** @brief Returns the pasted or selected container image URI/tag. */
  [[nodiscard]] QString containerImage() const;

  /** @brief Sets the container image field text (marks as user-edited when @p markManual is true). */
  void setContainerImage(const QString &image, bool markManual = true);

  /** @brief Returns the selected LXD/LXC backend mode (`"lxd"` or `"lxc"`). */
  [[nodiscard]] QString lxdBackendMode() const;

  /** @brief Sets the LXD/LXC backend mode (`"lxd"` or `"lxc"`). */
  void setLxdBackendMode(const QString &mode);

  /** @brief Returns the configured LXD/LXC instance name. */
  [[nodiscard]] QString lxdInstanceName() const;

  /** @brief Sets the LXD/LXC instance name. */
  void setLxdInstanceName(const QString &name, bool markManual = true);

  /** @brief Returns the configured LXD remote name. */
  [[nodiscard]] QString lxdRemote() const;

  /** @brief Returns the configured LXD project name. */
  [[nodiscard]] QString lxdProject() const;

  /** @brief Returns the selected QEMU target architecture (`x86_64`, `aarch64`, `riscv64`, `arm`). */
  [[nodiscard]] QString qemuArch() const;

  /** @brief Sets the QEMU target architecture. */
  void setQemuArch(const QString &arch, bool markManual = true);

  /** @brief Returns the configured QEMU GDB stub TCP port. */
  [[nodiscard]] int qemuGdbPort() const;

  /** @brief Sets the QEMU GDB stub TCP port. */
  void setQemuGdbPort(int port);

  /** @brief Returns the configured QEMU forwarded SSH port. */
  [[nodiscard]] int qemuSshPort() const;

  /** @brief Sets the QEMU forwarded SSH port. */
  void setQemuSshPort(int port);

  /** @brief Returns the optional QEMU VM disk image path. */
  [[nodiscard]] QString qemuVmImagePath() const;

  /** @brief Sets the optional QEMU VM disk image path. */
  void setQemuVmImagePath(const QString &path);

  /** @brief Synchronizes non-manual default values when template or project name changes. */
  void syncDefaults(core::ProjectTemplateId tmpl, const QString &projectName);

  /** @brief Copies all Run Environment fields into @p spec. */
  void applyToSpec(core::ProjectScaffoldSpec &spec) const;

 signals:
  /** @brief Emitted whenever any Run Environment selection or input field changes. */
  void changed();

 private:
  QWidget *createContainerPage(QWidget *parent);
  QWidget *createLxdPage(QWidget *parent);
  QWidget *createQemuPage(QWidget *parent);
  void updateContainerModeLabels();
  void updateContextualVisibility();
  void updateHintLabel();

  bool m_manualContainerImage = false;
  bool m_manualLxdInstance = false;
  bool m_manualQemuArch = false;
  bool m_syncing = false;

  QComboBox *m_runEnvCombo{nullptr};
  QFrame *m_detailsCard{nullptr};
  QStackedWidget *m_detailsStack{nullptr};

  // Container (Docker / Podman)
  QComboBox *m_containerImageCombo{nullptr};
  QComboBox *m_containerModeCombo{nullptr};
  QLabel *m_containerHintLabel{nullptr};

  // LXD / LXC
  QComboBox *m_lxdModeCombo{nullptr};
  QLineEdit *m_lxdInstanceEdit{nullptr};
  QWidget *m_lxdRemoteProjectRow{nullptr};
  QFormLayout *m_lxdForm{nullptr};
  QLineEdit *m_lxdRemoteEdit{nullptr};
  QLineEdit *m_lxdProjectEdit{nullptr};
  QLabel *m_lxdHintLabel{nullptr};

  // QEMU VM
  QComboBox *m_qemuArchCombo{nullptr};
  QSpinBox *m_qemuGdbPortSpin{nullptr};
  QSpinBox *m_qemuSshPortSpin{nullptr};
  QLineEdit *m_qemuImageEdit{nullptr};
  QPushButton *m_qemuImageBrowseBtn{nullptr};
  QLabel *m_qemuHintLabel{nullptr};
};

}  // namespace gridlock::ui::dialogs
