/**
 * @file EditingBehaviorPages.hpp
 * @brief Declarations of the Editing and Behavior settings page widgets.
 */

#pragma once

#include "../../../core/managers/ConfigManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QTableWidget>
#include <QToolButton>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class EditingSettingsPage
 * @brief Configuration panel for indentation, tab stops, whitespace, and margin guidelines.
 */
class EditingSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Editing preferences page.
    explicit EditingSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the configured tab width in spaces.
    int tabWidth() const;
    /// @brief Returns true if Tab inserts spaces.
    bool insertSpaces() const;
    /// @brief Returns true if whitespace glyphs are visible.
    bool showWhitespace() const;
    /// @brief Returns true if soft word wrap is enabled.
    bool wordWrap() const;
    /// @brief Returns true if the right-margin guide column is shown.
    bool showEdgeColumn() const;
    /// @brief Returns the column number for the right-margin guide.
    int edgeColumn() const;
    /// @brief Returns the configured edge column line hex color (empty = theme default).
    QString edgeColumnLineColor() const;
    /// @brief Updates the staged edge column line hex color and refreshes the swatch button.
    void setEdgeColumnLineColor(const QString& colorHex);
    /// @brief Returns the minimum typed identifier length before auto-triggering LSP completion.
    int lspCompletionMinChars() const;
    /// @brief Returns the configured completion documentation preview mode (`Always` or `HoverOnly`).
    core::ConfigManager::CompletionPreviewMode completionPreviewMode() const;
    /// @brief Returns true if rainbow bracket matching is enabled.
    bool rainbowBrackets() const;
    /// @brief Returns true if data-document (JSON/TOML/YAML) highlighting is enabled.
    bool dataDocHighlighting() const;
    /// @brief Returns true if inline debugger variable ghost values are enabled.
    bool inlineVariableValues() const;
    /// @brief Returns true if LSP inline type/parameter inlay hints are enabled.
    bool inlayHints() const;
    /// @brief Returns true if LSP inlay hints are hidden during ZEN Editing Mode.
    bool hideInlayHintsInZenMode() const;
    /// @brief Returns true if clangd BlockEnd inlay hints are enabled.
    bool inlayHintBlockEnd() const;
    /// @brief Returns true if clangd DefaultArguments inlay hints are enabled.
    bool inlayHintDefaultArguments() const;
    /// @brief Returns the clangd InlayHints.TypeNameLimit character cap.
    int inlayHintTypeNameLimit() const;
    /// @brief Returns true if LSP semantic highlighting & inactive `#ifdef` dimming are enabled.
    bool semanticHighlighting() const;
    /// @brief Returns true if Sticky Scroll scope headers are enabled.
    bool stickyScroll() const;
    /// @brief Returns true if the source code minimap preview feature is enabled.
    bool minimapEnabled() const;
    /// @brief Returns the staged minimap/vertical-scrollbar coexistence mode.
    core::ConfigManager::MinimapScrollbarMode minimapScrollbarMode() const;
    /// @brief Returns the active editing keymap mode (`"standard"`, `"vim"`, or `"emacs"`).
    QString editingMode() const;
    /// @brief Returns true if Vim modal editing is enabled.
    bool vimMode() const;
    /// @brief Returns true if Emacs editing mode is enabled.
    bool emacsMode() const;
    /// @brief Returns true if hybrid relative line numbers are enabled.
    bool relativeLineNumbers() const;
    /// @brief Returns true if automatic formatting on save is enabled.
    bool formatOnSave() const;
    /// @brief Returns the minimum gutter width in pixels.
    int gutterMinWidthPx() const;
    /// @brief Returns the maximum gutter width in pixels.
    int gutterMaxWidthPx() const;
    /// @brief Returns the staged `[treesitter]` configuration including per-language overrides.
    core::TreeSitterConfig treeSitterConfig() const;

    /// @brief Populates controls from `ConfigManager`.
    void loadFromSettings();
    /// @brief Refreshes the edge-column line color swatch button preview for the active theme.
    void refreshEdgeColumnLineSwatch();

