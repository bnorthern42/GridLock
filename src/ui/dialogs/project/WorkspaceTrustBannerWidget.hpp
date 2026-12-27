#pragma once

/**
 * @file WorkspaceTrustBannerWidget.hpp
 * @brief Shared untrusted-workspace warning banner reused across all embedded build-provider
 *        settings sections in `LaunchConfigDialog`.
 */

#include <QFrame>
#include <QString>

class QLabel;
class QPushButton;

namespace gridlock::ui {

/// @brief Shared warning banner shown when the active workspace is untrusted for subprocess probes/builds.
class WorkspaceTrustBannerWidget : public QFrame {
  Q_OBJECT

 public:
  explicit WorkspaceTrustBannerWidget(QWidget* parent = nullptr);

  /// @brief Sets the workspace root that will be trusted when the user clicks `Trust Workspace`.
  void setWorkspaceRoot(const QString& workspaceRoot);

  /// @brief Updates banner visibility from @p trusted (hidden when trusted, shown when untrusted).
  void setWorkspaceTrusted(bool trusted);

  /// @brief Updates the contextual explanation text displayed inside the banner.
  void setContextMessage(const QString& message);

  /// @brief Returns true when the configured workspace root is currently trusted in `ConfigManager`.
  [[nodiscard]] bool isWorkspaceTrusted() const;

 signals:
  /// @brief Emitted after the user grants workspace trust via the banner button.
  void workspaceTrusted(const QString& workspaceRoot);

 private:
  void onTrustClicked();
  void applyThemeStyle();

  QString m_workspaceRoot;
  QLabel* m_iconLabel = nullptr;
  QLabel* m_warningPrefixLabel = nullptr;
  QLabel* m_messageLabel = nullptr;
  QPushButton* m_trustBtn = nullptr;
};

}  // namespace gridlock::ui
