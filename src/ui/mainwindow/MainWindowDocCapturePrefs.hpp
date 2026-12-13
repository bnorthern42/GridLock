/**
 * @file MainWindowDocCapturePrefs.hpp
 * @brief Preferences category scroll captures, x86-64 Assembly inspection, and Tutorial dialog screenshot helpers.
 */

#pragma once

#include "MainWindow.hpp"
#include "MainWindowDocCaptureHelpers.hpp"

#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTreeView>
#include <QTreeWidget>

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/models/VariableTreeModel.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/tutorial/TutorialDialog.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"

#include <cstring>
#include <utility>
#include <vector>

namespace gridlock::ui::doc_capture {

inline QString sampleX86AsmDisassembly() {
  return QStringLiteral(
      "0x00401140 <weighted_accumulate+0>:   push  rbp\n"
      "0x00401141 <weighted_accumulate+1>:   mov   rbp, rsp\n"
      "0x00401144 <weighted_accumulate+4>:   sub   rsp, 0x20        ; 32-byte local stack frame\n"
      "0x00401148 <weighted_accumulate+8>:   xor   rax, rax         ; partial sum = 0\n"
      "0x0040114b <weighted_accumulate+11>:  mov   qword [rsp], rax\n"
      "0x0040114f <weighted_accumulate+15>:  mov   qword [rsp+0x10], rdx ; scale = 2\n"
      "0x00401154 <weighted_accumulate+20>:  mov   qword [rsp+0x18], rcx ; bias = 5\n"
      "0x00401159 <weighted_accumulate+25>:  mov   r8, 0x1          ; BUG: starts at 1 instead of 0\n"
      "0x00401160 <weighted_accumulate+32>:  mov   qword [rsp+0x08], r8\n"
      "0x00401165 <weighted_accumulate+37>:  cmp   r8, rsi          ; i < sample_count (4)?\n"
      "0x00401168 <weighted_accumulate+40>:  jge   0x0040117c\n"
      "0x0040116a <weighted_accumulate+42>:  mov   r10, qword [rdi + r8*8]\n"
      "0x0040116e <weighted_accumulate+46>:  add   rax, r10\n"
      "0x00401171 <weighted_accumulate+49>:  mov   qword [rsp], rax\n"
      "0x00401175 <weighted_accumulate+53>:  inc   r8\n"
      "0x00401178 <weighted_accumulate+56>:  mov   qword [rsp+0x08], r8\n"
      "0x0040117a <weighted_accumulate+58>:  jmp   0x00401165\n"
      "0x0040117c <weighted_accumulate+60>:  imul  rax, qword [rsp+0x10]\n"
      "0x00401181 <weighted_accumulate+65>:  add   rax, qword [rsp+0x18]\n"
      "0x00401186 <weighted_accumulate+70>:  leave\n"
      "0x00401187 <weighted_accumulate+71>:  ret");
}

/**
 * @brief Captures every Preferences category tab (including top & bottom scroll states on tall tabs).
 */
inline bool captureAllPreferencesTabs(MainWindow* mw, const QDir& dir, const QString& suffix) {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QColor canvasBg(pal.canvasHex);
  const bool isDark = pal.isDark;
  auto outPath = [&](const QString& base) { return dir.filePath(base + suffix + QStringLiteral(".png")); };

  PreferencesDialog prefsDlg(mw);
  prefsDlg.resize(1120, 680);
  prefsDlg.show();
  QApplication::processEvents();

  // Populate realistic SLURM directives on HPC Integration so its top/bottom captures are rich and informative.
  prefsDlg.parseSlurmBatchScript(QStringLiteral(
      "#!/bin/bash\n#SBATCH --job-name=gridlock_ring_debug\n#SBATCH --partition=gpu-a100\n#SBATCH --account=hpc_devtools\n"
      "#SBATCH --qos=interactive\n#SBATCH --nodes=4\n#SBATCH --ntasks=16\n#SBATCH --ntasks-per-node=4\n#SBATCH --cpus-per-task=8\n"
      "#SBATCH --gres=gpu:a100:4\n#SBATCH --mem=128G\n#SBATCH --time=02:30:00\n#SBATCH --constraint=nvlink\n"
      "#SBATCH --reservation=maint_window\n#SBATCH --chdir=/scratch/hpc/gridlock\n#SBATCH --output=logs/slurm-%j.out\n"
      "#SBATCH --error=logs/slurm-%j.err\nmodule load openmpi/5.0.5 cuda/12.4\n"));

  auto selectCategory = [&](const QString& exactLabel) -> QScrollArea* {
    if (QTreeWidget* tree = prefsDlg.categoryTree()) {
      const auto items = tree->findItems(exactLabel, Qt::MatchExactly | Qt::MatchRecursive, 0);
      if (!items.isEmpty()) tree->setCurrentItem(items.first());
    }
    QApplication::processEvents();
    if (auto* stack = prefsDlg.findChild<QStackedWidget*>()) {
      return qobject_cast<QScrollArea*>(stack->currentWidget());
    }
    return nullptr;
  };

  struct PrefTabSpec {
    QString label;
    QString slug;
    bool captureBottomIfScrollable;
  };
  const std::vector<PrefTabSpec> tabs = {
      {QStringLiteral("Appearance"), QStringLiteral("prefs_appearance"), true},
      {QStringLiteral("Toolbar"), QStringLiteral("prefs_toolbar"), true},
      {QStringLiteral("Editing"), QStringLiteral("prefs_editing"), true},
      {QStringLiteral("Behavior"), QStringLiteral("prefs_behavior"), false},
      {QStringLiteral("Keybindings"), QStringLiteral("prefs_keybindings"), false},
      {QStringLiteral("Debugger"), QStringLiteral("prefs_debugger"), true},
      {QStringLiteral("HPC / Cluster"), QStringLiteral("prefs_hpc_cluster"), false},
      {QStringLiteral("HPC Integration"), QStringLiteral("prefs_hpc_integration"), true},
      {QStringLiteral("Terminal"), QStringLiteral("prefs_terminal"), false},
      {QStringLiteral("Docsets"), QStringLiteral("prefs_docsets"), false},
      {QStringLiteral("Plugins"), QStringLiteral("prefs_plugins"), false},
  };

  for (const auto& tab : tabs) {
    QScrollArea* scroll = selectCategory(tab.label);
    if (scroll && scroll->verticalScrollBar()) {
      scroll->verticalScrollBar()->setValue(0);
    }
    QApplication::processEvents();
    const bool hasScroll = tab.captureBottomIfScrollable && scroll && scroll->verticalScrollBar() &&
                           scroll->verticalScrollBar()->maximum() > 28;
    const QString topName = hasScroll ? (tab.slug + QStringLiteral("_top")) : tab.slug;
    if (!frameStandaloneDialogHiDpi(prefsDlg.grab(), canvasBg, accent, isDark, 2000)
             .save(outPath(topName), "PNG", 88)) {
      return false;
    }
    if (hasScroll) {
      scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
      QApplication::processEvents();
      if (!frameStandaloneDialogHiDpi(prefsDlg.grab(), canvasBg, accent, isDark, 2000)
               .save(outPath(tab.slug + QStringLiteral("_bottom")), "PNG", 88)) {
        return false;
      }
    }
  }

  prefsDlg.close();
  return true;
}

/**
 * @brief Captures x86-64 Assembly `[Registers & ELF Symbols]` inspection and the Interactive Tutorials dialog.
 */
inline bool captureAssemblyAndTutorialsShots(MainWindow* mw, const QDir& dir, const QString& suffix,
                                             const QString& deadlockSrc, int bpLine) {
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QColor canvasBg(pal.canvasHex);
  const bool isDark = pal.isDark;
  auto outPath = [&](const QString& base) { return dir.filePath(base + suffix + QStringLiteral(".png")); };

  // 1. Interactive Tutorials Dialog (with x86-64 Assembly tutorial selected).
  {
    TutorialDialog tutDlg(mw);
    tutDlg.resize(860, 560);
    if (QListWidget* list = tutDlg.tutorialList()) {
      int asmRow = -1;
      for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->text().contains(QStringLiteral("x86-64"), Qt::CaseInsensitive) ||
            list->item(i)->text().contains(QStringLiteral("Assembly"), Qt::CaseInsensitive)) {
          asmRow = i;
          break;
        }
      }
      if (asmRow >= 0) list->setCurrentRow(asmRow);
    }
    tutDlg.show();
    QApplication::processEvents();
    if (!frameStandaloneDialogHiDpi(tutDlg.grab(), canvasBg, accent, isDark, 1760)
             .save(outPath(QStringLiteral("interactive_tutorials_dialog")), "PNG", 88)) {
      return false;
    }
    tutDlg.close();
  }

  // 2. x86-64 Assembly Registers & ELF Symbols workspace spotlight (`tutorial/x86_64_asm_demo.s`).
  const QString asmSrc = QDir::current().exists(QStringLiteral("tutorial/x86_64_asm_demo.s"))
                             ? QDir::current().filePath(QStringLiteral("tutorial/x86_64_asm_demo.s"))
                             : QDir(QStringLiteral("..")).filePath(QStringLiteral("tutorial/x86_64_asm_demo.s"));
  if (auto* tabMgr = mw->editorTabManager(); tabMgr && QFileInfo::exists(asmSrc)) {
    mw->setWorkspacePerspective(QStringLiteral("Debug"));
    tabMgr->clearAllTabs();
    if (auto* sv = tabMgr->openFile(asmSrc)) {
      if (!sv->hasBreakpoint(117)) sv->toggleBreakpoint(117);
      sv->highlightExecutionLine(117);
      sv->setCursorPosition(117, 0);
      sv->centerCursor();
    }
    if (auto* disasm = mw->disassemblyView()) {
      disasm->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
      disasm->setGraphMode(false);
      disasm->updateDisassembly(sampleX86AsmDisassembly());
      disasm->setRankAddresses({{0, 0x00401159ULL}});
      disasm->seekToAddress(0x00401159ULL);
    }
    if (auto* csDock = mw->callStackDockWidget()) {
      csDock->setMergedMode(false);
      StackFrameEntry f0; f0.level = 0; f0.function = QStringLiteral("weighted_accumulate");
      f0.file = QStringLiteral("tutorial/x86_64_asm_demo.s"); f0.line = 117; f0.address = 0x00401159ULL;
      StackFrameEntry f1; f1.level = 1; f1.function = QStringLiteral("main");
      f1.file = QStringLiteral("tutorial/x86_64_asm_demo.s"); f1.line = 157; f1.address = 0x004011b2ULL;
      csDock->setStackFrames({f0, f1}, 0);
    }
    mw->selectBottomToolGroup(QStringLiteral("Debug"));
    if (auto* memView = mw->memView()) {
      if (auto* tabs = mw->findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) tabs->setCurrentWidget(memView);
      QByteArray stackBytes(64, '\0');
      auto put64 = [&](int off, uint64_t v) { std::memcpy(stackBytes.data() + off, &v, sizeof(v)); };
      put64(0, 0ULL); put64(8, 1ULL); put64(16, 2ULL); put64(24, 5ULL);
      put64(32, 0x7fffffffddb0ULL); put64(40, 0x004011b2ULL);
      memView->clearTypedStructOverlay();
      memView->setSourceModeLabel(QStringLiteral("LIVE $rsp (x86-64 STACK)"));
      memView->setMemoryData(QStringLiteral("0x7fffffffdd80"), stackBytes);
      if (auto* addrEd = memView->findChild<QLineEdit*>()) addrEd->setText(QStringLiteral("0x7fffffffdd80"));
    }
    core::ElfBinaryInspector asmElf;
    const QString asmBin = QDir::current().exists(QStringLiteral("builddir/x86_64_asm_demo"))
                               ? QDir::current().filePath(QStringLiteral("builddir/x86_64_asm_demo"))
                               : (QDir::current().exists(QStringLiteral("x86_64_asm_demo"))
                                      ? QDir::current().filePath(QStringLiteral("x86_64_asm_demo"))
                                      : QDir(QStringLiteral("..")).filePath(QStringLiteral("builddir/x86_64_asm_demo")));
    const bool hasAsmElf = QFileInfo::exists(asmBin) && asmElf.loadFile(asmBin);
    if (auto* varDock = mw->variablesDockWidget()) {
      varDock->setFocusedRank(0, 1);
      if (hasAsmElf) varDock->setElfInspector(&asmElf);
      if (auto* varModel = varDock->variableModel()) {
        varModel->onLocalsUpdated(0, 0, QJsonArray{});
      }
      varDock->setMemoryReader([](int, uint64_t addr, int len) -> QByteArray {
        QByteArray buf(len, '\0');
        auto writeU64 = [&](int off, uint64_t v) {
          if (off + 8 <= buf.size()) std::memcpy(buf.data() + off, &v, sizeof(v));
        };
        if (addr == 0x7fffffffdd80ULL) {
          writeU64(0, 0ULL);      // [rsp+0x00] partial sum
          writeU64(8, 1ULL);      // [rsp+0x08] loop index r8 = 1 (bug!)
          writeU64(16, 2ULL);     // [rsp+0x10] scale_factor = 2
          writeU64(24, 5ULL);     // [rsp+0x18] bias_offset = 5
          writeU64(32, 0x7fffffffddb0ULL);
          writeU64(40, 0x004011b2ULL);
        } else {
          writeU64(0, 10ULL);
          writeU64(8, 20ULL);
        }
        return buf;
      });
      const QList<std::pair<QString, QString>> asmRegs = {
          {QStringLiteral("rax"), QStringLiteral("0x0000000000000000")},
          {QStringLiteral("rbx"), QStringLiteral("0x0000000000000000")},
          {QStringLiteral("rcx"), QStringLiteral("0x0000000000000005")},
          {QStringLiteral("rdx"), QStringLiteral("0x0000000000000002")},
          {QStringLiteral("rsi"), QStringLiteral("0x0000000000000004")},
          {QStringLiteral("rdi"), QStringLiteral("0x0000000000404020")},
          {QStringLiteral("r8"), QStringLiteral("0x0000000000000001")},
          {QStringLiteral("rbp"), QStringLiteral("0x00007fffffffdda0")},
          {QStringLiteral("rsp"), QStringLiteral("0x00007fffffffdd80")},
          {QStringLiteral("rip"), QStringLiteral("0x0000000000401159")},
          {QStringLiteral("eflags"), QStringLiteral("0x0000000000000246")},
      };
      varDock->updateAssemblyInspectionContext(0, true, core::hpc::CpuArch::X86_64, asmRegs);
      if (auto* tree = varDock->findChild<QTreeView*>()) tree->expandAll();
      if (auto* varDockW = mw->findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
        varDockW->show();
        varDockW->raise();
      }
      clearAllEditorDiagnostics(mw);
      QApplication::processEvents();
      QWidget* varDockW = mw->findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
      const QRect focusRect = widgetRectInWindow(varDockW ? varDockW : static_cast<QWidget*>(varDock), mw, 6);
      if (!renderSpotlightOverlay(mw->grab(), focusRect, accent, isDark)
               .save(outPath(QStringLiteral("asm_registers_elf_symbols")), "PNG", 88)) {
        varDock->setElfInspector(nullptr);
        return false;
      }
      varDock->setElfInspector(nullptr);
      varDock->setMemoryReader({});
      if (auto* varModel = varDock->variableModel()) varModel->clearAssemblyInspectionGroup();
    }
    if (!deadlockSrc.isEmpty()) {
      tabMgr->clearAllTabs();
      tabMgr->openFile(deadlockSrc);
      if (auto* sv = mw->sourceCodeView()) {
        if (!sv->hasBreakpoint(18)) sv->toggleBreakpoint(18);
        sv->setConditionalBreakpoint(bpLine, QStringLiteral("rank == 0"));
        sv->highlightExecutionLine(bpLine);
        sv->setCursorPosition(bpLine, 0);
        sv->centerCursor();
      }
    }
  }
  return true;
}

}  // namespace gridlock::ui::doc_capture
