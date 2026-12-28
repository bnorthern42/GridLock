/**
 * @file SourceCodeViewOrgActions.cpp
 * @brief Interactive Org-mode editing actions, safe link activation, and context submenu for SourceCodeView.
 */

#include "SourceCodeView.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/org/OrgActions.hpp"
#include "../../../core/org/OrgDocumentParser.hpp"
#include "../../editor/EditorViewport.hpp"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace gridlock::ui {
namespace {

bool isPathWithinRoot(const QString& candidateCanon, const QString& rootCanon) {
  if (candidateCanon.isEmpty() || rootCanon.isEmpty()) return false;
  if (candidateCanon == rootCanon) return true;
  const QString prefix = rootCanon.endsWith(QLatin1Char('/')) ? rootCanon : (rootCanon + QLatin1Char('/'));
  return candidateCanon.startsWith(prefix);
}

bool isLikelyBinaryOrExecutableFile(const QFileInfo& fi) {
  static const QSet<QString> kBlockedExts = {
      QStringLiteral("exe"), QStringLiteral("dll"), QStringLiteral("so"),
      QStringLiteral("dylib"), QStringLiteral("o"), QStringLiteral("a"),
      QStringLiteral("bin"), QStringLiteral("elf"), QStringLiteral("out"),
      QStringLiteral("class"), QStringLiteral("pyc"), QStringLiteral("wasm"),
      QStringLiteral("zip"), QStringLiteral("tar"), QStringLiteral("gz"),
      QStringLiteral("xz"), QStringLiteral("7z"), QStringLiteral("pdf"),
  };
  if (kBlockedExts.contains(fi.suffix().toLower())) return true;
  QFile f(fi.canonicalFilePath());
  if (!f.open(QIODevice::ReadOnly)) return true;
  const QByteArray sample = f.read(4096);
  if (sample.contains('\0')) return true;
  if (sample.startsWith("\x7f""ELF")) return true;
  if (sample.startsWith("MZ") && fi.suffix().compare(QStringLiteral("org"), Qt::CaseInsensitive) != 0) {
    return true;
  }
  return false;
}

std::vector<std::string> collectBufferLines(const core::editor::BufferEngine& engine) {
  const size_t n = engine.line_count();
  std::vector<std::string> out;
  out.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    out.push_back(engine.line_text(i));
  }
  return out;
}

bool isBlockedOrgDirectiveLine(const std::string& lineText) {
  size_t pos = lineText.find_first_not_of(" \t");
  if (pos == std::string::npos) return false;
  std::string low = lineText.substr(pos, (std::min)(lineText.size() - pos, size_t{12}));
  std::transform(low.begin(), low.end(), low.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return low.rfind("#+tblfm:", 0) == 0 || low.rfind("#+begin_src", 0) == 0 ||
         low.rfind("#+call:", 0) == 0;
}

}  // namespace

bool SourceCodeView::isOrgBuffer() const noexcept {
  return m_languageMode == services::editor::EditorLanguage::Org;
}

