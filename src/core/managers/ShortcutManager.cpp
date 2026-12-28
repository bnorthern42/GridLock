/**
 * @file ShortcutManager.cpp
 * @brief Implementation of the multi-stroke keyboard chord state machine and debugger shortcuts.
 *
 * Registers standard execution control bindings (F5 Continue, F9 Toggle Breakpoint,
 * F10 Step Over, F11 Step Into, Alt+R Launch), editor shortcuts (Alt+B Toggle Git Blame),
 * and split-pane focus chords (Ctrl+W, H and Ctrl+W, L), while ensuring unmodified
 * printable keys inside text inputs are never swallowed.
 */

#include "ShortcutManager.hpp"

#include <utility>

#include <QDebug>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>

#include "ConfigManager.hpp"

namespace gridlock::core {

QString ShortcutManager::sanitizeActionLabel(const QString& rawText) {
  QString out;
  out.reserve(rawText.size());
  for (int i = 0; i < rawText.size(); ++i) {
    if (rawText[i] == QLatin1Char('&')) {
      if (i + 1 < rawText.size() && rawText[i + 1] == QLatin1Char('&')) {
        out.append(QLatin1Char('&'));
        ++i;
      } else if (i > 0 && i + 1 < rawText.size() && rawText[i - 1].isSpace() && rawText[i + 1].isSpace()) {
        out.append(QLatin1Char('&'));
      }
      continue;
    }
    out.append(rawText[i] == QLatin1Char('_') ? QLatin1Char(' ') : rawText[i]);
  }
  out = out.simplified();
  if (out.endsWith(QStringLiteral("..."))) out.chop(3);
  return out.trimmed();
}

QStringList ShortcutManager::canonicalCategories() {
  return {
      QStringLiteral("File & Project"),
      QStringLiteral("Edit & Selection"),
      QStringLiteral("Navigation & Search"),
      QStringLiteral("View & Layout"),
      QStringLiteral("Build & Run"),
      QStringLiteral("Debug & Breakpoints"),
      QStringLiteral("MPI / HPC"),
      QStringLiteral("Disassembly & Memory"),
      QStringLiteral("Git"),
      QStringLiteral("Refactor"),
      QStringLiteral("Org"),
      QStringLiteral("Terminal & Docs"),
      QStringLiteral("Plugins"),
  };
}

QString ShortcutManager::classifyCategory(const QString& id,
                                          const QString& rawCategory,
                                          const QString& label,
                                          bool isPlugin) {
  const QString idLow = id.trimmed().toLower();
  const QString catLow = rawCategory.trimmed().toLower();
  const QString lblLow = label.trimmed().toLower();

  if (isPlugin || idLow.startsWith(QStringLiteral("plugin.")) ||
      idLow.startsWith(QStringLiteral("actionplugin")) ||
      catLow.contains(QStringLiteral("plugin")) ||
      lblLow.contains(QStringLiteral("plugin"))) {
    return QStringLiteral("Plugins");
  }
  if (idLow.startsWith(QStringLiteral("org.")) || catLow == QLatin1String("org")) {
    return QStringLiteral("Org");
  }
  if (idLow.contains(QStringLiteral("refactor")) || idLow.contains(QStringLiteral("quick_fix")) ||
      idLow.contains(QStringLiteral("signature_help")) || lblLow.contains(QStringLiteral("refactor")) ||
      lblLow.contains(QStringLiteral("quick fix")) || lblLow.contains(QStringLiteral("extract")) ||
      lblLow.contains(QStringLiteral("rename symbol"))) {
    return QStringLiteral("Refactor");
  }
  if (idLow.startsWith(QStringLiteral("git.")) || idLow.contains(QStringLiteral("git")) ||
      idLow.contains(QStringLiteral("vcs")) || catLow == QLatin1String("vcs") ||
      catLow == QLatin1String("git") || lblLow.contains(QStringLiteral("git ")) ||
      lblLow.contains(QStringLiteral("git blame")) || lblLow.contains(QStringLiteral("worktree")) ||
      lblLow.contains(QStringLiteral("bisect")) || lblLow.contains(QStringLiteral("stash"))) {
    return QStringLiteral("Git");
  }
  if (idLow.contains(QStringLiteral("disasm")) || idLow.contains(QStringLiteral("disassembly")) ||
      idLow.contains(QStringLiteral("memory")) || idLow.contains(QStringLiteral("memview")) ||
      idLow.contains(QStringLiteral("patch")) || idLow.contains(QStringLiteral("binary")) ||
      idLow.contains(QStringLiteral("pointergraph")) || idLow.contains(QStringLiteral("structlayout")) ||
      idLow.contains(QStringLiteral("register")) || idLow.contains(QStringLiteral("decompiler")) ||
      lblLow.contains(QStringLiteral("disassembl")) || lblLow.contains(QStringLiteral("binary")) ||
      lblLow.contains(QStringLiteral("memory")) || lblLow.contains(QStringLiteral("pointer graph")) ||
      lblLow.contains(QStringLiteral("struct layout"))) {
    return QStringLiteral("Disassembly & Memory");
  }
  if (idLow.contains(QStringLiteral("mpi")) || idLow.contains(QStringLiteral("slurm")) ||
      idLow.contains(QStringLiteral("spack")) || idLow.contains(QStringLiteral("openmp")) ||
      idLow.contains(QStringLiteral("caliper")) || idLow.contains(QStringLiteral("arrayplot")) ||
      idLow.contains(QStringLiteral("timingplot")) || idLow.contains(QStringLiteral("serverrack")) ||
      idLow.contains(QStringLiteral("rank")) || lblLow.contains(QStringLiteral("mpi")) ||
      lblLow.contains(QStringLiteral("slurm")) || lblLow.contains(QStringLiteral("spack")) ||
      lblLow.contains(QStringLiteral("openmp")) || lblLow.contains(QStringLiteral("array plot")) ||
      lblLow.contains(QStringLiteral("timing plot")) || lblLow.contains(QStringLiteral("server rack"))) {
    return QStringLiteral("MPI / HPC");
  }
  if (idLow.contains(QStringLiteral("build")) || idLow.contains(QStringLiteral("compile")) ||
      idLow.contains(QStringLiteral("run_without_debugger")) || idLow.contains(QStringLiteral("launch_session")) ||
      idLow.contains(QStringLiteral("runtarget")) || idLow.contains(QStringLiteral("cmake")) ||
      idLow.contains(QStringLiteral("meson")) || idLow.contains(QStringLiteral("bazel")) ||
      lblLow.contains(QStringLiteral("build")) || lblLow.contains(QStringLiteral("rebuild")) ||
      lblLow.contains(QStringLiteral("run without debugger")) || lblLow.contains(QStringLiteral("launch"))) {
    return QStringLiteral("Build & Run");
  }
  if (idLow.startsWith(QStringLiteral("debug.")) || catLow.startsWith(QStringLiteral("debug")) ||
      idLow.contains(QStringLiteral("breakpoint")) || idLow.contains(QStringLiteral("watch")) ||
      idLow.contains(QStringLiteral("attach")) || idLow.contains(QStringLiteral("checkpoint")) ||
      idLow.contains(QStringLiteral("eventpoint")) || idLow.contains(QStringLiteral("signal")) ||
      idLow.contains(QStringLiteral("step")) || idLow.contains(QStringLiteral("continue")) ||
      idLow.contains(QStringLiteral("pause")) || idLow.contains(QStringLiteral("executioncontrol")) ||
      lblLow.contains(QStringLiteral("breakpoint")) || lblLow.contains(QStringLiteral("debug")) ||
      lblLow.contains(QStringLiteral("step ")) || lblLow.contains(QStringLiteral("watch"))) {
    return QStringLiteral("Debug & Breakpoints");
  }
  if (idLow.startsWith(QStringLiteral("docs.")) || idLow.contains(QStringLiteral("terminal")) ||
      idLow.contains(QStringLiteral("manual")) || idLow.contains(QStringLiteral("docset")) ||
      idLow.contains(QStringLiteral("tutorial")) || idLow.contains(QStringLiteral("calculator")) ||
      catLow == QLatin1String("help") || lblLow.contains(QStringLiteral("terminal")) ||
      lblLow.contains(QStringLiteral("documentation")) || lblLow.contains(QStringLiteral("reference manual")) ||
      lblLow.contains(QStringLiteral("about")) || lblLow.contains(QStringLiteral("tutorial")) ||
      lblLow.contains(QStringLiteral("calculator"))) {
    return QStringLiteral("Terminal & Docs");
  }
  if (idLow.startsWith(QStringLiteral("nav.")) || idLow.contains(QStringLiteral("hierarchy")) ||
      idLow.contains(QStringLiteral("commandpalette")) || idLow.contains(QStringLiteral("quickopen")) ||
      idLow.contains(QStringLiteral("gotosymbol")) || idLow.contains(QStringLiteral("goto")) ||
      idLow.contains(QStringLiteral("search")) || idLow.contains(QStringLiteral("find")) ||
      idLow.contains(QStringLiteral("replace")) || idLow.contains(QStringLiteral("switch_header")) ||
      catLow.startsWith(QStringLiteral("nav")) || lblLow.contains(QStringLiteral("find")) ||
      lblLow.contains(QStringLiteral("replace")) || lblLow.contains(QStringLiteral("search")) ||
      lblLow.contains(QStringLiteral("go to")) || lblLow.contains(QStringLiteral("navigate")) ||
      lblLow.contains(QStringLiteral("command palette")) || lblLow.contains(QStringLiteral("quick open")) ||
      lblLow.contains(QStringLiteral("switch header"))) {
    return QStringLiteral("Navigation & Search");
  }
  if (idLow.startsWith(QStringLiteral("edit.")) || idLow.startsWith(QStringLiteral("editor.")) ||
      catLow == QLatin1String("edit") || lblLow.contains(QStringLiteral("fold")) ||
      lblLow.contains(QStringLiteral("format")) || lblLow.contains(QStringLiteral("snippet")) ||
      lblLow.contains(QStringLiteral("undo")) || lblLow.contains(QStringLiteral("redo"))) {
    return QStringLiteral("Edit & Selection");
  }
  if (idLow.startsWith(QStringLiteral("file.")) || catLow == QLatin1String("file") ||
      idLow.contains(QStringLiteral("project")) || idLow.contains(QStringLiteral("session")) ||
      idLow.contains(QStringLiteral("workspace")) || idLow.contains(QStringLiteral("preferences")) ||
      idLow.contains(QStringLiteral("settings")) || idLow.contains(QStringLiteral("trust")) ||
      idLow.contains(QStringLiteral("quit")) || lblLow.contains(QStringLiteral("save")) ||
      lblLow.contains(QStringLiteral("open ")) || lblLow.contains(QStringLiteral("project"))) {
    return QStringLiteral("File & Project");
  }
  return QStringLiteral("View & Layout");
}

bool ShortcutManager::scopesOverlap(const QString& scopeA, const QString& scopeB) noexcept {
  QStringView a = QStringView(scopeA).trimmed();
  if (a.isEmpty()) a = u"Global";
  QStringView b = QStringView(scopeB).trimmed();
  if (b.isEmpty()) b = u"Global";
  if (a.compare(b, Qt::CaseInsensitive) == 0) return true;
  if (a.compare(u"Global", Qt::CaseInsensitive) == 0) return true;
  if (b.compare(u"Global", Qt::CaseInsensitive) == 0) return true;
  if ((a.compare(u"Editor", Qt::CaseInsensitive) == 0 && b.compare(u"Editor Org", Qt::CaseInsensitive) == 0) ||
      (b.compare(u"Editor", Qt::CaseInsensitive) == 0 && a.compare(u"Editor Org", Qt::CaseInsensitive) == 0)) {
    return true;
  }
  return false;
}

void ShortcutManager::setCaptureSuspended(bool suspended) noexcept {
  if (suspended) {
    ++m_captureSuspendDepth;
    m_currentChord.clear();
  } else if (m_captureSuspendDepth > 0) {
    --m_captureSuspendDepth;
  }
}

void ShortcutManager::registerChordBinding(const QString& id, const QString& category, const QString& label,
                                           const QKeySequence& defaultSeq, std::function<void()> cb,
                                           bool requireEditorFocus, bool ignoreAutoRepeat) {
  ActionBinding b;
  b.id = id;
  b.label = sanitizeActionLabel(label);
  b.category = classifyCategory(id, category, b.label, false);
  b.scope = requireEditorFocus ? QStringLiteral("Editor") : QStringLiteral("Global");
  b.defaultShortcut = defaultSeq;
  b.currentShortcut = m_customOverrides.contains(id) ? m_customOverrides.value(id) : defaultSeq;
  b.callback = std::move(cb);
  b.isMenuAction = false;
  b.isPluginAction = false;
  b.requireEditorFocus = requireEditorFocus;
  b.ignoreAutoRepeat = ignoreAutoRepeat;
  m_indexById.insert(id, m_bindings.size());
  m_bindings.append(std::move(b));
}

void ShortcutManager::rebuildChordTable() {
  m_actionIndexBySeq.clear();
  for (int i = 0; i < m_bindings.size(); ++i) {
    const ActionBinding& b = m_bindings.at(i);
    if (b.callback && !b.currentShortcut.isEmpty()) {
      m_actionIndexBySeq.insert(b.currentShortcut, i);
    }
  }
}

void ShortcutManager::initialize(HostHooks hostHooks) {
  m_hostHooks = std::move(hostHooks);
  m_currentChord.clear();
  m_bindings.clear();
  m_indexById.clear();
  m_customOverrides = ConfigManager::instance().customShortcuts();

  auto invokeHook = [this](const std::function<void()>& fn) {
    if (m_hostHooks.hostObject && fn) fn();
  };

  registerChordBinding(QStringLiteral("debug.continue"), QStringLiteral("Debug"),
                       QStringLiteral("Continue Execution"), QKeySequence(Qt::Key_F5),
                       [this, invokeHook]() { invokeHook(m_hostHooks.continueExecution); });

  registerChordBinding(QStringLiteral("debug.step_over"), QStringLiteral("Debug"),
                       QStringLiteral("Step Over"), QKeySequence(Qt::Key_F10),
                       [this, invokeHook]() { invokeHook(m_hostHooks.stepOver); });

  registerChordBinding(QStringLiteral("debug.step_into"), QStringLiteral("Debug"),
                       QStringLiteral("Step Into"), QKeySequence(Qt::Key_F11),
                       [this, invokeHook]() { invokeHook(m_hostHooks.stepInto); });

  registerChordBinding(QStringLiteral("debug.step_out"), QStringLiteral("Debug"),
                       QStringLiteral("Step Out"), QKeySequence(Qt::SHIFT | Qt::Key_F11),
                       [this, invokeHook]() { invokeHook(m_hostHooks.stepOut); });

  registerChordBinding(QStringLiteral("debug.stop"), QStringLiteral("Debug"),
                       QStringLiteral("Stop Session"), QKeySequence(Qt::SHIFT | Qt::Key_F5),
                       [this, invokeHook]() { invokeHook(m_hostHooks.stopSession); });

  registerChordBinding(QStringLiteral("debug.run_without_debugger"), QStringLiteral("Debug"),
                       QStringLiteral("Run without Debugger"), QKeySequence(Qt::CTRL | Qt::Key_F5),
                       [this, invokeHook]() { invokeHook(m_hostHooks.runWithoutDebugger); });

  registerChordBinding(QStringLiteral("file.new_project"), QStringLiteral("File"),
                       QStringLiteral("New Project"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N),
                       [this, invokeHook]() { invokeHook(m_hostHooks.newProject); });

  registerChordBinding(QStringLiteral("file.switch_header_source"), QStringLiteral("File"),
                       QStringLiteral("Switch Header/Source"), QKeySequence(Qt::Key_F4),
                       [this, invokeHook]() { invokeHook(m_hostHooks.switchHeaderSource); });

  registerChordBinding(QStringLiteral("debug.launch_session"), QStringLiteral("Debug"),
                       QStringLiteral("Launch Parallel Session"), QKeySequence(QStringLiteral("Alt+R")),
                       [this, invokeHook]() { invokeHook(m_hostHooks.launchSession); });

  registerChordBinding(QStringLiteral("debug.toggle_breakpoint"), QStringLiteral("Debug"),
                       QStringLiteral("Toggle Line Breakpoint"), QKeySequence(Qt::Key_F9),
                       [this, invokeHook]() {
                         invokeHook(m_hostHooks.editorToggleBreakpoint ? m_hostHooks.editorToggleBreakpoint
                                                                       : m_hostHooks.toggleBreakpoint);
                       },
                       /*requireEditorFocus=*/false, /*ignoreAutoRepeat=*/true);

  registerChordBinding(QStringLiteral("git.toggle_blame"), QStringLiteral("View"),
                       QStringLiteral("Toggle Git Blame"), QKeySequence(Qt::ALT | Qt::Key_B),
                       [this, invokeHook]() { invokeHook(m_hostHooks.toggleGitBlame); },
                       /*requireEditorFocus=*/true, /*ignoreAutoRepeat=*/true);

  registerChordBinding(QStringLiteral("nav.focus_editor"), QStringLiteral("Navigation"),
                       QStringLiteral("Focus Source Editor"), QKeySequence(QStringLiteral("Ctrl+W, H")),
                       [this, invokeHook]() { invokeHook(m_hostHooks.focusEditor); });

  registerChordBinding(QStringLiteral("nav.focus_explorer"), QStringLiteral("Navigation"),
                       QStringLiteral("Focus Project Explorer"), QKeySequence(QStringLiteral("Ctrl+W, L")),
                       [this, invokeHook]() { invokeHook(m_hostHooks.focusExplorer); });

  registerChordBinding(QStringLiteral("nav.goto_address"), QStringLiteral("Navigation"),
                       QStringLiteral("Go to Address / Symbol"), QKeySequence(Qt::CTRL | Qt::Key_G),
                       [this, invokeHook]() { invokeHook(m_hostHooks.gotoAddress); });

  registerChordBinding(QStringLiteral("docs.lookup_symbol"), QStringLiteral("Tools"),
                       QStringLiteral("Lookup Symbol Documentation"), QKeySequence(Qt::Key_F1),
                       [this, invokeHook]() { invokeHook(m_hostHooks.lookupDocumentation); });

  registerChordBinding(QStringLiteral("view.perspective_source"), QStringLiteral("View"),
                       QStringLiteral("Source Perspective"), QKeySequence(Qt::ALT | Qt::Key_1),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectPerspective) m_hostHooks.selectPerspective(QStringLiteral("Source")); });

  registerChordBinding(QStringLiteral("view.perspective_debug"), QStringLiteral("View"),
                       QStringLiteral("Debug Perspective"), QKeySequence(Qt::ALT | Qt::Key_2),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectPerspective) m_hostHooks.selectPerspective(QStringLiteral("Debug")); });

  registerChordBinding(QStringLiteral("view.perspective_binary"), QStringLiteral("View"),
                       QStringLiteral("Binary Perspective"), QKeySequence(Qt::ALT | Qt::Key_3),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectPerspective) m_hostHooks.selectPerspective(QStringLiteral("Binary")); });

  registerChordBinding(QStringLiteral("view.bottom_debug"), QStringLiteral("View"),
                       QStringLiteral("Bottom Console: Debug Tools"), QKeySequence(Qt::ALT | Qt::Key_4),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectBottomToolGroup) m_hostHooks.selectBottomToolGroup(QStringLiteral("Debug")); });

  registerChordBinding(QStringLiteral("view.bottom_mpi"), QStringLiteral("View"),
                       QStringLiteral("Bottom Console: MPI Telemetry"), QKeySequence(Qt::ALT | Qt::Key_5),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectBottomToolGroup) m_hostHooks.selectBottomToolGroup(QStringLiteral("MPI")); });

  registerChordBinding(QStringLiteral("view.bottom_terminal"), QStringLiteral("View"),
                       QStringLiteral("Bottom Console: Terminal"), QKeySequence(Qt::ALT | Qt::Key_6),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectBottomToolGroup) m_hostHooks.selectBottomToolGroup(QStringLiteral("Terminal")); });

  registerChordBinding(QStringLiteral("view.bottom_docs"), QStringLiteral("View"),
                       QStringLiteral("Bottom Console: Reference Manual"), QKeySequence(Qt::ALT | Qt::Key_7),
                       [this]() { if (m_hostHooks.hostObject && m_hostHooks.selectBottomToolGroup) m_hostHooks.selectBottomToolGroup(QStringLiteral("Docs")); });

  registerChordBinding(QStringLiteral("view.toggle_maximize_console"), QStringLiteral("View"),
                       QStringLiteral("Maximize / Restore Bottom Console"), QKeySequence(Qt::CTRL | Qt::Key_M),
                       [this, invokeHook]() { invokeHook(m_hostHooks.toggleMaximizeBottomConsole); });

  registerChordBinding(QStringLiteral("view.toggle_disassembly_split"), QStringLiteral("View"),
                       QStringLiteral("Toggle Disassembly Split"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D),
                       [this, invokeHook]() { invokeHook(m_hostHooks.toggleDisassemblySplit); });

  registerChordBinding(QStringLiteral("view.toggle_zen_mode"), QStringLiteral("View"),
                       QStringLiteral("ZEN Editing Mode"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Z),
                       [this, invokeHook]() { invokeHook(m_hostHooks.toggleZenMode); });

  registerChordBinding(QStringLiteral("nav.back"), QStringLiteral("Navigation"),
                       QStringLiteral("Navigate Back in Address History"), QKeySequence(Qt::ALT | Qt::Key_Left),
                       [this, invokeHook]() { invokeHook(m_hostHooks.navigateBack); });

  registerChordBinding(QStringLiteral("nav.forward"), QStringLiteral("Navigation"),
                       QStringLiteral("Navigate Forward in Address History"), QKeySequence(Qt::ALT | Qt::Key_Right),
                       [this, invokeHook]() { invokeHook(m_hostHooks.navigateForward); });

  registerChordBinding(QStringLiteral("nav.workspace_search"), QStringLiteral("Navigation"),
                       QStringLiteral("Workspace Search"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F),
                       [this, invokeHook]() { invokeHook(m_hostHooks.workspaceSearch); });

  registerChordBinding(QStringLiteral("edit.find_in_files"), QStringLiteral("Edit"),
                       QStringLiteral("Find in Files"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F),
                       [this, invokeHook]() { invokeHook(m_hostHooks.findInFiles); });

  registerChordBinding(QStringLiteral("edit.replace_in_files"), QStringLiteral("Edit"),
                       QStringLiteral("Replace in Files"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H),
                       [this, invokeHook]() { invokeHook(m_hostHooks.replaceInFiles); });

  registerChordBinding(QStringLiteral("editor.fold_block"), QStringLiteral("Edit"),
                       QStringLiteral("Fold Block"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft),
                       [this, invokeHook]() { invokeHook(m_hostHooks.foldBlock); });

  registerChordBinding(QStringLiteral("editor.unfold_block"), QStringLiteral("Edit"),
                       QStringLiteral("Unfold Block"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight),
                       [this, invokeHook]() { invokeHook(m_hostHooks.unfoldBlock); });

  registerChordBinding(QStringLiteral("editor.fold_all"), QStringLiteral("Edit"),
                       QStringLiteral("Fold All"), QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_0),
                       [this, invokeHook]() { invokeHook(m_hostHooks.foldAll); });

  registerChordBinding(QStringLiteral("editor.unfold_all"), QStringLiteral("Edit"),
                       QStringLiteral("Unfold All"), QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_J),
                       [this, invokeHook]() { invokeHook(m_hostHooks.unfoldAll); });

  registerChordBinding(QStringLiteral("editor.quick_fix"), QStringLiteral("Edit"),
                       QStringLiteral("Quick Fix / Code Action..."), QKeySequence(Qt::ALT | Qt::Key_Return),
                       [this, invokeHook]() { invokeHook(m_hostHooks.quickFix); });

  registerChordBinding(QStringLiteral("editor.signature_help"), QStringLiteral("Edit"),
                       QStringLiteral("Trigger Signature Help"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Space),
                       [this, invokeHook]() { invokeHook(m_hostHooks.signatureHelp); });

  registerChordBinding(QStringLiteral("editor.call_hierarchy"), QStringLiteral("Navigate"),
                       QStringLiteral("Show Call Hierarchy"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_H),
                       [this, invokeHook]() { invokeHook(m_hostHooks.callHierarchy); });

  registerChordBinding(QStringLiteral("editor.type_hierarchy"), QStringLiteral("Navigate"),
                       QStringLiteral("Show Type Hierarchy"), QKeySequence(Qt::SHIFT | Qt::ALT | Qt::Key_H),
                       [this, invokeHook]() { invokeHook(m_hostHooks.typeHierarchy); });

  registerChordBinding(QStringLiteral("edit.revert_all_patches"), QStringLiteral("Edit"),
                       QStringLiteral("Revert All Binary Patches"), QKeySequence(),
                       [this, invokeHook]() { invokeHook(m_hostHooks.revertAllPatches); });

  auto registerOrgBinding = [&](const QString& id, const QString& label) {
    registerChordBinding(id, QStringLiteral("Org"), label, QKeySequence(),
                         [this, id]() {
                           if (m_hostHooks.hostObject && m_hostHooks.invokeOrgAction) {
                             m_hostHooks.invokeOrgAction(id);
                           }
                         },
                         /*requireEditorFocus=*/true, /*ignoreAutoRepeat=*/false);
    if (!m_bindings.isEmpty()) m_bindings.last().scope = QStringLiteral("Editor Org");
  };
  registerOrgBinding(QStringLiteral("org.cycle_todo"), QStringLiteral("Org: Cycle TODO State"));
  registerOrgBinding(QStringLiteral("org.cycle_todo_backward"), QStringLiteral("Org: Cycle TODO State (Backward)"));
  registerOrgBinding(QStringLiteral("org.toggle_checkbox"), QStringLiteral("Org: Toggle Checkbox"));
  registerOrgBinding(QStringLiteral("org.align_table"), QStringLiteral("Org: Align Table"));
  registerOrgBinding(QStringLiteral("org.open_link"), QStringLiteral("Org: Open Link"));
  registerOrgBinding(QStringLiteral("org.next_heading"), QStringLiteral("Org: Next Heading"));
  registerOrgBinding(QStringLiteral("org.prev_heading"), QStringLiteral("Org: Previous Heading"));
  registerOrgBinding(QStringLiteral("org.toggle_fold"), QStringLiteral("Org: Toggle Fold"));

  rebuildChordTable();
  syncMenuActionsFromMainWindow();
}

