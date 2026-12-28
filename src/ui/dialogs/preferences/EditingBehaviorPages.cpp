/**
 * @file EditingBehaviorPages.cpp
 * @brief Implementations of EditingSettingsPage and BehaviorSettingsPage widgets.
 */

#include "EditingBehaviorPages.hpp"
#include "PreferencesFormHelpers.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <cmath>

#include <QColorDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace gridlock::ui {

using prefs_detail::addFormNote;
using prefs_detail::createStandardPageForm;

// ============================================================================
// EditingSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs the source editor configuration page.
 * @param parent Optional parent widget.
 */
EditingSettingsPage::EditingSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Editing</b>"));

    // Tab stop width spinner.
    m_tabWidthBox = new QSpinBox(this);
    m_tabWidthBox->setRange(1, 16);
    m_tabWidthBox->setValue(4);
    m_tabWidthBox->setToolTip(
        tr("Number of spaces that represent one tab stop in the source view."));
    form->addRow(tr("Tab Width:"), m_tabWidthBox);

    // Indentation character mode (spaces vs hard tabs).
    m_indentModeCombo = new QComboBox(this);
    m_indentModeCombo->addItems({tr("Spaces"), tr("Tabs")});
    m_indentModeCombo->setToolTip(
        tr("Whether to insert spaces or a real tab character when Tab is pressed."));
    form->addRow(tr("Indent With:"), m_indentModeCombo);

    // Whitespace glyph visibility.
    m_whitespaceCombo = new QComboBox(this);
    m_whitespaceCombo->addItems({tr("Hidden"), tr("Visible")});
    m_whitespaceCombo->setToolTip(
        tr("Show invisible whitespace characters in the editor."));
    form->addRow(tr("Whitespace:"), m_whitespaceCombo);

    // Word wrap mode toggle.
    m_wordWrapCheck = new QCheckBox(tr("Enable Word Wrap"), this);
    m_wordWrapCheck->setObjectName(QStringLiteral("wordWrapCheck"));
    m_wordWrapCheck->setToolTip(tr("Wrap long lines to fit the editor viewport width."));
    form->addRow(QString(), m_wordWrapCheck);

    // Edge column guide marker controls.
    m_showEdgeColumnCheck = new QCheckBox(tr("Show Edge Column Line"), this);
    m_showEdgeColumnCheck->setObjectName(QStringLiteral("showEdgeColumnCheck"));
    m_showEdgeColumnCheck->setToolTip(
        tr("Display a faint vertical guide line at the specified character column."));
    form->addRow(QString(), m_showEdgeColumnCheck);

    m_edgeColumnBox = new QSpinBox(this);
    m_edgeColumnBox->setRange(1, 300);
    m_edgeColumnBox->setValue(80);
    m_edgeColumnBox->setToolTip(
        tr("The character column index at which the faint vertical edge line is drawn."));
    form->addRow(tr("Edge Column:"), m_edgeColumnBox);

    auto* lineColorRow = new QWidget(this);
    auto* lineColorLay = new QHBoxLayout(lineColorRow);
    lineColorLay->setContentsMargins(0, 0, 0, 0);
    lineColorLay->setSpacing(8);
    m_edgeColumnLineColorBtn = new QToolButton(lineColorRow);
    m_edgeColumnLineColorBtn->setObjectName(QStringLiteral("edgeColumnLineColorBtn"));
    m_edgeColumnLineColorBtn->setAccessibleName(tr("Edge column line color"));
    m_edgeColumnLineColorBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_edgeColumnLineColorBtn->setCursor(Qt::PointingHandCursor);
    const QFontMetrics swatchFm(gridlock::core::managers::ThemeManager::uiFont());
    m_edgeColumnLineColorBtn->setMinimumHeight((std::max)(26, swatchFm.height() + 10));
    m_edgeColumnLineColorBtn->setMinimumWidth((std::max)(116, swatchFm.horizontalAdvance(tr("Theme Default")) + 28));
    connect(m_edgeColumnLineColorBtn, &QToolButton::clicked, this, [this]() {
        const auto pal = gridlock::core::managers::ThemeManager::activePalette();
        QColor fallback(pal.textHex);
        fallback.setAlpha(pal.isDark ? 38 : 42);
        const QColor initial = (!m_edgeColumnLineColor.isEmpty() && QColor::isValidColorName(m_edgeColumnLineColor))
                                   ? QColor(m_edgeColumnLineColor)
                                   : fallback;
        const QColor picked = QColorDialog::getColor(
            initial, this, tr("Select Edge Column Line Color"), QColorDialog::ShowAlphaChannel);
        if (!picked.isValid()) return;
        m_edgeColumnLineColor =
            picked.name(picked.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb).toLower();
        refreshEdgeColumnLineSwatch();
    });
    m_edgeColumnLineResetBtn = new QPushButton(tr("Reset Default"), lineColorRow);
    m_edgeColumnLineResetBtn->setObjectName(QStringLiteral("edgeColumnLineResetBtn"));
    m_edgeColumnLineResetBtn->setCursor(Qt::PointingHandCursor);
    m_edgeColumnLineResetBtn->setToolTip(
        tr("Reset the edge column line color back to the active theme default."));
    connect(m_edgeColumnLineResetBtn, &QPushButton::clicked, this, [this]() {
        m_edgeColumnLineColor.clear();
        refreshEdgeColumnLineSwatch();
    });
    lineColorLay->addWidget(m_edgeColumnLineColorBtn);
    lineColorLay->addWidget(m_edgeColumnLineResetBtn);
    lineColorLay->addStretch(1);
    form->addRow(tr("Edge Column Line Color:"), lineColorRow);
    connect(m_showEdgeColumnCheck, &QCheckBox::toggled, this,
            [this](bool) { refreshEdgeColumnLineSwatch(); });
    connect(&gridlock::core::managers::ThemeManager::instance(),
            &gridlock::core::managers::ThemeManager::themeChanged, this,
            [this](const QString&) { refreshEdgeColumnLineSwatch(); });

    // Rainbow Brackets nesting depth highlighting toggle.
    m_rainbowBracketsCheck = new QCheckBox(
        tr("Enable Rainbow Brackets (colorize nested (), {}, [] depth)"), this);
    m_rainbowBracketsCheck->setObjectName(QStringLiteral("rainbowBracketsCheck"));
    m_rainbowBracketsCheck->setToolTip(
        tr("Colorize nested parentheses, braces, and brackets by depth while ignoring strings and comments."));
    form->addRow(QString(), m_rainbowBracketsCheck);

    // TOML, YAML, Markdown, and CSV syntax highlighting toggle.
    m_dataDocHighlightingCheck = new QCheckBox(
        tr("Syntax Highlighting for Config && Docs (TOML, YAML, MD, CSV)"), this);
    m_dataDocHighlightingCheck->setObjectName(QStringLiteral("dataDocHighlightingCheck"));
    m_dataDocHighlightingCheck->setToolTip(
        tr("Apply theme-aware syntax highlighting to TOML, YAML, Markdown, and CSV/TSV files."));
    form->addRow(QString(), m_dataDocHighlightingCheck);

    // CLion-style inline variable ghost values toggle when paused.
    m_inlineVarValuesCheck = new QCheckBox(
        tr("Show Inline Variable Values when Paused (ghost text)"), this);
    m_inlineVarValuesCheck->setObjectName(QStringLiteral("inlineVarValuesCheck"));
    m_inlineVarValuesCheck->setToolTip(
        tr("Render live local variable values as muted italic ghost text after lines while paused."));
    form->addRow(QString(), m_inlineVarValuesCheck);

    // Non-destructive LSP virtual type & parameter inlay pills (`editor.inlay_hints`).
    m_inlayHintsCheck = new QCheckBox(
        tr("Show LSP Inlay Hints (deduced auto types && parameter names)"), this);
    m_inlayHintsCheck->setObjectName(QStringLiteral("inlayHintsCheck"));
    m_inlayHintsCheck->setToolTip(
        tr("Display non-destructive virtual type and parameter pills from clangd / fortls."));
    form->addRow(QString(), m_inlayHintsCheck);

    m_hideInlayInZenCheck = new QCheckBox(
        tr("Hide LSP Inlay Hints in ZEN Editing Mode"), this);
    m_hideInlayInZenCheck->setObjectName(QStringLiteral("hideInlayHintsInZenCheck"));
    m_hideInlayInZenCheck->setToolTip(
        tr("Suppress virtual LSP inlay-hint pills while distraction-free ZEN Editing Mode is active."));
    form->addRow(QString(), m_hideInlayInZenCheck);

    m_inlayBlockEndCheck = new QCheckBox(
        tr("Show clangd Block-End Inlay Hints"), this);
    m_inlayBlockEndCheck->setObjectName(QStringLiteral("inlayBlockEndCheck"));
    m_inlayBlockEndCheck->setToolTip(tr("Enable clangd InlayHints.BlockEnd hints."));
    form->addRow(QString(), m_inlayBlockEndCheck);

    m_inlayDefaultArgsCheck = new QCheckBox(
        tr("Show clangd Default Argument Inlay Hints"), this);
    m_inlayDefaultArgsCheck->setObjectName(QStringLiteral("inlayDefaultArgsCheck"));
    m_inlayDefaultArgsCheck->setToolTip(tr("Enable clangd InlayHints.DefaultArguments hints."));
    form->addRow(QString(), m_inlayDefaultArgsCheck);

    m_inlayTypeNameLimitBox = new QSpinBox(this);
    m_inlayTypeNameLimitBox->setObjectName(QStringLiteral("inlayTypeNameLimitBox"));
    m_inlayTypeNameLimitBox->setRange(0, 128);
    m_inlayTypeNameLimitBox->setValue(24);
    m_inlayTypeNameLimitBox->setSuffix(tr(" chars"));
    form->addRow(tr("Inlay Hint Type Name Limit:"), m_inlayTypeNameLimitBox);

    m_semanticHighlightingCheck = new QCheckBox(
        tr("Enable LSP Semantic Highlighting && Inactive #ifdef Dimming"), this);
    m_semanticHighlightingCheck->setObjectName(QStringLiteral("semanticHighlightingCheck"));
    m_semanticHighlightingCheck->setToolTip(
        tr("Layer clangd semantic token modifiers (deduced auto, virtual, readonly, deprecated, mutable T&) and dim inactive #if 0 / #ifdef preprocessor blocks."));
    form->addRow(QString(), m_semanticHighlightingCheck);

    m_lspCompletionMinCharsBox = new QSpinBox(this);
    m_lspCompletionMinCharsBox->setObjectName(QStringLiteral("lspCompletionMinCharsSpin"));
    m_lspCompletionMinCharsBox->setRange(1, 10);
    m_lspCompletionMinCharsBox->setValue(3);
    m_lspCompletionMinCharsBox->setSuffix(tr(" chars"));
    m_lspCompletionMinCharsBox->setToolTip(
        tr("Minimum typed identifier characters before auto-triggering LSP completion. "
           "Ctrl+Space and member access triggers (., ->, ::, %) always trigger immediately."));
    form->addRow(tr("LSP completion start characters:"), m_lspCompletionMinCharsBox);

    m_completionPreviewModeCombo = new QComboBox(this);
    m_completionPreviewModeCombo->setObjectName(QStringLiteral("lspCompletionPreviewModeCombo"));
    m_completionPreviewModeCombo->setAccessibleName(
        tr("LSP completion documentation preview mode"));
    m_completionPreviewModeCombo->addItem(tr("Always shown"), QStringLiteral("always"));
    m_completionPreviewModeCombo->addItem(tr("Only on hover"), QStringLiteral("hover_only"));
    m_completionPreviewModeCombo->setToolTip(
        tr("Choose whether the completion documentation drawer opens automatically alongside "
           "the completion list (Always shown) or stays hidden until you hover a completion "
           "item or the info icon (Only on hover)."));
    form->addRow(tr("Completion documentation preview:"), m_completionPreviewModeCombo);

    m_formatOnSaveCheck = new QCheckBox(
        tr("Format on Save (clang-format for C/C++, fprettify for Fortran)"), this);
    m_formatOnSaveCheck->setObjectName(QStringLiteral("formatOnSaveCheck"));
    m_formatOnSaveCheck->setToolTip(
        tr("Automatically format supported C/C++ and Fortran files before writing to disk while preserving breakpoints."));
    form->addRow(QString(), m_formatOnSaveCheck);

    // Sticky Scope Headers pinned at the top of EditorViewport while scrolling.
    m_stickyScrollCheck = new QCheckBox(
        tr("Pin Sticky Scope Headers at Top of Editor"), this);
    m_stickyScrollCheck->setObjectName(QStringLiteral("stickyScrollCheck"));
    m_stickyScrollCheck->setToolTip(
        tr("Pin enclosing namespace, class/struct, function, and loop headers while scrolling."));
    form->addRow(QString(), m_stickyScrollCheck);

    // Master switch for the right-edge source code minimap preview and its menu toggles.
    m_minimapEnabledCheck = new QCheckBox(
        tr("Enable Code Minimap"), this);
    m_minimapEnabledCheck->setObjectName(QStringLiteral("editorMinimapEnabledCheck"));
    m_minimapEnabledCheck->setAccessibleName(tr("Enable Code Minimap"));
    m_minimapEnabledCheck->setToolTip(
        tr("Enable the right-edge code minimap preview and its View and editor context menu toggles. "
           "Disabling this hides the minimap across all editors and removes the menu toggles."));
    form->addRow(QString(), m_minimapEnabledCheck);

    // Minimap and vertical scrollbar coexistence selector + disabled explanatory note.
    auto* minimapModeContainer = new QWidget(this);
    auto* minimapModeLay = new QVBoxLayout(minimapModeContainer);
    minimapModeLay->setContentsMargins(0, 0, 0, 0);
    minimapModeLay->setSpacing(4);
    m_minimapScrollbarModeCombo = new QComboBox(minimapModeContainer);
    m_minimapScrollbarModeCombo->setObjectName(QStringLiteral("prefsMinimapScrollbarModeCombo"));
    m_minimapScrollbarModeCombo->setAccessibleName(tr("Minimap Scrollbar Mode"));
    m_minimapScrollbarModeCombo->addItem(tr("Show both minimap and scrollbar"), QStringLiteral("both"));
    m_minimapScrollbarModeCombo->addItem(
        tr("Replace vertical scrollbar with minimap"), QStringLiteral("replace_scrollbar"));
    m_minimapScrollbarModeCombo->setToolTip(
        tr("Choose whether to keep the standard vertical scrollbar alongside the minimap or let the "
           "minimap replace it while visible. The standard scrollbar automatically returns whenever "
           "the minimap is hidden or disabled."));
    m_minimapScrollbarDisabledNote = new QLabel(
        tr("Standard scrollbar is always shown when minimap is disabled."), minimapModeContainer);
    m_minimapScrollbarDisabledNote->setObjectName(QStringLiteral("prefsMinimapScrollbarDisabledNote"));
    m_minimapScrollbarDisabledNote->setProperty("role", QStringLiteral("formNote"));
    m_minimapScrollbarDisabledNote->setWordWrap(true);
    minimapModeLay->addWidget(m_minimapScrollbarModeCombo);
    minimapModeLay->addWidget(m_minimapScrollbarDisabledNote);
    form->addRow(tr("Minimap Scrollbar Mode:"), minimapModeContainer);

    auto syncMinimapScrollbarUi = [this](bool enabled) {
        if (m_minimapScrollbarModeCombo) m_minimapScrollbarModeCombo->setEnabled(enabled);
        if (m_minimapScrollbarDisabledNote) m_minimapScrollbarDisabledNote->setVisible(!enabled);
    };
    connect(m_minimapEnabledCheck, &QCheckBox::toggled, this, syncMinimapScrollbarUi);
    syncMinimapScrollbarUi(true);

    // Mutually exclusive Keymap / Editing Mode selector: Standard, Vim, or Emacs.
    m_editingModeCombo = new QComboBox(this);
    m_editingModeCombo->setObjectName(QStringLiteral("editingModeCombo"));
    m_editingModeCombo->addItem(tr("Standard"), QStringLiteral("standard"));
    m_editingModeCombo->addItem(tr("Vim (Modal)"), QStringLiteral("vim"));
    m_editingModeCombo->addItem(tr("Emacs"), QStringLiteral("emacs"));
    m_editingModeCombo->setToolTip(
        tr("Select mutually exclusive editor keymap mode: Standard, Vim modal editing "
           "(editor.vim_mode), or Emacs keymap with mark/region, kill ring, and C-x chords (editor.emacs_mode)."));
    form->addRow(tr("Keymap / Editing Mode:"), m_editingModeCombo);

    // Hidden synchronized proxy checkbox kept for backward compatibility with existing tests.
    m_vimModeCheck = new QCheckBox(
        tr("Enable Vim modal editing (editor.vim_mode)"), this);
    m_vimModeCheck->setObjectName(QStringLiteral("vimModeCheck"));
    m_vimModeCheck->setVisible(false);
    connect(m_editingModeCombo, &QComboBox::currentIndexChanged, this, [this]() {
        if (!m_vimModeCheck) return;
        const bool isVim = (editingMode() == QLatin1String("vim"));
        if (m_vimModeCheck->isChecked() != isVim) {
            m_vimModeCheck->blockSignals(true);
            m_vimModeCheck->setChecked(isVim);
            m_vimModeCheck->blockSignals(false);
        }
    });
    connect(m_vimModeCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_editingModeCombo) return;
        const QString target = checked ? QStringLiteral("vim")
                                       : (editingMode() == QLatin1String("vim")
                                              ? QStringLiteral("standard")
                                              : editingMode());
        const int idx = m_editingModeCombo->findData(target);
        if (idx >= 0 && m_editingModeCombo->currentIndex() != idx) {
            m_editingModeCombo->blockSignals(true);
            m_editingModeCombo->setCurrentIndex(idx);
            m_editingModeCombo->blockSignals(false);
        }
    });

    // Hybrid relative line numbers (`editor.relative_line_numbers`).
    m_relativeLineNumbersCheck = new QCheckBox(
        tr("Relative line numbers"), this);
    m_relativeLineNumbersCheck->setObjectName(QStringLiteral("relativeLineNumbersCheck"));
    m_relativeLineNumbersCheck->setToolTip(
        tr("Show line distances relative to the cursor line; keep the current line absolute."));
    form->addRow(QString(), m_relativeLineNumbersCheck);
    gridlock::core::ConfigManager::instance().registerRelativeLineNumbersListener(
        this, [this](bool enabled) {
            if (!m_relativeLineNumbersCheck) return;
            m_relativeLineNumbersCheck->blockSignals(true);
            m_relativeLineNumbersCheck->setChecked(enabled);
            m_relativeLineNumbersCheck->blockSignals(false);
        });

    // Dynamic multi-point editor gutter width bounds (min / max px).
    m_gutterMinWidthBox = new QSpinBox(this);
    m_gutterMinWidthBox->setObjectName(QStringLiteral("gutterMinWidthSpin"));
    m_gutterMinWidthBox->setRange(20, 64);
    m_gutterMinWidthBox->setValue(28);
    m_gutterMinWidthBox->setSuffix(QStringLiteral(" px"));
    m_gutterMinWidthBox->setToolTip(
        tr("Base minimum width for the editor event-point marker gutter (20-64 px)."));
    form->addRow(tr("Min Gutter Width:"), m_gutterMinWidthBox);

    m_gutterMaxWidthBox = new QSpinBox(this);
    m_gutterMaxWidthBox->setObjectName(QStringLiteral("gutterMaxWidthSpin"));
    m_gutterMaxWidthBox->setRange(28, 160);
    m_gutterMaxWidthBox->setValue(72);
    m_gutterMaxWidthBox->setSuffix(QStringLiteral(" px"));
    m_gutterMaxWidthBox->setToolTip(
        tr("Maximum auto-expansion cap when stacking multiple event points on a line (collapses excess to +N)."));
    form->addRow(tr("Max Gutter Width:"), m_gutterMaxWidthBox);

    connect(m_gutterMinWidthBox, &QSpinBox::valueChanged, this, [this](int minVal) {
        if (m_gutterMaxWidthBox && m_gutterMaxWidthBox->value() < minVal) {
            m_gutterMaxWidthBox->setValue(minVal);
        }
    });
    connect(m_gutterMaxWidthBox, &QSpinBox::valueChanged, this, [this](int maxVal) {
        if (m_gutterMinWidthBox && maxVal < m_gutterMinWidthBox->value()) {
            m_gutterMinWidthBox->setValue(maxVal);
        }
    });

    auto* tsHeader = new QLabel(tr("<b>Tree-sitter Syntax Engine</b>"), this);
    tsHeader->setObjectName(QStringLiteral("treeSitterSectionHeader"));
    form->addRow(tsHeader);

    m_tsEnabledCheck = new QCheckBox(tr("Enable Tree-sitter parsing"), this);
    m_tsEnabledCheck->setObjectName(QStringLiteral("tsEnabledCheck"));
    m_tsEnabledCheck->setAccessibleName(tr("Enable Tree-sitter syntax engine"));
    form->addRow(QString(), m_tsEnabledCheck);

    m_tsHighlightCheck = new QCheckBox(tr("Enable Tree-sitter syntax highlighting"), this);
    m_tsHighlightCheck->setObjectName(QStringLiteral("tsHighlightCheck"));
    m_tsHighlightCheck->setAccessibleName(tr("Enable Tree-sitter syntax highlighting"));
    form->addRow(QString(), m_tsHighlightCheck);

    m_tsInjectionsCheck = new QCheckBox(tr("Enable embedded language injections"), this);
    m_tsInjectionsCheck->setObjectName(QStringLiteral("tsInjectionsCheck"));
    m_tsInjectionsCheck->setAccessibleName(tr("Enable Tree-sitter embedded language injections"));
    form->addRow(QString(), m_tsInjectionsCheck);

    m_tsFoldsCheck = new QCheckBox(tr("Enable AST-based code folding"), this);
    m_tsFoldsCheck->setObjectName(QStringLiteral("tsFoldsCheck"));
    m_tsFoldsCheck->setAccessibleName(tr("Enable Tree-sitter AST code folding"));
    form->addRow(QString(), m_tsFoldsCheck);

    m_tsIndentsCheck = new QCheckBox(tr("Enable Tree-sitter auto-indent"), this);
    m_tsIndentsCheck->setObjectName(QStringLiteral("tsIndentsCheck"));
    m_tsIndentsCheck->setAccessibleName(tr("Enable Tree-sitter auto-indent"));
    form->addRow(QString(), m_tsIndentsCheck);

    m_tsPreferLspSemanticCheck = new QCheckBox(
        tr("Prefer LSP semantic tokens over Tree-sitter ranges"), this);
    m_tsPreferLspSemanticCheck->setObjectName(QStringLiteral("tsPreferLspSemanticCheck"));
    m_tsPreferLspSemanticCheck->setAccessibleName(
        tr("Prefer LSP semantic tokens over Tree-sitter ranges"));
    form->addRow(QString(), m_tsPreferLspSemanticCheck);

    m_tsMaxFileSizeKbBox = new QSpinBox(this);
    m_tsMaxFileSizeKbBox->setObjectName(QStringLiteral("tsMaxFileSizeKbSpin"));
    m_tsMaxFileSizeKbBox->setAccessibleName(tr("Tree-sitter maximum file size in kilobytes"));
    m_tsMaxFileSizeKbBox->setRange(1, 65536);
    m_tsMaxFileSizeKbBox->setValue(1024);
    m_tsMaxFileSizeKbBox->setSuffix(tr(" KB"));
    form->addRow(tr("Tree-sitter Max File Size:"), m_tsMaxFileSizeKbBox);

    m_tsOnMissingGrammarCombo = new QComboBox(this);
    m_tsOnMissingGrammarCombo->setObjectName(QStringLiteral("tsOnMissingGrammarCombo"));
    m_tsOnMissingGrammarCombo->setAccessibleName(
        tr("Behavior when Tree-sitter grammar is missing or file exceeds size limit"));
    m_tsOnMissingGrammarCombo->addItem(tr("Fallback to built-in highlighter"), QStringLiteral("fallback"));
    m_tsOnMissingGrammarCombo->addItem(tr("Plain unhighlighted text"), QStringLiteral("plain"));
    form->addRow(tr("On Missing Grammar / Oversize:"), m_tsOnMissingGrammarCombo);

    m_tsLanguagesTable = new QTableWidget(0, 4, this);
    m_tsLanguagesTable->setObjectName(QStringLiteral("tsLanguagesTable"));
    m_tsLanguagesTable->setAccessibleName(tr("Per-language Tree-sitter highlighting overrides"));
    m_tsLanguagesTable->setHorizontalHeaderLabels(
        {tr("Language"), tr("Enabled"), tr("Highlight"), tr("Extensions")});
    m_tsLanguagesTable->verticalHeader()->setVisible(false);
    m_tsLanguagesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tsLanguagesTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tsLanguagesTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tsLanguagesTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tsLanguagesTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tsLanguagesTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_tsLanguagesTable->setMinimumHeight((std::max)(fontMetrics().height() * 9, fontMetrics().lineSpacing() * 8));
    form->addRow(tr("Languages:"), m_tsLanguagesTable);

    loadFromSettings();
}

