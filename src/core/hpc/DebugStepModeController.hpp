/// @file DebugStepModeController.hpp
/// @brief Tracks whether the active stopped debug frame is sourceless or in an assembly source file and routes Step Into / Step Over commands to instruction-level GDB/MI stepping accordingly.

#pragma once

#include <QString>
#include <vector>

#include "../utils/SourcePathMapper.hpp"

namespace gridlock::core {

/// @brief Stateful stepping granularity router for stopped debugger frames.
/// @par State & Protocol Invariants
/// Automatically switches `StepInto` and `StepOver` to `-exec-step-instruction` and
/// `-exec-next-instruction` whenever the active frame maps to a stripped or missing source file
/// (`m_isSourcelessFrame`) or to an assembly source file (`.s`, `.S`, `.asm`, `.inc`), restoring
/// source-line stepping once execution returns to a local C/C++/Fortran frame.
class DebugStepModeController {
 public:
  /// @brief User-initiated step direction mapped by `miCommandFor()`.
  enum class StepAction {
    /// @brief Step into function calls (`-exec-step` or `-exec-step-instruction`).
    StepInto,
    /// @brief Step over function calls (`-exec-next` or `-exec-next-instruction`).
    StepOver,
  };

  /// @brief Returns true if `rawFullname` is empty, synthetic (`<...>`), or absent on disk after applying DWARF build-prefix `substitutions`.
  /// @param rawFullname Frame source path reported by the debugger backend.
  /// @param substitutions Active DWARF build-prefix remapping rules.
  /// @param remappedOut Optional output receiving the resolved local source path.
  /// @returns True when the frame has no readable local source file.
  [[nodiscard]] static bool isSourcelessFrame(
      const QString& rawFullname,
      const std::vector<utils::SourceSubstitution>& substitutions,
      QString* remappedOut = nullptr);

  /// @brief Returns true when `path` carries an assembly source extension (`.s`, `.S`, `.asm`, or `.inc`).
  [[nodiscard]] static bool isAssemblySourceFile(const QString& path);

  /// @brief Recomputes instruction-stepping state for a stopped frame `(rawFullname, line)` using `substitutions`.
  /// @param rawFullname Frame source path reported by the debugger backend.
  /// @param line 1-based line number (`< 0` forces sourceless mode).
  /// @param substitutions Active DWARF build-prefix remapping rules.
  /// @returns Updated `isAssemblyStepMode()` state.
  bool updateForStoppedFrame(const QString& rawFullname,
                             int line,
                             const std::vector<utils::SourceSubstitution>& substitutions);

  /// @brief Returns true when stepping routes to instruction granularity.
  [[nodiscard]] bool isAssemblyStepMode() const noexcept { return m_assemblyStepMode; }
  /// @brief Returns true when the active frame has no existing local source file.
  [[nodiscard]] bool isSourcelessFrame() const noexcept { return m_isSourcelessFrame; }
  /// @brief Returns true when the active frame maps to an assembly source file.
  [[nodiscard]] bool isAssemblySourceFrame() const noexcept { return m_isAssemblySourceFrame; }
  /// @brief Returns the remapped local source path from the most recent stop (empty if sourceless).
  [[nodiscard]] QString resolvedSourcePath() const { return m_resolvedSourcePath; }

  /// @brief Resets back to source-level stepping on session stop or exit.
  void reset() noexcept {
    m_assemblyStepMode = false;
    m_isSourcelessFrame = false;
    m_isAssemblySourceFrame = false;
    m_resolvedSourcePath.clear();
  }

  /// @brief Returns the GDB/MI stepping command for `action` under the active mode (`-exec-step-instruction`/`-exec-next-instruction` vs. `-exec-step`/`-exec-next`).
  [[nodiscard]] QString miCommandFor(StepAction action) const;

 private:
  bool m_assemblyStepMode = false;
  bool m_isSourcelessFrame = false;
  bool m_isAssemblySourceFrame = false;
  QString m_resolvedSourcePath;
};

}  // namespace gridlock::core