void ShortcutManager::syncMenuActionsFromMainWindow() {
  if (!m_hostHooks.hostObject) return;
  if (m_hostHooks.readyForMenuSync && !m_hostHooks.readyForMenuSync()) return;
  QMenuBar* menuBar = m_hostHooks.menuBar ? m_hostHooks.menuBar() : nullptr;
  if (!menuBar) return;
  m_customOverrides = ConfigManager::instance().customShortcuts();
  static const QRegularExpression kNonAlnum(QStringLiteral("[^a-z0-9]+"));

  auto walkMenu = [&](auto& self, QMenu* menu, const QString& category, bool inPluginMenu) -> void {
    if (!menu) return;
    const bool isRecentMenu = (menu->objectName() == QStringLiteral("menuRecentSessions"));
    const bool nowInPluginMenu = inPluginMenu ||
                                 (menu->objectName() == QStringLiteral("menuToolsPlugins")) ||
                                 category.contains(QStringLiteral("Plugin"), Qt::CaseInsensitive);
    for (QAction* act : menu->actions()) {
      if (!act || act->isSeparator()) continue;
      if (QMenu* sub = act->menu()) {
        if (act->text().contains(QLatin1Char('_'))) {
          QString cleanSub = act->text();
          cleanSub.replace(QLatin1Char('_'), QLatin1Char(' '));
          act->setText(cleanSub);
        }
        const QString subCat = sanitizeActionLabel(act->text());
        self(self, sub, category.isEmpty() ? subCat : category, nowInPluginMenu);
        continue;
      }
      // Ensure zero raw underscores or ALL-CAPS dock toggle titles remain in menu labels.
      QString rawText = act->text();
      if (rawText.contains(QLatin1Char('_'))) {
        rawText.replace(QLatin1Char('_'), QLatin1Char(' '));
        act->setText(rawText);
      } else if (act->isCheckable() && rawText == QStringLiteral("WATCH")) {
        rawText = QStringLiteral("Watch");
        act->setText(rawText);
      } else if (act->isCheckable() && rawText == QStringLiteral("CALL STACK")) {
        rawText = QStringLiteral("Call Stack");
        act->setText(rawText);
      }
      if (isRecentMenu && rawText != QStringLiteral("Clear Recent Sessions")) continue;

      const QString cleanLabel = sanitizeActionLabel(rawText);
      if (cleanLabel.isEmpty()) continue;
      QString id = act->objectName().trimmed();
      if (id == QLatin1String("actionRunTarget") && m_indexById.contains(QStringLiteral("debug.launch_session"))) {
        id = QStringLiteral("debug.launch_session");
      } else if (id == QLatin1String("actionToggleGitBlameGutter") &&
                 m_indexById.contains(QStringLiteral("git.toggle_blame"))) {
        id = QStringLiteral("git.toggle_blame");
      }
      if (id.isEmpty()) {
        QString catSlug = category.toLower();
        catSlug.replace(kNonAlnum, QStringLiteral("."));
        QString lblSlug = cleanLabel.toLower();
        lblSlug.replace(kNonAlnum, QStringLiteral("."));
        id = QStringLiteral("menu.%1.%2").arg(catSlug, lblSlug);
      }
      const QString resolvedCat = classifyCategory(id, category, cleanLabel, nowInPluginMenu);
      const QString resolvedScope = (act->shortcutContext() == Qt::WidgetShortcut ||
                                     act->shortcutContext() == Qt::WidgetWithChildrenShortcut)
                                        ? QStringLiteral("Editor")
                                        : QStringLiteral("Global");
      if (m_indexById.contains(id)) {
        ActionBinding& existing = m_bindings[m_indexById.value(id)];
        if (existing.boundAction != act) {
          existing.boundAction = act;
          if (existing.defaultShortcut.isEmpty() && !act->shortcut().isEmpty()) existing.defaultShortcut = act->shortcut();
        }
        existing.label = cleanLabel;
        existing.category = resolvedCat;
        if (!existing.requireEditorFocus) existing.scope = resolvedScope;
        existing.isMenuAction = true;
        existing.isPluginAction = existing.isPluginAction || nowInPluginMenu;
        existing.currentShortcut = m_customOverrides.contains(id) ? m_customOverrides.value(id) : existing.defaultShortcut;
        if (act->shortcut() != existing.currentShortcut) act->setShortcut(existing.currentShortcut);
      } else {
        ActionBinding b;
        b.id = id;
        b.category = resolvedCat;
        b.label = cleanLabel;
        b.scope = resolvedScope;
        b.defaultShortcut = act->shortcut();
        b.currentShortcut = m_customOverrides.contains(id) ? m_customOverrides.value(id) : b.defaultShortcut;
        b.boundAction = act;
        b.isMenuAction = true;
        b.isPluginAction = nowInPluginMenu;
        if (act->shortcut() != b.currentShortcut) act->setShortcut(b.currentShortcut);
        m_indexById.insert(id, m_bindings.size());
        m_bindings.append(std::move(b));
      }
    }
  };

  for (QAction* topAct : menuBar->actions()) {
    if (!topAct || !topAct->menu()) continue;
    walkMenu(walkMenu, topAct->menu(), sanitizeActionLabel(topAct->text()), false);
  }
  rebuildChordTable();
}

