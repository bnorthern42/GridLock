/**
 * @file EditingBehaviorPages.hpp
 * @brief Declarations of the Editing and Behavior settings page widgets.
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QString>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class EditingSettingsPage
 * @brief Configuration panel for indentation, tab stops, whitespace, and margin guidelines.
 */
class EditingSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit EditingSettingsPage(QWidget* parent = nullptr);

    int tabWidth() const;
    bool insertSpaces() const;
    bool showWhitespace() const;
    bool wordWrap() const;
    bool showEdgeColumn() const;
    int edgeColumn() const;
    bool rainbowBrackets() const;
    bool dataDocHighlighting() const;
    bool inlineVariableValues() const;
    bool stickyScroll() const;
    bool vimMode() const;
    int gutterMinWidthPx() const;
    int gutterMaxWidthPx() const;

    void loadFromSettings();

private:
    QSpinBox* m_tabWidthBox = nullptr;
    QComboBox* m_indentModeCombo = nullptr;
    QComboBox* m_whitespaceCombo = nullptr;
    QCheckBox* m_wordWrapCheck = nullptr;
    QCheckBox* m_showEdgeColumnCheck = nullptr;
    QSpinBox* m_edgeColumnBox = nullptr;
    QCheckBox* m_rainbowBracketsCheck = nullptr;
    QCheckBox* m_dataDocHighlightingCheck = nullptr;
    QCheckBox* m_inlineVarValuesCheck = nullptr;
    QCheckBox* m_stickyScrollCheck = nullptr;
    QCheckBox* m_vimModeCheck = nullptr;
    QSpinBox* m_gutterMinWidthBox = nullptr;
    QSpinBox* m_gutterMaxWidthBox = nullptr;
};

/**
 * @class BehaviorSettingsPage
 * @brief Configuration panel for session lifecycle and window focus behavior.
 */
class BehaviorSettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit BehaviorSettingsPage(QWidget* parent = nullptr);

    QString restoreBreakpoints() const;
    bool confirmQuit() const;
    bool focusOnStop() const;
    bool autoFocusStoppedRank() const;
    bool showVcsStatusBadge() const;
    QString vcsExecutablePath() const;

    void loadFromSettings();

private:
    QComboBox* m_restoreBreakpointsCheck = nullptr;
    QComboBox* m_confirmQuitCheck = nullptr;
    QComboBox* m_focusOnStopCheck = nullptr;
    QCheckBox* m_autoFocusStoppedRankCheck = nullptr;
    QCheckBox* m_vcsShowBadgeCheck = nullptr;
    QLineEdit* m_vcsExecutableEdit = nullptr;
};

}  // namespace gridlock::ui