int EditingSettingsPage::tabWidth() const { return m_tabWidthBox->value(); }
bool EditingSettingsPage::insertSpaces() const { return m_indentModeCombo->currentIndex() == 0; }
bool EditingSettingsPage::showWhitespace() const { return m_whitespaceCombo->currentIndex() == 1; }
bool EditingSettingsPage::wordWrap() const { return m_wordWrapCheck->isChecked(); }
bool EditingSettingsPage::showEdgeColumn() const { return m_showEdgeColumnCheck->isChecked(); }
int EditingSettingsPage::edgeColumn() const { return m_edgeColumnBox->value(); }
QString EditingSettingsPage::edgeColumnLineColor() const { return m_edgeColumnLineColor; }
void EditingSettingsPage::setEdgeColumnLineColor(const QString& colorHex) {
    const QString trimmed = colorHex.trimmed();
    if (trimmed.isEmpty() || !QColor::isValidColorName(trimmed)) {
        m_edgeColumnLineColor.clear();
    } else {
        const QColor c(trimmed);
        m_edgeColumnLineColor = c.name(c.alpha() < 255 ? QColor::HexArgb : QColor::HexRgb).toLower();
    }
    refreshEdgeColumnLineSwatch();
}
int EditingSettingsPage::lspCompletionMinChars() const {
    return m_lspCompletionMinCharsBox ? m_lspCompletionMinCharsBox->value() : 3;
}
core::ConfigManager::CompletionPreviewMode EditingSettingsPage::completionPreviewMode() const {
    if (m_completionPreviewModeCombo &&
        m_completionPreviewModeCombo->currentData().toString() == QLatin1String("hover_only")) {
        return core::ConfigManager::CompletionPreviewMode::HoverOnly;
    }
    return core::ConfigManager::CompletionPreviewMode::Always;
}

