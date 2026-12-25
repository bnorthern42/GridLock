/**
 * @file GitBisectTab.hpp
 * @brief Dedicated Git Bisect tab with interactive bisect controls and live bisect log/output.
 */

#pragma once

#include "../../../core/git/GitPowerOpsService.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>

class QFrame;
class QLabel;
class QPlainTextEdit;
class QProcess;
class QPushButton;

namespace gridlock::ui {

/**
 * @class GitBisectTab
 * @brief Dedicated tab for starting, stepping, resetting, and inspecting a git bisect session.
 */
class GitBisectTab final : public QWidget {
  Q_OBJECT

 public:
  explicit GitBisectTab(QWidget* parent = nullptr);
  ~GitBisectTab() override;

  void setRepositoryRoot(const QString& repoRoot, bool loadNow = true);
  [[nodiscard]] QString repositoryRoot() const { return m_repoRoot; }

  void refresh();
  void scheduleRefresh();
  void startBisectAt(const QString& badCommit = QStringLiteral("HEAD"));
  void reloadStyle();

  [[nodiscard]] bool isBisectActive() const noexcept { return m_bisectState.active; }
  [[nodiscard]] QFrame* bisectBar() const noexcept { return m_bisectBar; }
  [[nodiscard]] QLabel* bisectStatusLabel() const noexcept { return m_bisectStatusLabel; }
  [[nodiscard]] QPlainTextEdit* logView() const noexcept { return m_logView; }
  [[nodiscard]] core::git::GitPowerOpsService* powerOps() const noexcept { return m_powerOps; }

 signals:
  void bisectStateChanged(bool active, const QString& summary);
  void bisectMutatedHistory();
  void statusMessage(const QString& message);

 private:
  void refreshBisectLog();
  void updateBisectUi(const core::git::GitBisectState& state);

  QString m_repoRoot;
  uint64_t m_generation = 1;
  bool m_refreshScheduled = false;
  bool m_bisectInFlight = false;
  core::git::GitPowerOpsService* m_powerOps = nullptr;
  core::git::GitBisectState m_bisectState;
  QPointer<QProcess> m_logProc;

  QFrame* m_bisectBar = nullptr;
  QLabel* m_bisectStatusLabel = nullptr;
  QPushButton* m_bisectStartBtn = nullptr;
  QPushButton* m_bisectGoodBtn = nullptr;
  QPushButton* m_bisectBadBtn = nullptr;
  QPushButton* m_bisectSkipBtn = nullptr;
  QPushButton* m_bisectResetBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QPlainTextEdit* m_logView = nullptr;
  QLabel* m_statusLabel = nullptr;
};

}  // namespace gridlock::ui
