/**
 * @file WorkspaceTrustBannerWidget.cpp
 * @brief Shared untrusted-workspace warning banner implementation.
 */

#include "WorkspaceTrustBannerWidget.hpp"

#include "../../../core/managers/ConfigManager.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

namespace gridlock::ui {

WorkspaceTrustBannerWidget::WorkspaceTrustBannerWidget(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("launchConfigTrustBanner"));
  setFrameShape(QFrame::StyledPanel);

  auto* lay = new QHBoxLayout(this);
  lay->setContentsMargins(8, 6, 8, 6);
  lay->setSpacing(8);

  m_messageLabel = new QLabel(
      tr("Workspace is untrusted. Static manifest browsing is enabled, but running tool probes, "
         "autoreconf, ./configure, make, cargo, odin, zig, or custom build scripts requires "
         "trusting this workspace."),
      this);
  m_messageLabel->setObjectName(QStringLiteral("launchConfigTrustLabel"));
  m_messageLabel->setWordWrap(true);

  m_trustBtn = new QPushButton(tr("Trust Workspace"), this);
  m_trustBtn->setObjectName(QStringLiteral("launchConfigTrustBtn"));
  m_trustBtn->setAccessibleName(tr("Trust this workspace for build tools and launch probes"));
  connect(m_trustBtn, &QPushButton::clicked, this, &WorkspaceTrustBannerWidget::onTrustClicked);

  lay->addWidget(m_messageLabel, 1);
  lay->addWidget(m_trustBtn);

  core::ConfigManager::instance().registerWorkspaceTrustListener(
      this, [this](const QString&, bool) {
        if (!m_workspaceRoot.isEmpty()) {
          setWorkspaceTrusted(isWorkspaceTrusted());
        }
      });
}

void WorkspaceTrustBannerWidget::setWorkspaceRoot(const QString& workspaceRoot) {
  m_workspaceRoot = workspaceRoot.trimmed();
  setWorkspaceTrusted(isWorkspaceTrusted());
}

void WorkspaceTrustBannerWidget::setWorkspaceTrusted(bool trusted) {
  setVisible(!trusted);
}

void WorkspaceTrustBannerWidget::setContextMessage(const QString& message) {
  if (m_messageLabel && !message.trimmed().isEmpty()) {
    m_messageLabel->setText(message);
  }
}

bool WorkspaceTrustBannerWidget::isWorkspaceTrusted() const {
  if (m_workspaceRoot.isEmpty()) return false;
  return core::ConfigManager::instance().isWorkspaceTrusted(m_workspaceRoot);
}

void WorkspaceTrustBannerWidget::onTrustClicked() {
  if (m_workspaceRoot.isEmpty()) return;
  core::ConfigManager::instance().trustWorkspace(m_workspaceRoot);
  setWorkspaceTrusted(true);
  emit workspaceTrusted(m_workspaceRoot);
}

}  // namespace gridlock::ui