void EditingSettingsPage::refreshEdgeColumnLineSwatch() {
    const bool enabled = showEdgeColumn();
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor canvas(pal.canvasHex);
    QColor defLine(pal.textHex);
    defLine.setAlpha(pal.isDark ? 38 : 42);
    const bool isCustom = !m_edgeColumnLineColor.isEmpty() && QColor::isValidColorName(m_edgeColumnLineColor);
    const QColor overlay = isCustom ? QColor(m_edgeColumnLineColor) : defLine;
    const double a = overlay.alphaF();
    const QColor blended(
        static_cast<int>(std::round(canvas.red() * (1.0 - a) + overlay.red() * a)),
        static_cast<int>(std::round(canvas.green() * (1.0 - a) + overlay.green() * a)),
        static_cast<int>(std::round(canvas.blue() * (1.0 - a) + overlay.blue() * a)));
    const double lum = 0.299 * blended.red() + 0.587 * blended.green() + 0.114 * blended.blue();
    const QString fgHex = (lum >= 145.0) ? pal.contrastDarkTextHex : pal.contrastLightTextHex;

    if (m_edgeColumnLineColorBtn) {
        const QFontMetrics swatchFm(gridlock::core::managers::ThemeManager::uiFont());
        m_edgeColumnLineColorBtn->setEnabled(enabled);
        m_edgeColumnLineColorBtn->setText(isCustom ? m_edgeColumnLineColor : tr("Theme Default"));
        m_edgeColumnLineColorBtn->setMinimumHeight((std::max)(26, swatchFm.height() + 10));
        m_edgeColumnLineColorBtn->setMinimumWidth(
            (std::max)(116, swatchFm.horizontalAdvance(m_edgeColumnLineColorBtn->text()) + 28));
        m_edgeColumnLineColorBtn->setToolTip(
            isCustom ? tr("Edge column line color: %1 (click to change)").arg(m_edgeColumnLineColor)
                     : tr("Using subtle theme-aware default line color (click to pick custom color)"));
        m_edgeColumnLineColorBtn->setStyleSheet(
            QStringLiteral("QToolButton#edgeColumnLineColorBtn { background-color: %1; color: %2; "
                           "border: 1px solid %3; border-radius: 5px; padding: 3px 10px; font-weight: 600; }"
                           "QToolButton#edgeColumnLineColorBtn:hover { border: 1.5px solid %4; }"
                           "QToolButton#edgeColumnLineColorBtn:focus { border: 1.5px solid %4; outline: none; }"
                           "QToolButton#edgeColumnLineColorBtn:disabled { background-color: %5; color: %6; border: 1px solid %3; }")
                .arg(blended.name(), fgHex, pal.borderHex, pal.accentHex, pal.disabledBgHex, pal.disabledTextHex));
    }
    if (m_edgeColumnLineResetBtn) {
        m_edgeColumnLineResetBtn->setEnabled(enabled && isCustom);
    }
}
bool EditingSettingsPage::rainbowBrackets() const { return m_rainbowBracketsCheck->isChecked(); }
bool EditingSettingsPage::dataDocHighlighting() const { return m_dataDocHighlightingCheck->isChecked(); }
bool EditingSettingsPage::inlineVariableValues() const { return m_inlineVarValuesCheck->isChecked(); }
bool EditingSettingsPage::inlayHints() const { return !m_inlayHintsCheck || m_inlayHintsCheck->isChecked(); }
bool EditingSettingsPage::semanticHighlighting() const {
    return !m_semanticHighlightingCheck || m_semanticHighlightingCheck->isChecked();
}
bool EditingSettingsPage::hideInlayHintsInZenMode() const {
    return !m_hideInlayInZenCheck || m_hideInlayInZenCheck->isChecked();
}
bool EditingSettingsPage::inlayHintBlockEnd() const {
    return m_inlayBlockEndCheck && m_inlayBlockEndCheck->isChecked();
}
bool EditingSettingsPage::inlayHintDefaultArguments() const {
    return m_inlayDefaultArgsCheck && m_inlayDefaultArgsCheck->isChecked();
}
int EditingSettingsPage::inlayHintTypeNameLimit() const {
    return m_inlayTypeNameLimitBox ? m_inlayTypeNameLimitBox->value() : 24;
}
bool EditingSettingsPage::stickyScroll() const { return m_stickyScrollCheck->isChecked(); }
bool EditingSettingsPage::minimapEnabled() const {
    return !m_minimapEnabledCheck || m_minimapEnabledCheck->isChecked();
}
core::ConfigManager::MinimapScrollbarMode EditingSettingsPage::minimapScrollbarMode() const {
    if (!m_minimapScrollbarModeCombo) return core::ConfigManager::MinimapScrollbarMode::Both;
    return core::ConfigManager::parseMinimapScrollbarMode(
        m_minimapScrollbarModeCombo->currentData().toString());
}
QString EditingSettingsPage::editingMode() const {
    return m_editingModeCombo ? m_editingModeCombo->currentData().toString() : QStringLiteral("standard");
}
bool EditingSettingsPage::vimMode() const { return editingMode() == QLatin1String("vim"); }
bool EditingSettingsPage::emacsMode() const { return editingMode() == QLatin1String("emacs"); }
bool EditingSettingsPage::relativeLineNumbers() const {
    return m_relativeLineNumbersCheck && m_relativeLineNumbersCheck->isChecked();
}
bool EditingSettingsPage::formatOnSave() const {
    return m_formatOnSaveCheck && m_formatOnSaveCheck->isChecked();
}
int EditingSettingsPage::gutterMinWidthPx() const {
    return m_gutterMinWidthBox ? m_gutterMinWidthBox->value() : 28;
}
int EditingSettingsPage::gutterMaxWidthPx() const {
    const int minW = gutterMinWidthPx();
    return m_gutterMaxWidthBox ? (std::max)(minW, m_gutterMaxWidthBox->value()) : (std::max)(minW, 72);
}