bool ShortcutManager::hasAction(const QString& actionId) const {
  return m_indexById.contains(actionId);
}

QKeySequence ShortcutManager::shortcutForAction(const QString& actionId) const {
  if (!m_indexById.contains(actionId)) return {};
  return m_bindings[m_indexById.value(actionId)].currentShortcut;
}

bool ShortcutManager::setShortcutForAction(const QString& actionId, const QKeySequence& sequence, bool persist) {
  if (!m_indexById.contains(actionId)) return false;
  ActionBinding& b = m_bindings[m_indexById.value(actionId)];
  b.currentShortcut = sequence;
  if (b.boundAction) b.boundAction->setShortcut(sequence);
  if (sequence == b.defaultShortcut) m_customOverrides.remove(actionId);
  else m_customOverrides.insert(actionId, sequence);
  rebuildChordTable();
  if (persist) ConfigManager::instance().setCustomShortcuts(m_customOverrides);
  emit shortcutsChanged();
  return true;
}

void ShortcutManager::resetAllToDefaults(bool persist) {
  m_customOverrides.clear();
  for (ActionBinding& b : m_bindings) {
    b.currentShortcut = b.defaultShortcut;
    if (b.boundAction) b.boundAction->setShortcut(b.defaultShortcut);
  }
  rebuildChordTable();
  if (persist) ConfigManager::instance().setCustomShortcuts({});
  emit shortcutsChanged();
}

