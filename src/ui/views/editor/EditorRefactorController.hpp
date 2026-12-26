/**
 * @file EditorRefactorController.hpp
 * @brief Dynamic UI bridge connecting RefactorService, local C/C++ generators/extractors/movers,
 *        LspRefactorAdapter, themed refactor dialogs, and WorkspaceEditTransaction into
 *        SourceCodeView, MainWindow menus, and Command Palette.
 */

#pragma once

#include "../../../core/refactor/LspRefactorAdapter.hpp"
#include "../../../core/refactor/RefactorService.hpp"
#include "../../../core/refactor/WorkspaceEditTransaction.hpp"

#include <QString>
#include <QStringView>
#include <QVector>

#include <functional>

class QMenu;
class QWidget;

namespace gridlock::ui {

class SourceCodeView;

/** @brief Searchable Command Palette descriptor returned by EditorRefactorController. */
struct RefactorCommandEntry {
  QString title;
  QString subtitle;
  QString shortcutBadge;
  std::function<void()> callback;
};

/**
 * @class EditorRefactorController
 * @brief Stateless UI coordinator owning the shared built-in RefactorRegistry and orchestrating
 *        contextual Refactor/Generate menus, Command Palette commands, modal dialogs, preview
 *        confirmation, and single-step atomic undoable application.
 */
class EditorRefactorController final {
 public:
  /** @brief Returns the process-shared RefactorRegistry populated with built-in providers. */
  [[nodiscard]] static const core::refactor::RefactorRegistry& sharedRegistry();

  /** @brief Builds a live RefactorContext snapshot for @p view without mutating its buffer. */
  [[nodiscard]] static core::refactor::RefactorContext buildContext(
      const SourceCodeView* view,
      const core::refactor::RefactorRegistry* registryOverride = nullptr);

  /**
   * @brief Resolves a paired `.hpp`/`.h` <-> `.cpp`/`.cc`/`.cxx`/`.c` path on disk (or among
   *        open buffers) for @p filePath. Returns empty QString if no paired file exists.
   */
  [[nodiscard]] static QString findPairedHeaderOrSource(const QString& filePath);

  /**
   * @brief Populates @p targetMenu with contextual Refactor / Generate entries driven dynamically
   *        by local C/C++ engines, RefactorService, and LspRefactorAdapter availability.
   */
  static void populateRefactorMenu(
      QMenu* targetMenu,
      SourceCodeView* view,
      QWidget* dialogParent = nullptr,
      const core::refactor::LspRefactorAdapter* adapterOverride = nullptr,
      const core::refactor::RefactorRegistry* registryOverride = nullptr);

  /**
   * @brief Attaches a dynamically refreshed `Refactor / Generate` submenu to @p editMenu
   *        without requiring extra state in MainWindow headers.
   */
  static QMenu* attachEditMenuRefactorSubmenu(QMenu* editMenu,
                                              std::function<SourceCodeView*()> activeViewProvider,
                                              QWidget* dialogParent = nullptr);

  /**
   * @brief Returns searchable Command Palette entries for all Refactor / Generate workflows,
   *        invoking the exact same interactive controller handlers.
   */
  [[nodiscard]] static QVector<RefactorCommandEntry> commandPaletteEntries(
      std::function<SourceCodeView*()> activeViewProvider,
      QWidget* dialogParent = nullptr);

  /** @brief Interactive Extract Function / Method flow via ExtractDialog + preview + atomic apply. */
  static bool runExtractFunction(SourceCodeView* view,
                                 QWidget* dialogParent = nullptr,
                                 QString* outStatusMessage = nullptr);

  /** @brief Interactive Generate Constructor flow via FieldMethodPickerDialog + preview + apply. */
  static bool runGenerateConstructor(SourceCodeView* view,
                                     QWidget* dialogParent = nullptr,
                                     QString* outStatusMessage = nullptr);

  /** @brief Interactive Generate Special Members (Rule of 5) flow via FieldMethodPickerDialog. */
  static bool runGenerateSpecialMembers(SourceCodeView* view,
                                        QWidget* dialogParent = nullptr,
                                        QString* outStatusMessage = nullptr);

  /** @brief Interactive Generate Comparison Operators flow via FieldMethodPickerDialog. */
  static bool runGenerateComparisonOperators(SourceCodeView* view,
                                             QWidget* dialogParent = nullptr,
                                             QString* outStatusMessage = nullptr);

  /** @brief Interactive Move Definition Between Header and Source flow via HeaderSourceMover. */
  static bool runMoveHeaderSource(SourceCodeView* view,
                                  QWidget* dialogParent = nullptr,
                                  QString* outStatusMessage = nullptr);

  /**
   * @brief Converts a raw user prompt string into typed `ActionArguments` according to @p spec.
   *        Returns `std::nullopt` when the input is empty and `spec.allowEmpty` is false.
   */
  [[nodiscard]] static std::optional<core::refactor::ActionArguments> buildArgumentsFromInput(
      const core::refactor::ActionInputSpec& spec,
      const QString& rawInput);

  /**
   * @brief Prompts the user declaratively using `desc.inputSpec` (or returns `NoArgs{}` when
   *        `!desc.inputSpec.requiresPrompt()`). Returns `std::nullopt` if cancelled or invalid.
   */
  [[nodiscard]] static std::optional<core::refactor::ActionArguments> promptArgumentsForDescriptor(
      const core::refactor::ActionDescriptor& desc,
      const SourceCodeView* view,
      QWidget* dialogParent = nullptr);

  /**
   * @brief Resolves @p actionId from the active registry, prompts declaratively if required by its
   *        `ActionInputSpec`, and executes the planned edits against @p view.
   */
  static bool runServiceActionWithPrompt(
      SourceCodeView* view,
      QStringView actionId,
      QWidget* dialogParent = nullptr,
      QString* outStatusMessage = nullptr,
      const core::refactor::RefactorRegistry* registryOverride = nullptr);

  /**
   * @brief Merges live LSP code actions for @p view with available structured AST provider actions
   *        via `LspRefactorAdapter::mergeProviderActions(...)`.
   */
  [[nodiscard]] static QVector<core::LspCodeActionItem> mergeLiveLspAndAstActions(
      const SourceCodeView* view,
      const QVector<core::LspCodeActionItem>& lspActions,
      const core::refactor::RefactorRegistry* registryOverride = nullptr);

  /**
   * @brief Plans and executes a registered RefactorService action (for example Toggle Line Comment)
   *        against @p view, showing RefactorPreviewDialog only when required.
   */
  static bool executeServiceAction(SourceCodeView* view,
                                   QStringView actionId,
                                   const core::refactor::ActionArguments& args = core::refactor::NoArgs{},
                                   QWidget* dialogParent = nullptr,
                                   QString* outStatusMessage = nullptr,
                                   const core::refactor::RefactorRegistry* registryOverride = nullptr);

  /** @brief Convenience entry point for `SourceCodeView::toggleLineComment()`. */
  static bool toggleLineComment(SourceCodeView* view, QString* outStatusMessage = nullptr);

  /**
   * @brief Applies @p plan to @p view (and any paired open buffers or workspace files) atomically
   *        via WorkspaceEditTransaction, displaying RefactorPreviewDialog when @p allowPreviewDialog
   *        is true and `requiresPreview`, multi-file, or diagnostics are present.
   */
  static bool applyPlanWithOptionalPreview(const core::refactor::RefactorPlan& plan,
                                           SourceCodeView* view,
                                           QWidget* dialogParent = nullptr,
                                           QString* outStatusMessage = nullptr,
                                           bool allowPreviewDialog = true);
};

}  // namespace gridlock::ui
