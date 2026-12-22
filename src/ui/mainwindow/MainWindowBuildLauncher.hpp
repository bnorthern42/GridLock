/**
 * @file MainWindowBuildLauncher.hpp
 * @brief Non-QObject collaborator handling build, clean, rebuild, reconfigure, and compile orchestration.
 */

#pragma once

#include <QString>
#include <QVector>

#include <functional>

namespace gridlock::core {
struct CompilerDiagnostic;
}  // namespace gridlock::core

namespace gridlock::ui {

class MainWindow;
struct MainWindowState;

/** @brief Orchestrates build-system detection, pre-flight compilation, and Build Diagnostics dispatch. */
class MainWindowBuildLauncher {
 public:
  MainWindowBuildLauncher(MainWindow& mw, MainWindowState& state) noexcept
      : m_mw(mw), m_state(state) {}

  static QString ensureWritableTutorialBinaryPath(const QString& sourcePath);
  static QString makeBinaryStamp(const QString& binPath, const QString& curFile);

  bool flushModifiedEditorsBeforeBuild();
  void ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete);
  bool ensureTargetBinaryCompiled();

  [[nodiscard]] QString detectBuildSystem(const QString& targetPath) const;
  [[nodiscard]] QString buildCommandForPath(const QString& targetPath) const;
  [[nodiscard]] QString cleanCommandForPath(const QString& targetPath) const;
  void pushBuildDiagnosticsToEditors(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);

  bool buildTargetWorkflow();
  bool cleanTargetWorkflow();
  bool rebuildTargetWorkflow();
  bool reconfigureTargetWorkflow();

 private:
  MainWindow& m_mw;
  MainWindowState& m_state;
};

}  // namespace gridlock::ui