void ShortcutManager::resetCategoryToDefaults(const QString& category, bool persist) {
  bool changed = false;
  for (ActionBinding& b : m_bindings) {
    if (b.category != category) continue;
    if (b.currentShortcut != b.defaultShortcut) {
      b.currentShortcut = b.defaultShortcut;
      if (b.boundAction) b.boundAction->setShortcut(b.defaultShortcut);
      changed = true;
    }
    if (m_customOverrides.remove(b.id) > 0) changed = true;
  }
  if (!changed) return;
  rebuildChordTable();
  if (persist) ConfigManager::instance().setCustomShortcuts(m_customOverrides);
  emit shortcutsChanged();
}

void ShortcutManager::registerPluginAction(const QString& id,
                                           const QString& label,
                                           const QKeySequence& defaultSeq,
                                           std::function<void()> cb,
                                           const QString& scope) {
  const QString cleanId = id.trimmed();
  if (cleanId.isEmpty()) return;
  const QString cleanLbl = sanitizeActionLabel(label);
  const QString effScope = scope.trimmed().isEmpty() ? QStringLiteral("Global") : scope.trimmed();
  if (m_indexById.contains(cleanId)) {
    ActionBinding& existing = m_bindings[m_indexById.value(cleanId)];
    existing.label = cleanLbl.isEmpty() ? cleanId : cleanLbl;
    existing.category = QStringLiteral("Plugins");
    existing.scope = effScope;
    existing.defaultShortcut = defaultSeq;
    existing.currentShortcut = m_customOverrides.contains(cleanId) ? m_customOverrides.value(cleanId) : defaultSeq;
    existing.isPluginAction = true;
    if (cb) existing.callback = std::move(cb);
  } else {
    ActionBinding b;
    b.id = cleanId;
    b.category = QStringLiteral("Plugins");
    b.label = cleanLbl.isEmpty() ? cleanId : cleanLbl;
    b.scope = effScope;
    b.defaultShortcut = defaultSeq;
    b.currentShortcut = m_customOverrides.contains(cleanId) ? m_customOverrides.value(cleanId) : defaultSeq;
    b.callback = std::move(cb);
    b.isPluginAction = true;
    m_indexById.insert(cleanId, m_bindings.size());
    m_bindings.append(std::move(b));
  }
  rebuildChordTable();
  emit shortcutsChanged();
}