core::TreeSitterConfig EditingSettingsPage::treeSitterConfig() const {
    core::TreeSitterConfig cfg = m_baseTreeSitterConfig;
    if (m_tsEnabledCheck) cfg.enabled = m_tsEnabledCheck->isChecked();
    if (m_tsHighlightCheck) cfg.highlight = m_tsHighlightCheck->isChecked();
    if (m_tsInjectionsCheck) cfg.injections = m_tsInjectionsCheck->isChecked();
    if (m_tsFoldsCheck) cfg.folds = m_tsFoldsCheck->isChecked();
    if (m_tsIndentsCheck) cfg.indents = m_tsIndentsCheck->isChecked();
    if (m_tsPreferLspSemanticCheck) cfg.preferLspSemantic = m_tsPreferLspSemanticCheck->isChecked();
    if (m_tsMaxFileSizeKbBox) cfg.maxFileSizeKb = m_tsMaxFileSizeKbBox->value();
    if (m_tsOnMissingGrammarCombo) {
        cfg.onMissingGrammar = core::TreeSitterConfig::normalizeOnMissingGrammar(
            m_tsOnMissingGrammarCombo->currentData().toString());
    }
    if (m_tsLanguagesTable) {
        QMap<QString, core::TreeSitterLanguageConfig> overrides;
        for (int row = 0; row < m_tsLanguagesTable->rowCount(); ++row) {
            const auto* idItem = m_tsLanguagesTable->item(row, 0);
            const auto* enItem = m_tsLanguagesTable->item(row, 1);
            const auto* hlItem = m_tsLanguagesTable->item(row, 2);
            const auto* extItem = m_tsLanguagesTable->item(row, 3);
            if (!idItem || !enItem || !hlItem || !extItem) continue;
            const QString id = core::TreeSitterConfig::normalizeLanguageId(idItem->text());
            if (id.isEmpty()) continue;
            core::TreeSitterLanguageConfig lc = m_baseTreeSitterConfig.effectiveLanguageConfig(id);
            lc.id = id;
            lc.enabled = (enItem->checkState() == Qt::Checked);
            lc.highlight = (hlItem->checkState() == Qt::Checked);
            const QStringList rawExts = extItem->text().split(
                QRegularExpression(QStringLiteral(R"([,\s]+)")), Qt::SkipEmptyParts);
            lc.extensions = core::TreeSitterConfig::normalizeExtensions(rawExts);
            if (!core::TreeSitterConfig::matchesBuiltInDefault(lc)) {
                overrides.insert(id, std::move(lc));
            }
        }
        cfg.languageOverrides = std::move(overrides);
    }
    return cfg;
}