bool SourceCodeView::applyOrgEditPlan(const core::org::OrgEditPlan& plan) {
  if (m_readOnly || !plan.changed || plan.edits.empty()) return false;

  auto edits = plan.edits;
  std::sort(edits.begin(), edits.end(),
            [](const core::org::OrgLineEdit& a, const core::org::OrgLineEdit& b) {
              return a.startLine > b.startLine;
            });

  {
    core::editor::BufferEngine::ScopedUndoGroup undoGroup(m_engine, /*breakPriorCoalesce=*/true);
    for (const auto& e : edits) {
      if (e.startLine >= m_engine.line_count()) continue;
      const size_t clampedEnd = (std::min)(e.endLine, m_engine.line_count() - 1);
      if (clampedEnd < e.startLine) continue;

      const size_t spanLines = clampedEnd - e.startLine + 1;
      if (e.replacementLines.size() == spanLines) {
        // Replace each line in-place bottom-to-top to preserve exact original line endings (\n / \r\n).
        for (size_t rev = spanLines; rev > 0; --rev) {
          const size_t offset = rev - 1;
          const size_t lineIdx = e.startLine + offset;
          const auto lr = m_engine.line_range(lineIdx);
          const size_t delLen = (lr.content_end_byte >= lr.start_byte)
                                    ? (lr.content_end_byte - lr.start_byte)
                                    : 0;
          m_engine.replace_range(lr.start_byte, delLen, e.replacementLines[offset]);
        }
      } else {
        const auto startLr = m_engine.line_range(e.startLine);
        const auto endLr = m_engine.line_range(clampedEnd);
        const size_t delLen = (endLr.content_end_byte >= startLr.start_byte)
                                  ? (endLr.content_end_byte - startLr.start_byte)
                                  : 0;
        std::string joined;
        for (size_t i = 0; i < e.replacementLines.size(); ++i) {
          if (i > 0) joined.push_back('\n');
          joined += e.replacementLines[i];
        }
        m_engine.replace_range(startLr.start_byte, delLen, joined);
      }
    }
    if (plan.newCursorLine < m_engine.line_count()) {
      const auto lr = m_engine.line_range(plan.newCursorLine);
      const size_t lineLen = (lr.content_end_byte >= lr.start_byte)
                                 ? (lr.content_end_byte - lr.start_byte)
                                 : 0;
      const size_t col = (std::min)(plan.newCursorCol, lineLen);
      setCursorByteOffset(lr.start_byte + col);
    }
  }

  refreshFoldRegions();
  ensureCursorVisible();
  if (m_editorViewport && m_editorViewport->viewport()) {
    m_editorViewport->viewport()->update();
  }
  return true;
}

bool SourceCodeView::orgCycleTodo(bool forward) {
  if (!isOrgBuffer() || m_readOnly) return false;
  const auto pt = m_engine.offset_to_point(cursorByteOffset());
  const auto lines = collectBufferLines(m_engine);
  const auto plan = core::org::cycleTodoAtLine(lines, pt.line, forward);
  return applyOrgEditPlan(plan);
}

bool SourceCodeView::orgToggleCheckbox() {
  if (!isOrgBuffer() || m_readOnly) return false;
  const auto pt = m_engine.offset_to_point(cursorByteOffset());
  const auto lines = collectBufferLines(m_engine);
  const auto plan = core::org::toggleCheckboxAtLine(lines, pt.line);
  return applyOrgEditPlan(plan);
}

bool SourceCodeView::orgAlignTable() {
  if (!isOrgBuffer() || m_readOnly) return false;
  const auto pt = m_engine.offset_to_point(cursorByteOffset());
  const auto lines = collectBufferLines(m_engine);
  if (pt.line < lines.size() && isBlockedOrgDirectiveLine(lines[pt.line])) {
    emit timepointStatusMessage(QString::fromUtf8(core::org::kOrgExecutionBlockedNotice));
    return false;
  }
  const auto plan = core::org::alignPipeTableAtLine(lines, pt.line);
  return applyOrgEditPlan(plan);
}