void ShortcutManager::unregisterPluginAction(const QString& id) {
  const auto it = m_indexById.constFind(id);
  if (it == m_indexById.constEnd()) return;
  const int idx = it.value();
  if (idx < 0 || idx >= m_bindings.size() || !m_bindings.at(idx).isPluginAction) return;
  m_bindings.removeAt(idx);
  m_indexById.clear();
  for (int i = 0; i < m_bindings.size(); ++i) {
    m_indexById.insert(m_bindings.at(i).id, i);
  }
  rebuildChordTable();
  emit shortcutsChanged();
}

QList<ShortcutManager::ActionBinding> ShortcutManager::bindingsForSequence(const QKeySequence& sequence) const {
  QList<ActionBinding> out;
  if (sequence.isEmpty()) return out;
  for (const ActionBinding& b : m_bindings) {
    if (!b.currentShortcut.isEmpty() && b.currentShortcut == sequence) {
      out.append(b);
    }
  }
  return out;
}

bool ShortcutManager::handleKeyPress(QObject* watched, QKeyEvent* event) {
  if (!m_hostHooks.hostObject || !watched) return false;
  if (m_captureSuspendDepth > 0) {
    m_currentChord.clear();
    return false;
  }
  for (const QObject* cur = watched; cur != nullptr; cur = cur->parent()) {
    if (cur->property("gridlock_key_capture").toBool()) {
      m_currentChord.clear();
      return false;
    }
  }
  const auto isRecorder = [](const QObject* obj) {
    return obj && (obj->inherits("QKeySequenceEdit") ||
                   obj->inherits("KeySequenceRecorderWidget") ||
                   obj->inherits("gridlock::ui::KeySequenceRecorderWidget") ||
                   obj->inherits("KeyCaptureDialog") ||
                   obj->inherits("gridlock::ui::KeyCaptureDialog"));
  };
  if (isRecorder(watched) || isRecorder(watched->parent())) {
    return false;
  }

  const int keyInt = event->key();
  if (keyInt == Qt::Key_unknown || keyInt == Qt::Key_Control || keyInt == Qt::Key_Shift ||
      keyInt == Qt::Key_Alt || keyInt == Qt::Key_Meta) {
    return false;
  }

  const bool isInputWidget = watched->inherits("QLineEdit") || watched->inherits("QPlainTextEdit") ||
                             watched->inherits("QTextEdit") || watched->inherits("gridlock::ui::SourceCodeView");
  const Qt::KeyboardModifiers mods = event->modifiers() &
                                     (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
  for (const QObject* cur = watched; cur != nullptr; cur = cur->parent()) {
    if (cur->inherits("gridlock::ui::TerminalDockWidget") || cur->inherits("QTermWidget") ||
        cur->objectName() == QStringLiteral("fallbackTerminalView")) {
      if (mods == Qt::ControlModifier && keyInt >= Qt::Key_A && keyInt <= Qt::Key_Z) {
        m_currentChord.clear();
        return false;
      }
      break;
    }
  }
  m_currentChord.push_back(keyInt | mods);

  const int k1 = m_currentChord.size() > 0 ? m_currentChord[0] : 0;
  const int k2 = m_currentChord.size() > 1 ? m_currentChord[1] : 0;
  const int k3 = m_currentChord.size() > 2 ? m_currentChord[2] : 0;
  const int k4 = m_currentChord.size() > 3 ? m_currentChord[3] : 0;
  const QKeySequence seq(k1, k2, k3, k4);

  const auto matchIt = m_actionIndexBySeq.constFind(seq);
  if (matchIt != m_actionIndexBySeq.constEnd()) {
    const ActionBinding& binding = m_bindings.at(matchIt.value());
    if (isInputWidget && m_currentChord.size() == 1 && mods == Qt::NoModifier && keyInt < Qt::Key_Escape) {
      m_currentChord.clear();
      return false;
    }
    if (binding.requireEditorFocus) {
      auto isCodeEditorSurface = [](const QObject* obj) {
        if (!obj || obj->inherits("QLineEdit")) return false;
        for (const QObject* cur = obj; cur != nullptr; cur = cur->parent()) {
          if (cur->inherits("gridlock::ui::SourceCodeView")) return true;
        }
        return false;
      };
      if (!isCodeEditorSurface(watched)) {
        m_currentChord.clear();
        return false;
      }
      if (m_hostHooks.shouldYieldToEditorMode && m_hostHooks.shouldYieldToEditorMode(watched, seq)) {
        m_currentChord.clear();
        return false;
      }
    }
    if (binding.ignoreAutoRepeat && event->isAutoRepeat()) {
      m_currentChord.clear();
      return true;
    }
    const auto actionCb = binding.callback;
    m_currentChord.clear();
    if (actionCb) actionCb();
    return true;
  }

  for (auto it = m_actionIndexBySeq.constBegin(); it != m_actionIndexBySeq.constEnd(); ++it) {
    if (it.key().matches(seq) == QKeySequence::PartialMatch) return true;
  }
  m_currentChord.clear();
  return false;
}

}  // namespace gridlock::core