/**
 * @brief Restores editing preferences from user settings storage.
 */
void EditingSettingsPage::loadFromSettings() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    auto& cfg = gridlock::core::ConfigManager::instance();
    m_tabWidthBox->setValue(s.value("editing/tab_width", 4).toInt());
    m_indentModeCombo->setCurrentIndex(
        s.value("editing/insert_spaces", true).toBool() ? 0 : 1);
    m_whitespaceCombo->setCurrentIndex(cfg.showWhitespaceEnabled() ? 1 : 0);
    m_wordWrapCheck->setChecked(s.value("editing/word_wrap", false).toBool());
    m_showEdgeColumnCheck->setChecked(cfg.showEdgeColumn());
    m_edgeColumnBox->setValue(cfg.edgeColumn());
    m_edgeColumnLineColor = cfg.edgeColumnLineColor();
    refreshEdgeColumnLineSwatch();
    m_rainbowBracketsCheck->setChecked(cfg.rainbowBracketsEnabled());
    m_dataDocHighlightingCheck->setChecked(cfg.dataDocHighlightingEnabled());
    m_inlineVarValuesCheck->setChecked(cfg.inlineVariableValuesEnabled());
    if (m_inlayHintsCheck) m_inlayHintsCheck->setChecked(cfg.inlayHintsEnabled());
    if (m_hideInlayInZenCheck) m_hideInlayInZenCheck->setChecked(cfg.hideInlayHintsInZenMode());
    if (m_inlayBlockEndCheck) m_inlayBlockEndCheck->setChecked(cfg.inlayHintBlockEnd());
    if (m_inlayDefaultArgsCheck) m_inlayDefaultArgsCheck->setChecked(cfg.inlayHintDefaultArguments());
    if (m_inlayTypeNameLimitBox) m_inlayTypeNameLimitBox->setValue(cfg.inlayHintTypeNameLimit());
    if (m_semanticHighlightingCheck) m_semanticHighlightingCheck->setChecked(cfg.semanticHighlightingEnabled());
    if (m_lspCompletionMinCharsBox) m_lspCompletionMinCharsBox->setValue(cfg.lspCompletionMinChars());
    if (m_completionPreviewModeCombo) {
        const QString previewKey =
            (cfg.completionPreviewMode() == core::ConfigManager::CompletionPreviewMode::HoverOnly)
                ? QStringLiteral("hover_only")
                : QStringLiteral("always");
        const int idx = m_completionPreviewModeCombo->findData(previewKey);
        m_completionPreviewModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    m_stickyScrollCheck->setChecked(s.value(QStringLiteral("editor.sticky_scroll"), true).toBool());
    const bool minimapOn = cfg.minimapEnabled();
    if (m_minimapEnabledCheck) m_minimapEnabledCheck->setChecked(minimapOn);
    if (m_minimapScrollbarModeCombo) {
        const QString modeStr = core::ConfigManager::minimapScrollbarModeToString(cfg.minimapScrollbarMode());
        const int idx = m_minimapScrollbarModeCombo->findData(modeStr);
        m_minimapScrollbarModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        m_minimapScrollbarModeCombo->setEnabled(minimapOn);
    }
    if (m_minimapScrollbarDisabledNote) {
        m_minimapScrollbarDisabledNote->setVisible(!minimapOn);
    }
    const bool vimOn = cfg.vimModeEnabled();
    const bool emacsOn = !vimOn && cfg.emacsModeEnabled();
    const QString modeKey = vimOn ? QStringLiteral("vim")
                                  : (emacsOn ? QStringLiteral("emacs") : QStringLiteral("standard"));
    if (m_editingModeCombo) {
        m_editingModeCombo->blockSignals(true);
        const int idx = m_editingModeCombo->findData(modeKey);
        m_editingModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        m_editingModeCombo->blockSignals(false);
    }
    if (m_vimModeCheck) {
        m_vimModeCheck->blockSignals(true);
        m_vimModeCheck->setChecked(vimOn);
        m_vimModeCheck->blockSignals(false);
    }
    if (m_relativeLineNumbersCheck) {
        m_relativeLineNumbersCheck->setChecked(cfg.relativeLineNumbersEnabled());
    }
    if (m_formatOnSaveCheck) m_formatOnSaveCheck->setChecked(cfg.formatOnSaveEnabled());
    if (m_gutterMinWidthBox && m_gutterMaxWidthBox) {
        const int minW = cfg.gutterMinWidthPx();
        const int maxW = cfg.gutterMaxWidthPx();
        m_gutterMinWidthBox->blockSignals(true);
        m_gutterMaxWidthBox->blockSignals(true);
        m_gutterMinWidthBox->setValue(minW);
        m_gutterMaxWidthBox->setValue(maxW);
        m_gutterMinWidthBox->blockSignals(false);
        m_gutterMaxWidthBox->blockSignals(false);
    }
    m_baseTreeSitterConfig = cfg.treeSitterConfig();
    if (m_tsEnabledCheck) m_tsEnabledCheck->setChecked(m_baseTreeSitterConfig.enabled);
    if (m_tsHighlightCheck) m_tsHighlightCheck->setChecked(m_baseTreeSitterConfig.highlight);
    if (m_tsInjectionsCheck) m_tsInjectionsCheck->setChecked(m_baseTreeSitterConfig.injections);
    if (m_tsFoldsCheck) m_tsFoldsCheck->setChecked(m_baseTreeSitterConfig.folds);
    if (m_tsIndentsCheck) m_tsIndentsCheck->setChecked(m_baseTreeSitterConfig.indents);
    if (m_tsPreferLspSemanticCheck) {
        m_tsPreferLspSemanticCheck->setChecked(m_baseTreeSitterConfig.preferLspSemantic);
    }
    if (m_tsMaxFileSizeKbBox) m_tsMaxFileSizeKbBox->setValue(m_baseTreeSitterConfig.maxFileSizeKb);
    if (m_tsOnMissingGrammarCombo) {
        const int idx = m_tsOnMissingGrammarCombo->findData(m_baseTreeSitterConfig.onMissingGrammar);
        m_tsOnMissingGrammarCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_tsLanguagesTable) {
        QStringList langIds;
        for (const auto& def : core::TreeSitterConfig::builtInLanguages()) {
            langIds.append(def.id);
        }
        for (auto it = m_baseTreeSitterConfig.languageOverrides.constBegin();
             it != m_baseTreeSitterConfig.languageOverrides.constEnd(); ++it) {
            if (!langIds.contains(it.key())) langIds.append(it.key());
        }
        m_tsLanguagesTable->setRowCount(langIds.size());
        for (int row = 0; row < langIds.size(); ++row) {
            const auto lc = m_baseTreeSitterConfig.effectiveLanguageConfig(langIds.at(row));
            auto* idItem = new QTableWidgetItem(lc.id);
            idItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            auto* enItem = new QTableWidgetItem();
            enItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            enItem->setCheckState(lc.enabled ? Qt::Checked : Qt::Unchecked);
            auto* hlItem = new QTableWidgetItem();
            hlItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            hlItem->setCheckState(lc.highlight ? Qt::Checked : Qt::Unchecked);
            auto* extItem = new QTableWidgetItem(lc.extensions.join(QStringLiteral(", ")));
            extItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
            m_tsLanguagesTable->setItem(row, 0, idItem);
            m_tsLanguagesTable->setItem(row, 1, enItem);
            m_tsLanguagesTable->setItem(row, 2, hlItem);
            m_tsLanguagesTable->setItem(row, 3, extItem);
        }
    }
}