bool SourceCodeView::orgOpenLinkAtPosition(int oneBasedLine, int zeroBasedByteCol) {
  if (!isOrgBuffer()) return false;
  if (oneBasedLine < 1 || static_cast<size_t>(oneBasedLine - 1) >= m_engine.line_count()) {
    return false;
  }
  const size_t lineIdx = static_cast<size_t>(oneBasedLine - 1);
  const std::string lineText = m_engine.line_text(lineIdx);
  const size_t col = static_cast<size_t>((std::max)(0, zeroBasedByteCol));

  const auto link = core::org::classifyOrgLinkAtColumn(lineText, col);
  switch (link.kind) {
    case core::org::OrgLinkKind::None: {
      if (isBlockedOrgDirectiveLine(lineText)) {
        emit timepointStatusMessage(QString::fromUtf8(core::org::kOrgExecutionBlockedNotice));
      } else {
        emit timepointStatusMessage(tr("No Org link at cursor."));
      }
      return false;
    }
    case core::org::OrgLinkKind::BlockedShell:
    case core::org::OrgLinkKind::BlockedElisp:
    case core::org::OrgLinkKind::BlockedUnsafe:
      emit timepointStatusMessage(QString::fromUtf8(core::org::kOrgExecutionBlockedNotice));
      return false;

    case core::org::OrgLinkKind::InternalHeading: {
      const auto doc = core::org::parseOrgDocument(m_engine.text());
      const auto targetOpt = core::org::findHeadingLineByTitle(doc, link.target);
      if (!targetOpt.has_value()) {
        emit timepointStatusMessage(
            tr("Heading not found: %1").arg(QString::fromStdString(link.target)));
        return false;
      }
      const int target1 = static_cast<int>(*targetOpt) + 1;
      unfoldEnclosingLine(target1);
      goToLine(target1);
      return true;
    }
    case core::org::OrgLinkKind::CustomId: {
      const auto lines = collectBufferLines(m_engine);
      const auto targetOpt = core::org::findCustomIdLine(lines, link.target);
      if (!targetOpt.has_value()) {
        emit timepointStatusMessage(
            tr("CUSTOM_ID not found: #%1").arg(QString::fromStdString(link.target)));
        return false;
      }
      const int target1 = static_cast<int>(*targetOpt) + 1;
      unfoldEnclosingLine(target1);
      goToLine(target1);
      return true;
    }
    case core::org::OrgLinkKind::LocalFile: {
      const QString rawPath = QString::fromStdString(link.target).trimmed();
      if (rawPath.isEmpty()) return false;

      const QString wsRoot = core::ConfigManager::instance().workspacePath().trimmed();
      const QString wsCanon = wsRoot.isEmpty() ? QString() : QFileInfo(wsRoot).canonicalFilePath();
      const QString curFileCanon =
          m_currentFilePath.isEmpty() ? QString() : QFileInfo(m_currentFilePath).canonicalFilePath();
      const QString curDirCanon =
          m_currentFilePath.isEmpty() ? QString() : QFileInfo(m_currentFilePath).absoluteDir().canonicalPath();

      const QString baseDir = !curDirCanon.isEmpty() ? curDirCanon : wsCanon;
      if (baseDir.isEmpty()) {
        emit timepointStatusMessage(
            tr("Cannot resolve relative Org file link without a workspace or file path."));
        return false;
      }

      QString confinementRoot;
      if (!wsCanon.isEmpty() && (curFileCanon.isEmpty() || isPathWithinRoot(curFileCanon, wsCanon))) {
        confinementRoot = wsCanon;
      } else {
        confinementRoot = baseDir;
      }

      const QFileInfo candidateInfo(
          QDir::isAbsolutePath(rawPath) ? rawPath : QDir(baseDir).filePath(rawPath));
      if (!candidateInfo.exists() || !candidateInfo.isFile()) {
        emit timepointStatusMessage(tr("Org link target file not found: %1").arg(rawPath));
        return false;
      }
      const QString targetCanon = candidateInfo.canonicalFilePath();
      if (!isPathWithinRoot(targetCanon, confinementRoot)) {
        emit timepointStatusMessage(
            tr("Blocked Org file link outside workspace root: %1").arg(rawPath));
        return false;
      }
      if (isLikelyBinaryOrExecutableFile(candidateInfo)) {
        emit timepointStatusMessage(
            tr("Blocked opening binary or executable Org file link: %1").arg(rawPath));
        return false;
      }

      const int targetLine = (link.optionalLineNumber >= 1) ? link.optionalLineNumber : 1;
      emit definitionJumpRequested(targetCanon, targetLine, 0);
      return true;
    }
    case core::org::OrgLinkKind::WebHttp: {
      const QUrl url(QString::fromStdString(link.target));
      const QString scheme = url.scheme().toLower();
      if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) ||
          url.host().isEmpty()) {
        emit timepointStatusMessage(QString::fromUtf8(core::org::kOrgExecutionBlockedNotice));
        return false;
      }
      QDesktopServices::openUrl(url);
      return true;
    }
  }
  return false;
}

bool SourceCodeView::orgOpenLinkAtCursor() {
  if (!isOrgBuffer()) return false;
  const auto pt = m_engine.offset_to_point(cursorByteOffset());
  return orgOpenLinkAtPosition(static_cast<int>(pt.line) + 1, static_cast<int>(pt.column));
}