private:
    QSpinBox* m_tabWidthBox = nullptr;
    QComboBox* m_indentModeCombo = nullptr;
    QComboBox* m_whitespaceCombo = nullptr;
    QCheckBox* m_wordWrapCheck = nullptr;
    QCheckBox* m_showEdgeColumnCheck = nullptr;
    QSpinBox* m_edgeColumnBox = nullptr;
    QToolButton* m_edgeColumnLineColorBtn = nullptr;
    QPushButton* m_edgeColumnLineResetBtn = nullptr;
    QString m_edgeColumnLineColor;
    QSpinBox* m_lspCompletionMinCharsBox = nullptr;
    QComboBox* m_completionPreviewModeCombo = nullptr;
    QCheckBox* m_rainbowBracketsCheck = nullptr;
    QCheckBox* m_dataDocHighlightingCheck = nullptr;
    QCheckBox* m_inlineVarValuesCheck = nullptr;
    QCheckBox* m_inlayHintsCheck = nullptr;
    QCheckBox* m_hideInlayInZenCheck = nullptr;
    QCheckBox* m_inlayBlockEndCheck = nullptr;
    QCheckBox* m_inlayDefaultArgsCheck = nullptr;
    QSpinBox* m_inlayTypeNameLimitBox = nullptr;
    QCheckBox* m_semanticHighlightingCheck = nullptr;
    QCheckBox* m_stickyScrollCheck = nullptr;
    QCheckBox* m_minimapEnabledCheck = nullptr;
    QComboBox* m_minimapScrollbarModeCombo = nullptr;
    QLabel* m_minimapScrollbarDisabledNote = nullptr;
    QComboBox* m_editingModeCombo = nullptr;
    QCheckBox* m_vimModeCheck = nullptr;
    QCheckBox* m_relativeLineNumbersCheck = nullptr;
    QCheckBox* m_formatOnSaveCheck = nullptr;
    QSpinBox* m_gutterMinWidthBox = nullptr;
    QSpinBox* m_gutterMaxWidthBox = nullptr;
    QCheckBox* m_tsEnabledCheck = nullptr;
    QCheckBox* m_tsHighlightCheck = nullptr;
    QCheckBox* m_tsInjectionsCheck = nullptr;
    QCheckBox* m_tsFoldsCheck = nullptr;
    QCheckBox* m_tsIndentsCheck = nullptr;
    QCheckBox* m_tsPreferLspSemanticCheck = nullptr;
    QSpinBox* m_tsMaxFileSizeKbBox = nullptr;
    QComboBox* m_tsOnMissingGrammarCombo = nullptr;
    QTableWidget* m_tsLanguagesTable = nullptr;
    core::TreeSitterConfig m_baseTreeSitterConfig;
};

/**
 * @class BehaviorSettingsPage
 * @brief Configuration panel for session lifecycle and window focus behavior.
 */
class BehaviorSettingsPage : public QWidget {
    Q_OBJECT

public:
    /// @brief Constructs the Behavior preferences page.
    explicit BehaviorSettingsPage(QWidget* parent = nullptr);

    /// @brief Returns the configured `workspace.open_project_mode` policy (`Ask`, `ThisWindow`, `NewWindow`).
    core::ConfigManager::OpenProjectWindowMode openProjectWindowMode() const;
    /// @brief Returns the breakpoint restoration policy (`"all"`, `"ask"`, `"none"`).
    QString restoreBreakpoints() const;
    /// @brief Returns true if quitting with an active session asks confirmation.
    bool confirmQuit() const;
    /// @brief Returns true if the window raises/focuses on debugger stop.
    bool focusOnStop() const;
    /// @brief Returns true if the UI switches active focus to the newly stopped rank.
    bool autoFocusStoppedRank() const;
    /// @brief Returns true if the status bar shows the VCS branch badge.
    bool showVcsStatusBadge() const;
    /// @brief Returns the configured VCS (`git`) executable path.
    QString vcsExecutablePath() const;
    /// @brief Returns the configured terminal logging level (`"off"`, `"warn"`, `"info"`, `"trace"`).
    QString terminalLogLevel() const;

    /// @brief Populates controls from `ConfigManager`.
    void loadFromSettings();

private:
    QComboBox* m_openProjectModeCombo = nullptr;
    QComboBox* m_restoreBreakpointsCheck = nullptr;
    QComboBox* m_confirmQuitCheck = nullptr;
    QComboBox* m_focusOnStopCheck = nullptr;
    QCheckBox* m_autoFocusStoppedRankCheck = nullptr;
    QCheckBox* m_vcsShowBadgeCheck = nullptr;
    QLineEdit* m_vcsExecutableEdit = nullptr;
    QComboBox* m_terminalLogLevelCombo = nullptr;
    QPushButton* m_terminalLogResetBtn = nullptr;
};

}  // namespace gridlock::ui