// ============================================================================
// BehaviorSettingsPage Implementation
// ============================================================================

/**
 * @brief Constructs session-level user interaction preference page.
 * @param parent Optional parent widget.
 */
BehaviorSettingsPage::BehaviorSettingsPage(QWidget* parent)
    : QWidget(parent) {
    auto* form = createStandardPageForm(this, tr("<b>Behavior</b>"));

    // Policy for opening another workspace while a workspace is already open.
    m_openProjectModeCombo = new QComboBox(this);
    m_openProjectModeCombo->setObjectName(QStringLiteral("openProjectWindowModeCombo"));
    m_openProjectModeCombo->setAccessibleName(tr("Open project in"));
    m_openProjectModeCombo->addItem(tr("Ask every time"), QStringLiteral("ask"));
    m_openProjectModeCombo->addItem(tr("This Window"), QStringLiteral("this_window"));
    m_openProjectModeCombo->addItem(tr("New Window"), QStringLiteral("new_window"));
    m_openProjectModeCombo->setToolTip(
        tr("Choose whether opening another project or workspace asks, replaces the current window, or launches a new window."));
    form->addRow(tr("Open project in:"), m_openProjectModeCombo);

    // Breakpoint persistence policy on workspace load.
    m_restoreBreakpointsCheck = new QComboBox(this);
    m_restoreBreakpointsCheck->addItems({tr("Always"), tr("Ask"), tr("Never")});
    m_restoreBreakpointsCheck->setToolTip(
        tr("Whether to reload saved breakpoints when a source file is opened."));
    form->addRow(tr("Restore Breakpoints:"), m_restoreBreakpointsCheck);

    // Confirmation prompt on session exit.
    m_confirmQuitCheck = new QComboBox(this);
    m_confirmQuitCheck->addItems({tr("Yes"), tr("No")});
    m_confirmQuitCheck->setToolTip(
        tr("Ask for confirmation before terminating an active debug session."));
    form->addRow(tr("Confirm Quit:"), m_confirmQuitCheck);

    // Auto-focus behavior when an MPI rank hits a breakpoint or exception.
    m_focusOnStopCheck = new QComboBox(this);
    m_focusOnStopCheck->addItems({tr("Yes"), tr("No")});
    m_focusOnStopCheck->setToolTip(
        tr("Automatically raise the GridLock window when a rank hits a breakpoint."));
    form->addRow(tr("Focus on Stop:"), m_focusOnStopCheck);

    m_autoFocusStoppedRankCheck = new QCheckBox(
        tr("Auto-focus next stopped rank when current rank is running or finalizing"), this);
    m_autoFocusStoppedRankCheck->setObjectName(QStringLiteral("autoFocusStoppedRankCheck"));
    m_autoFocusStoppedRankCheck->setToolTip(
        tr("Automatically switch Variables, Registers, Watch, Call Stack, Source, Disassembly, and Server Rack focus to the next stopped rank whenever the active rank is running, finalizing, or exited."));
    form->addRow(QString(), m_autoFocusStoppedRankCheck);
    addFormNote(this, form,
                tr("Automatically follows the next stopped rank whenever the active rank is running, finalizing, or exited."));

    // Status bar live Stack/Heap and system RAM/CPU telemetry presentation format selector.
    auto* telemetryFormatCombo = new QComboBox(this);
    telemetryFormatCombo->setObjectName(QStringLiteral("telemetryFormatCombo"));
    telemetryFormatCombo->addItem(tr("GB / Total GB + CPU %"), QStringLiteral("gb"));
    telemetryFormatCombo->addItem(tr("Percentage (%) Only"), QStringLiteral("percent"));
    telemetryFormatCombo->addItem(tr("Both (GB / Total GB + %)"), QStringLiteral("both"));
    telemetryFormatCombo->setToolTip(
        tr("Choose how system RAM and CPU utilization are formatted alongside per-rank Stack and Heap in the bottom status bar."));
    form->addRow(tr("Status Bar Resource Format:"), telemetryFormatCombo);

    // Status bar workspace VCS branch indicator toggle and optional CLI executable path.
    m_vcsShowBadgeCheck = new QCheckBox(
        tr("Show Workspace VCS Branch in Status Bar (Git, jj, hg, p4, svn, sl, fossil, pijul, cm, darcs)"), this);
    m_vcsShowBadgeCheck->setObjectName(QStringLiteral("vcsShowStatusBadgeCheck"));
    m_vcsShowBadgeCheck->setToolTip(
        tr("Display the active workspace VCS branch/bookmark in the bottom status bar; uncheck to disable."));
    form->addRow(QString(), m_vcsShowBadgeCheck);

    auto* vcsPathRow = new QWidget(this);
    auto* vcsPathLayout = new QHBoxLayout(vcsPathRow);
    vcsPathLayout->setContentsMargins(0, 0, 0, 0);
    vcsPathLayout->setSpacing(6);
    m_vcsExecutableEdit = new QLineEdit(vcsPathRow);
    m_vcsExecutableEdit->setObjectName(QStringLiteral("vcsExecutablePathEdit"));
    m_vcsExecutableEdit->setPlaceholderText(
        tr("Auto-detect on PATH (git, jj, hg, p4, svn, sl, fossil, pijul, cm, darcs)"));
    m_vcsExecutableEdit->setToolTip(
        tr("Optional explicit path to a VCS CLI binary (leave blank to auto-detect on PATH)."));
    auto* vcsBrowseBtn = new QPushButton(tr("Browse..."), vcsPathRow);
    vcsBrowseBtn->setObjectName(QStringLiteral("vcsExecutableBrowseBtn"));
    connect(vcsBrowseBtn, &QPushButton::clicked, this, [this]() {
        const QString picked = FileDialogHelper::getOpenFileName(
            this, tr("Select VCS Executable"), m_vcsExecutableEdit ? m_vcsExecutableEdit->text() : QString());
        if (!picked.isEmpty() && m_vcsExecutableEdit) m_vcsExecutableEdit->setText(picked);
    });
    vcsPathLayout->addWidget(m_vcsExecutableEdit, 1);
    vcsPathLayout->addWidget(vcsBrowseBtn);
    form->addRow(tr("VCS CLI Path (Optional):"), vcsPathRow);

    auto* logRow = new QWidget(this);
    auto* logLayout = new QHBoxLayout(logRow);
    logLayout->setContentsMargins(0, 0, 0, 0);
    logLayout->setSpacing(6);
    m_terminalLogLevelCombo = new QComboBox(logRow);
    m_terminalLogLevelCombo->setObjectName(QStringLiteral("terminalLogLevelCombo"));
    m_terminalLogLevelCombo->addItem(tr("Off (Silent)"), QStringLiteral("off"));
    m_terminalLogLevelCombo->addItem(tr("Warnings & Errors (Default)"), QStringLiteral("warn"));
    m_terminalLogLevelCombo->addItem(tr("Info (Operations)"), QStringLiteral("info"));
    m_terminalLogLevelCombo->addItem(tr("Trace (Verbose Input & IPC)"), QStringLiteral("trace"));
    m_terminalLogLevelCombo->setToolTip(
        tr("Controls diagnostic terminal output verbosity emitted to stderr by Kitpp loggers."));
    m_terminalLogResetBtn = new QPushButton(tr("Reset Default"), logRow);
    m_terminalLogResetBtn->setObjectName(QStringLiteral("terminalLogLevelResetBtn"));
    m_terminalLogResetBtn->setToolTip(tr("Reset terminal logging back to Warnings & Errors (Default)."));
    connect(m_terminalLogResetBtn, &QPushButton::clicked, this, [this]() {
        if (!m_terminalLogLevelCombo) return;
        const int defIdx = m_terminalLogLevelCombo->findData(QStringLiteral("warn"));
        if (defIdx >= 0) m_terminalLogLevelCombo->setCurrentIndex(defIdx);
    });
    logLayout->addWidget(m_terminalLogLevelCombo, 1);
    logLayout->addWidget(m_terminalLogResetBtn);
    form->addRow(tr("Terminal Logging:"), logRow);

    addFormNote(this, form,
                tr("MPI executor and rank settings are "
                   "in the <b>Debugger</b> category."));

    loadFromSettings();
}