bool SourceCodeView::orgJumpHeading(bool forward) {
  if (!isOrgBuffer()) return false;
  const auto pt = m_engine.offset_to_point(cursorByteOffset());
  const auto doc = core::org::parseOrgDocument(m_engine.text());
  const auto targetOpt = core::org::findNextHeadingLine(doc, pt.line, forward);
  if (!targetOpt.has_value()) return false;
  const int target1 = static_cast<int>(*targetOpt) + 1;
  unfoldEnclosingLine(target1);
  goToLine(target1);
  return true;
}

bool SourceCodeView::orgToggleFoldAtCursor() {
  if (!isOrgBuffer()) return false;
  if (m_engine.fold_tree().empty()) refreshFoldRegions();
  const int curLine1 = currentLineNumber();
  if (toggleFoldAtLine(curLine1)) return true;

  const int curLine0 = curLine1 - 1;
  int bestStart = -1;
  for (const auto& region : m_foldRegions) {
    if (region.startLine <= curLine0 && curLine0 <= region.endLine) {
      if (region.startLine > bestStart) bestStart = region.startLine;
    }
  }
  if (bestStart >= 0) {
    return toggleFoldAtLine(bestStart + 1);
  }
  return false;
}

QMenu* SourceCodeView::populateOrgContextSubmenu(QMenu* parentMenu,
                                                 int clickedLineOneBased,
                                                 int clickedColZeroBased) {
  if (!parentMenu || !isOrgBuffer()) return nullptr;

  parentMenu->addSeparator();
  QMenu* orgMenu = parentMenu->addMenu(tr("Org"));
  orgMenu->setObjectName(QStringLiteral("editorContextOrgMenu"));

  auto moveToClickIfValid = [this, clickedLineOneBased, clickedColZeroBased]() {
    if (clickedLineOneBased >= 1 &&
        static_cast<size_t>(clickedLineOneBased - 1) < m_engine.line_count()) {
      const auto lr = m_engine.line_range(static_cast<size_t>(clickedLineOneBased - 1));
      const size_t lineLen = (lr.content_end_byte >= lr.start_byte)
                                 ? (lr.content_end_byte - lr.start_byte)
                                 : 0;
      const size_t col = (clickedColZeroBased >= 0)
                             ? (std::min)(static_cast<size_t>(clickedColZeroBased), lineLen)
                             : 0;
      setCursorByteOffset(lr.start_byte + col);
    }
  };

  QAction* cycleAct = orgMenu->addAction(tr("Cycle TODO State"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgCycleTodo(true);
  });
  cycleAct->setObjectName(QStringLiteral("orgActionCycleTodo"));
  cycleAct->setEnabled(!m_readOnly);

  QAction* checkboxAct = orgMenu->addAction(tr("Toggle Checkbox"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgToggleCheckbox();
  });
  checkboxAct->setObjectName(QStringLiteral("orgActionToggleCheckbox"));
  checkboxAct->setEnabled(!m_readOnly);

  QAction* tableAct = orgMenu->addAction(tr("Align Table"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgAlignTable();
  });
  tableAct->setObjectName(QStringLiteral("orgActionAlignTable"));
  tableAct->setEnabled(!m_readOnly);

  QAction* linkAct = orgMenu->addAction(tr("Open Link"), this, [this, clickedLineOneBased, clickedColZeroBased]() {
    if (clickedLineOneBased >= 1) {
      (void)orgOpenLinkAtPosition(clickedLineOneBased, clickedColZeroBased);
    } else {
      (void)orgOpenLinkAtCursor();
    }
  });
  linkAct->setObjectName(QStringLiteral("orgActionOpenLink"));

  orgMenu->addSeparator();

  QAction* nextAct = orgMenu->addAction(tr("Next Heading"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgJumpHeading(true);
  });
  nextAct->setObjectName(QStringLiteral("orgActionNextHeading"));

  QAction* prevAct = orgMenu->addAction(tr("Previous Heading"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgJumpHeading(false);
  });
  prevAct->setObjectName(QStringLiteral("orgActionPrevHeading"));

  QAction* foldAct = orgMenu->addAction(tr("Toggle Fold"), this, [this, moveToClickIfValid]() {
    moveToClickIfValid();
    (void)orgToggleFoldAtCursor();
  });
  foldAct->setObjectName(QStringLiteral("orgActionToggleFold"));

  return orgMenu;
}

}  // namespace gridlock::ui
