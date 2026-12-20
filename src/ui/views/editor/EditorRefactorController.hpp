/**
 * @file EditorRefactorController.hpp
 * @brief Dynamic UI bridge connecting RefactorService, LspRefactorAdapter, RefactorPreviewDialog,
 *        and WorkspaceEditTransaction into SourceCodeView and MainWindow menus.
 */

#pragma once

#include "../../../core/refactor/LspRefactorAdapter.hpp"
#include "../../../core/refactor/RefactorService.hpp"
#include "../../../core/refactor/WorkspaceEditTransaction.hpp"

#include <QString>
#include <QStringView>

#include <functional>

class QMenu;
class QWidget;

namespace gridlock::ui {

class SourceCodeView;

/**
 * @class EditorRefactorController
 * @brief Stateless UI coordinator owning the shared built-in RefactorRegistry and orchestrating
 *        contextual menu population, preview confirmation, and atomic undoable application.
 */
class EditorRefactorController final {
 public:
  /** @brief Returns the process-shared RefactorRegistry populated with built-in providers. */
  [[nodiscard]] static const core::refactor::RefactorRegistry& sharedRegistry();

  /** @brief Builds a live RefactorContext snapshot for @p view without mutating its buffer. */
  [[nodiscard]] static core::refactor::RefactorContext buildContext(const SourceCodeView* view);

  /**
   * @brief Populates @p targetMenu with contextual Refactor / Code Manipulation entries driven
   *        dynamically by RefactorService and LspRefactorAdapter availability.
   */
  static void populateRefactorMenu(QMenu* targetMenu,
                                   SourceCodeView* view,
                                   QWidget* dialogParent = nullptr,
                                   const core::refactor::LspRefactorAdapter* adapterOverride = nullptr);

  /**
   * @brief Attaches a dynamically refreshed `Refactor / Code Manipulation` submenu to @p editMenu
   *        without requiring extra state in MainWindow headers.
   */
  static QMenu* attachEditMenuRefactorSubmenu(QMenu* editMenu,
                                              std::function<SourceCodeView*()> activeViewProvider,
                                              QWidget* dialogParent = nullptr);

  /**
   * @brief Plans and executes a registered RefactorService action (for example Toggle Line Comment)
   *        against @p view, showing RefactorPreviewDialog only when required.
   */
  static bool executeServiceAction(SourceCodeView* view,
                                   QStringView actionId,
                                   const core::refactor::ActionArguments& args = core::refactor::NoArgs{},
                                   QWidget* dialogParent = nullptr,
                                   QString* outStatusMessage = nullptr);

  /**
   * @brief Convenience entry point for `SourceCodeView::toggleLineComment()`.
   */
  static bool toggleLineComment(SourceCodeView* view, QString* outStatusMessage = nullptr);

  /**
   * @brief Applies @p plan to @p view (and any additional workspace documents) atomically,
   *        optionally displaying RefactorPreviewDialog when `requiresPreview`, multi-file, or
   *        diagnostics are present.
   */
  static bool applyPlanWithOptionalPreview(const core::refactor::RefactorPlan& plan,
                                           SourceCodeView* view,
                                           QWidget* dialogParent = nullptr,
                                           QString* outStatusMessage = nullptr);
};

}  // namespace gridlock::ui