core::ConfigManager::OpenProjectWindowMode BehaviorSettingsPage::openProjectWindowMode() const {
    if (!m_openProjectModeCombo) return core::ConfigManager::OpenProjectWindowMode::Ask;
    return core::ConfigManager::openProjectWindowModeFromString(
        m_openProjectModeCombo->currentData().toString());
}

QString BehaviorSettingsPage::restoreBreakpoints() const {
    return m_restoreBreakpointsCheck->currentText();
}
bool BehaviorSettingsPage::confirmQuit() const {
    return m_confirmQuitCheck->currentIndex() == 0;
}
bool BehaviorSettingsPage::focusOnStop() const {
    return m_focusOnStopCheck->currentIndex() == 0;
}
bool BehaviorSettingsPage::autoFocusStoppedRank() const {
    return !m_autoFocusStoppedRankCheck || m_autoFocusStoppedRankCheck->isChecked();
}
bool BehaviorSettingsPage::showVcsStatusBadge() const {
    return !m_vcsShowBadgeCheck || m_vcsShowBadgeCheck->isChecked();
}
QString BehaviorSettingsPage::vcsExecutablePath() const {
    return m_vcsExecutableEdit ? m_vcsExecutableEdit->text().trimmed() : QString();
}
QString BehaviorSettingsPage::terminalLogLevel() const {
    return m_terminalLogLevelCombo ? m_terminalLogLevelCombo->currentData().toString() : QStringLiteral("warn");
}

