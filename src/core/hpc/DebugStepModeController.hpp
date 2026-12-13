#pragma once

#include <QString>
#include <vector>

#include "../utils/SourcePathMapper.hpp"

namespace gridlock::core {

/**
 * @brief Tracks whether the active stopped debug frame lacks a local source file
 *        and routes Step Into / Step Over commands to instruction-level GDB/MI
 *        stepping until execution returns to a frame with an existing source file.
 */
class DebugStepModeController {
 public:
  enum class StepAction {
    StepInto,
    StepOver,
  };

  /**
   * @brief Evaluates whether @p rawFullname resolves to an existing local source file
   *        after applying @p substitutions.
   *
   * @param rawFullname DWARF `fullname` reported by the debugger frame.
   * @param substitutions Active DWARF build-prefix -> local directory rules.
   * @param remappedOut Optional output receiving the remapped path.
   * @return `true` if the frame is sourceless (empty, synthetic `<...>`, or missing on disk).
   */
  [[nodiscard]] static bool isSourcelessFrame(
      const QString& rawFullname,
      const std::vector<utils::SourceSubstitution>& substitutions,
      QString* remappedOut = nullptr);

  /** @brief Returns `true` when @p path has an assembly source extension (`.s`, `.S`, `.asm`, `.inc`). */
  [[nodiscard]] static bool isAssemblySourceFile(const QString& path);

  /**
   * @brief Updates `assembly_step_mode` for a newly stopped frame.
   *
   * Enables instruction-level stepping both for sourceless frames (stripped binaries,
   * system libraries) and for assembly source files (`.s`, `.S`, `.asm`).
   *
   * @param rawFullname DWARF `fullname` reported in `*stopped`.
   * @param line Source line reported in `*stopped` (negative values force sourceless mode).
   * @param substitutions Active source-path remapping rules.
   * @return Current `isAssemblyStepMode()` state (`true` when sourceless or in assembly source).
   */
  bool updateForStoppedFrame(const QString& rawFullname,
                             int line,
                             const std::vector<utils::SourceSubstitution>& substitutions);

  /** @brief Returns `true` when stepping is automatically routed to instruction granularity. */
  [[nodiscard]] bool isAssemblyStepMode() const noexcept { return m_assemblyStepMode; }

  /** @brief Returns `true` when the active frame has no local source file on disk. */
  [[nodiscard]] bool isSourcelessFrame() const noexcept { return m_isSourcelessFrame; }

  /** @brief Returns `true` when the active frame maps to an existing assembly source file (`.s`/`.S`/`.asm`). */
  [[nodiscard]] bool isAssemblySourceFrame() const noexcept { return m_isAssemblySourceFrame; }

  /** @brief Returns the remapped source path from the most recent stopped frame (empty if sourceless). */
  [[nodiscard]] QString resolvedSourcePath() const { return m_resolvedSourcePath; }

  /** @brief Resets back to normal source-level stepping (e.g. on session stop/exit). */
  void reset() noexcept {
    m_assemblyStepMode = false;
    m_isSourcelessFrame = false;
    m_isAssemblySourceFrame = false;
    m_resolvedSourcePath.clear();
  }

  /**
   * @brief Returns the GDB/MI stepping command for @p action under the current mode:
   *        - Assembly step mode: `-exec-step-instruction` / `-exec-next-instruction`
   *        - Source step mode: `-exec-step` / `-exec-next`
   */
  [[nodiscard]] QString miCommandFor(StepAction action) const;

 private:
  bool m_assemblyStepMode = false;
  bool m_isSourcelessFrame = false;
  bool m_isAssemblySourceFrame = false;
  QString m_resolvedSourcePath;
};

}  // namespace gridlock::core
