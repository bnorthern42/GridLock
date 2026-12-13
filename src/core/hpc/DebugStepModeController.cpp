#include "DebugStepModeController.hpp"

#include <QFileInfo>

namespace gridlock::core {

bool DebugStepModeController::isSourcelessFrame(
    const QString& rawFullname,
    const std::vector<utils::SourceSubstitution>& substitutions,
    QString* remappedOut) {
  const QString trimmed = rawFullname.trimmed();
  if (trimmed.isEmpty() || trimmed == QLatin1String("??") ||
      (trimmed.startsWith(QLatin1Char('<')) && trimmed.endsWith(QLatin1Char('>')))) {
    if (remappedOut) remappedOut->clear();
    return true;
  }

  const QString remapped = utils::SourcePathMapper::remapPath(trimmed, substitutions);
  if (remappedOut) *remappedOut = remapped;

  const QFileInfo fi(remapped);
  return !(fi.exists() && fi.isFile());
}

bool DebugStepModeController::isAssemblySourceFile(const QString& path) {
  const QString ext = QFileInfo(path.trimmed()).suffix().toLower();
  return ext == QLatin1String("s") || ext == QLatin1String("asm") || ext == QLatin1String("inc");
}

bool DebugStepModeController::updateForStoppedFrame(
    const QString& rawFullname,
    int line,
    const std::vector<utils::SourceSubstitution>& substitutions) {
  QString remapped;
  const bool sourceless = (line < 0) || isSourcelessFrame(rawFullname, substitutions, &remapped);
  m_isSourcelessFrame = sourceless;
  m_isAssemblySourceFrame = !sourceless && isAssemblySourceFile(remapped);
  m_assemblyStepMode = m_isSourcelessFrame || m_isAssemblySourceFrame;
  m_resolvedSourcePath = sourceless ? QString() : remapped;
  return m_assemblyStepMode;
}

QString DebugStepModeController::miCommandFor(StepAction action) const {
  if (m_assemblyStepMode) {
    return (action == StepAction::StepInto)
               ? QStringLiteral("-exec-step-instruction")
               : QStringLiteral("-exec-next-instruction");
  }
  return (action == StepAction::StepInto)
             ? QStringLiteral("-exec-step")
             : QStringLiteral("-exec-next");
}

}  // namespace gridlock::core