/**
 * @brief Syncs behavior settings from persistent application state.
 */
void BehaviorSettingsPage::loadFromSettings() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    if (m_openProjectModeCombo) {
        const QString modeKey = core::ConfigManager::openProjectWindowModeToString(
            core::ConfigManager::instance().openProjectWindowMode());
        const int idx = m_openProjectModeCombo->findData(modeKey);
        m_openProjectModeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    const int rbIdx = m_restoreBreakpointsCheck->findText(
        s.value("behavior/restore_breakpoints", "Always").toString());
    if (rbIdx >= 0) m_restoreBreakpointsCheck->setCurrentIndex(rbIdx);
    m_confirmQuitCheck->setCurrentIndex(
        gridlock::core::ConfigManager::instance().confirmQuitEnabled() ? 0 : 1);
    m_focusOnStopCheck->setCurrentIndex(
        s.value("behavior/focus_on_stop", true).toBool() ? 0 : 1);
    if (m_autoFocusStoppedRankCheck) {
        m_autoFocusStoppedRankCheck->setChecked(gridlock::core::ConfigManager::instance().autoFocusStoppedRank());
    }
    if (auto* telemetryCombo = findChild<QComboBox*>(QStringLiteral("telemetryFormatCombo"))) {
        const QString fmt = gridlock::core::ConfigManager::instance().telemetryDisplayFormat();
        const int fmtIdx = telemetryCombo->findData(fmt);
        telemetryCombo->setCurrentIndex(fmtIdx >= 0 ? fmtIdx : 0);
    }
    if (m_vcsShowBadgeCheck) {
        m_vcsShowBadgeCheck->setChecked(gridlock::core::ConfigManager::instance().showVcsStatusBadge());
    }
    if (m_vcsExecutableEdit) {
        m_vcsExecutableEdit->setText(gridlock::core::ConfigManager::instance().vcsExecutablePath());
    }
    if (m_terminalLogLevelCombo) {
        const QString lvl = gridlock::core::ConfigManager::instance().terminalLogLevel();
        const int lvlIdx = m_terminalLogLevelCombo->findData(lvl);
        m_terminalLogLevelCombo->setCurrentIndex(lvlIdx >= 0 ? lvlIdx : 1);
    }
}

}  // namespace gridlock::ui
