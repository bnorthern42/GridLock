/**
 * @file PreferencesDialog.cpp
 * @brief Implementation of the central PreferencesDialog shell, sidebar, page stack, and persistence flush.
 */

#include "PreferencesDialog.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/DocsetManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidgetItem>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QShowEvent>
#include <QSplitter>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace gridlock::ui {

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("PreferencesDialog"));
    setWindowTitle(tr("Preferences - GridLock"));
    int minW = 1080, minH = 640, targetW = 1200, targetH = 720;
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
        if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            if (avail.width() > 0 && avail.height() > 0) {
                const int maxW = (std::max)(760, avail.width() - 40);
                const int maxH = (std::max)(560, avail.height() - 40);
                minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
                targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
            }
        }
    }
    setMinimumSize(minW, minH); resize(targetW, targetH);
    setAttribute(Qt::WA_StyledBackground, true); setAutoFillBackground(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0); rootLayout->setSpacing(0);
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setHandleWidth(1); splitter->setChildrenCollapsible(false);

    setupSidebar();
    setupPages();
    m_sidebar = new QListWidget(this);
    m_sidebar->setObjectName(QStringLiteral("preferencesCategoryList"));
    m_sidebar->setMinimumWidth(195); m_sidebar->setIconSize(QSize(16, 16));
    m_sidebar->resize(200, 480); m_sidebar->hide();
    std::function<void(QTreeWidgetItem*)> populateMirror = [&](QTreeWidgetItem* node) {
        if (!node) return;
        auto* li = new QListWidgetItem(node->text(0), m_sidebar);
        li->setData(Qt::UserRole, node->data(0, Qt::UserRole + 1));
        li->setData(Qt::UserRole + 1, node->data(0, Qt::UserRole));
        li->setSizeHint(QSize(185, 36));
        for (int c = 0; c < node->childCount(); ++c) populateMirror(node->child(c));
    };
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) populateMirror(m_categoryTree->topLevelItem(i));
    m_sidebar->setCurrentRow(0);
    connect(m_sidebar, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_sidebar || row < 0 || row >= m_sidebar->count() || !m_categoryTree) return;
        const int targetPage = m_sidebar->item(row)->data(Qt::UserRole + 1).toInt();
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> findByPage = [&](QTreeWidgetItem* n) -> QTreeWidgetItem* {
            if (!n) return nullptr;
            if (n->data(0, Qt::UserRole).toInt() == targetPage) return n;
            for (int c = 0; c < n->childCount(); ++c) if (auto* hit = findByPage(n->child(c))) return hit;
            return nullptr;
        };
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i)
            if (auto* hit = findByPage(m_categoryTree->topLevelItem(i))) { m_categoryTree->setCurrentItem(hit); break; }
    });

    splitter->addWidget(m_categoryTree); splitter->addWidget(m_stack);
    splitter->setStretchFactor(0, 0); splitter->setStretchFactor(1, 1);
    const int initialSideW = m_categoryTree ? m_categoryTree->minimumWidth() + 12 : 200;
    splitter->setSizes({initialSideW, (std::max)(720, targetW - initialSideW)});
    rootLayout->addWidget(splitter, 1);

    auto* line = new QLabel(this); line->setFixedHeight(1); line->setObjectName(QStringLiteral("separator"));
    rootLayout->addWidget(line);
    setupButtonBox();
    rootLayout->addWidget(m_buttonBox);

    const int ctrlMinH = (std::max)(26, fontMetrics().height() + 8);
    for (QPushButton* btn : findChildren<QPushButton*>()) {
        if (m_buttonBox && m_buttonBox->buttons().contains(btn)) continue;
        btn->setMinimumHeight(ctrlMinH);
        if (btn->text().contains(QStringLiteral("Browse"), Qt::CaseInsensitive)) btn->setMinimumWidth(96);
    }
    for (QLineEdit* edit : findChildren<QLineEdit*>()) edit->setMinimumHeight(ctrlMinH);
    for (QSpinBox* spin : findChildren<QSpinBox*>()) spin->setMinimumHeight(ctrlMinH);
    for (QComboBox* combo : findChildren<QComboBox*>()) {
        combo->setMinimumHeight(ctrlMinH);
        if (combo->count() > 24) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(20);
        }
        const QSignalBlocker modelBlocker(combo->model());
        for (int i = 0; i < combo->count(); ++i) {
            if (combo->itemData(i, Qt::ToolTipRole).toString().isEmpty()) {
                const QString val = combo->itemData(i).toString();
                combo->setItemData(i, val.isEmpty() ? combo->itemText(i) : QStringLiteral("%1 (%2)").arg(combo->itemText(i), val), Qt::ToolTipRole);
            }
        }
        if (combo->toolTip().isEmpty() && combo->currentIndex() >= 0)
            combo->setToolTip(combo->itemData(combo->currentIndex(), Qt::ToolTipRole).toString());
        connect(combo, &QComboBox::currentIndexChanged, this, [combo](int idx) {
            if (idx >= 0) combo->setToolTip(combo->itemData(idx, Qt::ToolTipRole).toString());
        });
    }
    applyDialogThemeChrome(); syncCategoryTreeChrome();
    connect(&gridlock::core::managers::ThemeManager::instance(), &gridlock::core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) { applyDialogThemeChrome(); syncCategoryTreeChrome(); });
}

void PreferencesDialog::setupSidebar() {
    m_categoryTree = new QTreeWidget(this);
    m_categoryTree->setObjectName(QStringLiteral("preferencesCategoryTree"));
    m_categoryTree->setHeaderHidden(true); m_categoryTree->setRootIsDecorated(true);
    m_categoryTree->setIndentation(14);
    m_categoryTree->setIconSize(QSize(16, 16)); m_categoryTree->setFrameShape(QFrame::NoFrame);
    m_categoryTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_categoryTree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_categoryTree->setProperty("role", "sidebar");
    m_categoryTree->setAttribute(Qt::WA_StyledBackground, true); m_categoryTree->setAutoFillBackground(true);
    if (m_categoryTree->viewport()) m_categoryTree->viewport()->setAutoFillBackground(true);
    const QFont sideFont = gridlock::core::ThemeManager::uiFont();
    m_categoryTree->setFont(sideFont);
    const QFontMetrics sideFm(sideFont);
    const int topRowH = (std::max)(30, sideFm.height() + 14);
    const int childRowH = (std::max)(26, sideFm.height() + 10);

    auto makeNode = [topRowH](const QString& label, int pageIndex, const QString& iconGlyph) {
        auto* item = new QTreeWidgetItem(); item->setText(0, label);
        item->setData(0, Qt::UserRole, pageIndex); item->setData(0, Qt::UserRole + 1, iconGlyph);
        item->setSizeHint(0, QSize(0, topRowH)); return item;
    };
    auto* appearanceItem = makeNode(tr("Appearance"), 0, QStringLiteral("\uf1fc"));
    auto* toolbarChild = makeNode(tr("Toolbar"), 9, QStringLiteral("\uf0ad"));
    toolbarChild->setSizeHint(0, QSize(0, childRowH)); appearanceItem->addChild(toolbarChild);
    m_categoryTree->addTopLevelItem(appearanceItem);

    struct TopEntry { QString label; int pageIdx; QString iconGlyph; };
    for (const auto& e : {TopEntry{tr("Docks & Panels"), 11, QStringLiteral("\uf009")},
                          TopEntry{tr("Editing"), 1, QStringLiteral("\uf044")}, TopEntry{tr("Behavior"), 2, QStringLiteral("\uf085")},
                          TopEntry{tr("Keybindings"), 3, QStringLiteral("\uf11c")}, TopEntry{tr("Debugger"), 4, QStringLiteral("\uf188")},
                          TopEntry{tr("HPC / Cluster"), 5, QStringLiteral("\uf233")}, TopEntry{tr("HPC Integration"), 6, QStringLiteral("\uf1c0")},
                          TopEntry{tr("Terminal"), 7, QStringLiteral("\uf120")}, TopEntry{tr("Docsets"), 8, QStringLiteral("\uf02d")},
                          TopEntry{tr("Plugins"), 10, QStringLiteral("\uf1e6")}}) {
        m_categoryTree->addTopLevelItem(makeNode(e.label, e.pageIdx, e.iconGlyph));
    }
    int widestLabel = sideFm.horizontalAdvance(tr("HPC Integration"));
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
        if (auto* it = m_categoryTree->topLevelItem(i)) {
            widestLabel = (std::max)(widestLabel, sideFm.horizontalAdvance(it->text(0)));
        }
    }
    const int minSideW = (std::max)(185, widestLabel + 64);
    m_categoryTree->setMinimumWidth(minSideW);
    m_categoryTree->setMaximumWidth((std::max)(minSideW + 100, 340));
    m_categoryTree->expandAll(); m_categoryTree->setCurrentItem(appearanceItem);
    connect(m_categoryTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        if (current && m_stack) {
            const int pageIdx = current->data(0, Qt::UserRole).toInt();
            if (pageIdx >= 0 && pageIdx < m_stack->count()) m_stack->setCurrentIndex(pageIdx);
        }
        syncCategoryTreeChrome();
    });
}

void PreferencesDialog::setupPages() {
    m_stack = new QStackedWidget(this);
    m_stack->setAttribute(Qt::WA_StyledBackground, true); m_stack->setAutoFillBackground(true);

    m_appearancePage = new AppearanceSettingsPage(m_stack);
    if (auto* appForm = qobject_cast<QFormLayout*>(m_appearancePage->layout())) {
        m_searchPopupSizeCombo = new QComboBox(m_appearancePage);
        m_searchPopupSizeCombo->setObjectName(QStringLiteral("searchPopupSizeCombo"));
        for (const auto& p : {std::pair{tr("Small (760 × 440)"), QStringLiteral("small")},
                              std::pair{tr("Medium (860 × 500)"), QStringLiteral("medium")},
                              std::pair{tr("Large (960 × 560)"), QStringLiteral("large")},
                              std::pair{tr("X-Large (1120 × 650)"), QStringLiteral("xlarge")}})
            m_searchPopupSizeCombo->addItem(p.first, p.second);
        const int szIdx = m_searchPopupSizeCombo->findData(gridlock::core::ConfigManager::instance().searchPopupSize());
        m_searchPopupSizeCombo->setCurrentIndex(szIdx >= 0 ? szIdx : 2);
        m_searchPopupSizeCombo->setToolTip(tr("Overlay footprint for Search Everywhere / Command Palette (Double Shift / Ctrl+P)."));
        appForm->addRow(tr("Search Everywhere Popup Size:"), m_searchPopupSizeCombo);

        m_menuBarWindowControlsCheck = new QCheckBox(tr("Show Window Controls in Menu Bar"), m_appearancePage);
        m_menuBarWindowControlsCheck->setObjectName(QStringLiteral("menuBarWindowControlsCheck"));
        m_menuBarWindowControlsCheck->setChecked(gridlock::core::ConfigManager::instance().showMenuBarWindowControls());
        m_menuBarWindowControlsCheck->setToolTip(tr("Show Minimize, Maximize, and Close corner buttons and drag-to-move support on the menu bar."));
        appForm->addRow(tr("Window Chrome:"), m_menuBarWindowControlsCheck);
    }

    MainWindow* hostMainWin = qobject_cast<MainWindow*>(parentWidget());
    gridlock::core::plugins::PluginManager* hostPlugMgr = hostMainWin ? hostMainWin->pluginManager() : nullptr;

    m_editingPage = new EditingSettingsPage(m_stack); m_behaviorPage = new BehaviorSettingsPage(m_stack);
    m_keybindingsPage = new KeybindingsSettingsPage(m_stack); m_debuggerPage = new DebuggerSettingsPage(m_stack);
    m_hpcPage = new HpcSettingsPage(m_stack); m_hpcIntegrationPage = new HpcIntegrationSettingsPage(m_stack);
    connect(m_hpcPage, &HpcSettingsPage::openHpcIntegrationRequested, this, [this]() {
        if (!m_categoryTree) return;
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            if (auto* item = m_categoryTree->topLevelItem(i); item && item->data(0, Qt::UserRole).toInt() == 6) {
                m_categoryTree->setCurrentItem(item);
                break;
            }
        }
    });
    m_terminalPage = new TerminalSettingsPage(m_stack); m_docsetPage = new DocsetSettingsPage(m_stack);
    m_toolbarPage = new ToolbarSettingsPage(m_stack); m_pluginPage = new PluginSettingsPage(hostPlugMgr, m_stack);
    m_docksPanelsPage = new DocksPanelsSettingsPage(hostMainWin, m_stack);

    for (QWidget* page : {static_cast<QWidget*>(m_appearancePage), static_cast<QWidget*>(m_editingPage),
                          static_cast<QWidget*>(m_behaviorPage), static_cast<QWidget*>(m_keybindingsPage),
                          static_cast<QWidget*>(m_debuggerPage), static_cast<QWidget*>(m_hpcPage),
                          static_cast<QWidget*>(m_hpcIntegrationPage), static_cast<QWidget*>(m_terminalPage),
                          static_cast<QWidget*>(m_docsetPage), static_cast<QWidget*>(m_toolbarPage),
                          static_cast<QWidget*>(m_pluginPage), static_cast<QWidget*>(m_docksPanelsPage)}) {
        page->setAttribute(Qt::WA_StyledBackground, true); page->setAutoFillBackground(true);
        auto* scroll = new QScrollArea(m_stack);
        scroll->setObjectName(QStringLiteral("preferencesPageScrollArea"));
        scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setAttribute(Qt::WA_StyledBackground, true); scroll->setAutoFillBackground(true);
        scroll->setWidget(page); m_stack->addWidget(scroll);
    }
    connect(m_stack, &QStackedWidget::currentChanged, this, [this](int idx) {
        if (m_docksPanelsPage && idx == 11) {
            m_docksPanelsPage->syncFromMainWindow();
        }
    });
    m_stack->setCurrentIndex(0);
}

void PreferencesDialog::setupButtonBox() {
    class IconStripFilter final : public QObject {
    public:
        explicit IconStripFilter(QDialogButtonBox* box) : QObject(box), m_box(box) {}
        bool eventFilter(QObject* w, QEvent* ev) override {
            if (m_box && (ev->type() == QEvent::StyleChange || ev->type() == QEvent::Polish || ev->type() == QEvent::Show)) {
                for (QAbstractButton* b : m_box->buttons())
                    if (b && !b->icon().isNull()) { b->setIcon(QIcon()); b->setIconSize(QSize(0, 0)); }
            }
            return QObject::eventFilter(w, ev);
        }
    private:
        QDialogButtonBox* m_box = nullptr;
    };

    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, Qt::Horizontal, this);
    m_buttonBox->setObjectName(QStringLiteral("preferencesFooter"));
    m_buttonBox->setAttribute(Qt::WA_StyledBackground, true);
    m_buttonBox->setContentsMargins(12, 10, 12, 10);
    for (QAbstractButton* btn : m_buttonBox->buttons()) if (btn) { btn->setIcon(QIcon()); btn->setIconSize(QSize(0, 0)); }
    m_buttonBox->installEventFilter(new IconStripFilter(m_buttonBox));
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &PreferencesDialog::acceptAndApply);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_buttonBox->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PreferencesDialog::apply);
}

void PreferencesDialog::apply() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    s.setValue("appearance/theme", m_appearancePage->selectedTheme()); s.setValue("appearance/dark_mode", m_appearancePage->isDarkMode());
    s.setValue("appearance/file_tree_style", m_appearancePage->fileTreeStyle()); s.setValue("appearance/colorize_icons", m_appearancePage->colorizeIcons());
    s.setValue("appearance/ui_font_family", m_appearancePage->uiFontFamily()); s.setValue("appearance/ui_font_size", m_appearancePage->uiFontSize());
    s.setValue("appearance/code_font_family", m_appearancePage->codeFontFamily()); s.setValue("appearance/code_font_size", m_appearancePage->codeFontSize());
    s.sync();
    auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_appearancePage && !m_appearancePage->selectedTheme().trimmed().isEmpty()) {
        cfg.setThemeName(m_appearancePage->selectedTheme());
    }
    cfg.setMemoryMapColorScheme(m_appearancePage->memoryMapColorScheme());
    cfg.setReducedMotion(m_appearancePage->reducedMotion());
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    const bool themeOrFontsDirty =
        !m_appearancePage || m_appearancePage->hasAppearanceOrFontChanges() ||
        tm.activeThemeId() != m_appearancePage->selectedTheme() ||
        (qApp && qRound(qApp->font().pointSizeF() > 0.0 ? qApp->font().pointSizeF() : 10.0) != m_appearancePage->uiFontSize());
    if (themeOrFontsDirty) {
        tm.applyThemeAndFonts();
    } else {
        tm.invalidateTypographyCache();
    }
    if (m_appearancePage) m_appearancePage->snapshotCurrentTheme();

    s.setValue("editing/tab_width", m_editingPage->tabWidth()); s.setValue("editing/insert_spaces", m_editingPage->insertSpaces());
    s.setValue("editing/show_whitespace", m_editingPage->showWhitespace()); s.setValue("editing/word_wrap", m_editingPage->wordWrap());
    s.setValue("editing/show_edge_column", m_editingPage->showEdgeColumn()); s.setValue("editing/edge_column", m_editingPage->edgeColumn());
    s.setValue("editing/rainbow_brackets", m_editingPage->rainbowBrackets()); s.setValue("editing/data_doc_highlighting", m_editingPage->dataDocHighlighting());
    s.setValue("editor/inline_variable_values", m_editingPage->inlineVariableValues());
    s.setValue(QStringLiteral("editor.sticky_scroll"), m_editingPage->stickyScroll());
    s.setValue("behavior/restore_breakpoints", m_behaviorPage->restoreBreakpoints());
    cfg.setConfirmQuitEnabled(m_behaviorPage->confirmQuit());
    s.setValue("behavior/focus_on_stop", m_behaviorPage->focusOnStop());
    cfg.setAutoFocusStoppedRank(m_behaviorPage->autoFocusStoppedRank());

    cfg.setRainbowBracketsEnabled(m_editingPage->rainbowBrackets());
    cfg.setDataDocHighlightingEnabled(m_editingPage->dataDocHighlighting());
    cfg.setInlineVariableValuesEnabled(m_editingPage->inlineVariableValues());
    cfg.setVimModeEnabled(m_editingPage->vimMode());
    cfg.setGutterWidthBoundsPx(m_editingPage->gutterMinWidthPx(), m_editingPage->gutterMaxWidthPx());
    if (m_searchPopupSizeCombo) cfg.setSearchPopupSize(m_searchPopupSizeCombo->currentData().toString());
    if (m_menuBarWindowControlsCheck) cfg.setShowMenuBarWindowControls(m_menuBarWindowControlsCheck->isChecked());
    if (auto* c = m_behaviorPage->findChild<QComboBox*>(QStringLiteral("telemetryFormatCombo"))) cfg.setTelemetryDisplayFormat(c->currentData().toString());
    cfg.setShowVcsStatusBadge(m_behaviorPage->showVcsStatusBadge());
    cfg.setVcsExecutablePath(m_behaviorPage->vcsExecutablePath());
    if (auto* c = m_debuggerPage->findChild<QComboBox*>(QStringLiteral("debuggerEngineCombo"))) cfg.setDebuggerEngine(c->currentData().toString());
    if (auto* c = m_debuggerPage->findChild<QComboBox*>(QStringLiteral("defaultDisassemblyModeCombo"))) cfg.setDefaultDisassemblyMode(c->currentData().toString());
    if (auto* c = m_debuggerPage->findChild<QCheckBox*>(QStringLiteral("showDecompilerWithSourceCheck"))) cfg.setShowDecompilerWithSource(c->isChecked());
    const QString prevClangd = cfg.globalClangdPath().trimmed();
    const QString nextClangd = m_debuggerPage->clangdPath().trimmed();
    cfg.setGlobalClangdPath(nextClangd);
    cfg.setGlobalDapAdapterPath(m_debuggerPage->dapAdapterPath());
    if (prevClangd != nextClangd) {
        gridlock::core::ClangdLspClient::instance().restart();
    }

    gridlock::core::DebuggerSettings ds = cfg.debuggerSettings();
    ds.gdbPath = m_debuggerPage->gdbPath();
    ds.mpiExecutable = m_debuggerPage->mpiExecutable();
    ds.mpiArgs = m_debuggerPage->mpiArgs();
    ds.defaultRanks = m_debuggerPage->defaultRanks();
    ds.trapFpe = m_debuggerPage->trapFpe();
    ds.loadUserGdbInit = m_debuggerPage->loadUserGdbInit();
    ds.mpiLauncherFamily = m_debuggerPage->mpiLauncherFamily();
    ds.sourceSubstitutions = m_debuggerPage->sourceSubstitutions();
    ds.mcpSseEnabled = m_debuggerPage->mcpSseEnabled();
    ds.mcpSsePort = m_debuggerPage->mcpSsePort();
    ds.mcpAllowWriteTools = m_debuggerPage->mcpAllowWriteTools();
    cfg.saveDebuggerSettings(ds);
    auto ps = cfg.loadProjectSettings();
    ps.customGdbPath = m_debuggerPage->gdbPath().toStdString();
    cfg.saveProjectSettings(ps);

    const int slurmRanks = m_hpcIntegrationPage ? (m_hpcIntegrationPage->slurmNodes() * m_hpcIntegrationPage->slurmTasks()) : 1;
    const int configuredRanks = (std::max)({1, ds.defaultRanks, ps.mpiRanks, slurmRanks});
    const bool portValid = m_hpcPage ? m_hpcPage->validatePortRange(configuredRanks) : true;
    const int savedBasePort = portValid ? m_hpcPage->baseGdbserverPort() : cfg.hpcSettings().baseGdbserverPort;
    cfg.saveHpcSettings({m_hpcPage->hostsFile(), m_hpcPage->envVars(), m_hpcPage->strictAffinity(),
                         m_hpcPage->enableSlurmMenu(), savedBasePort,
                         m_hpcPage->attachRetryTimeout()});
    cfg.saveSshSettings({m_hpcIntegrationPage->sshHost(), m_hpcIntegrationPage->sshUser(), m_hpcIntegrationPage->sshKeyPath()});
    cfg.saveSlurmSettings(m_hpcIntegrationPage->toSlurmSettings());

    if (m_docsetPage) m_docsetPage->applySettings();
    const QString prevShell = cfg.terminalSettings().shellPath.trimmed();
    const QString nextShell = m_terminalPage->shellPath().trimmed();
    cfg.saveTerminalSettings({nextShell, m_terminalPage->fontFamily(), m_terminalPage->fontSize()});
    if (m_terminalPage) m_terminalPage->setShellRestartNoticeVisible(prevShell != nextShell);
    if (m_keybindingsPage) m_keybindingsPage->applyPendingChanges();
    if (m_toolbarPage) m_toolbarPage->applySettings();
    if (m_docksPanelsPage) m_docksPanelsPage->applySettings();
    if (m_pluginPage) (void)m_pluginPage->applyChanges();

    s.sync();
    if (qApp) qApp->setProperty("gridlock_disasm_prefs_rev", qApp->property("gridlock_disasm_prefs_rev").toInt() + 1);
    emit preferencesChanged();
}

void PreferencesDialog::acceptAndApply() {
    apply();
    if (m_hpcPage && !m_hpcPage->portValidationText().isEmpty()) {
        if (m_categoryTree) {
            for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
                QTreeWidgetItem* item = m_categoryTree->topLevelItem(i);
                if (item && item->data(0, Qt::UserRole).toInt() == 5) {
                    m_categoryTree->setCurrentItem(item);
                    break;
                }
            }
        } else if (m_stack) {
            m_stack->setCurrentIndex(5);
        }
        return;
    }
    accept();
}

void PreferencesDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (m_docksPanelsPage) {
        m_docksPanelsPage->syncFromMainWindow();
    }
}

void PreferencesDialog::reject() {
    if (m_appearancePage) m_appearancePage->revertThemePreview();
    if (m_toolbarPage) m_toolbarPage->revertExecutionToolbarPreview();
    QDialog::reject();
}

void PreferencesDialog::syncCategoryTreeChrome() {
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor accentCol(pal.accentHex);
    const QString selFg = pal.accentTextHex;
    const QString hoverBg = pal.isDark ? pal.hoverHex : pal.canvasHex;
    const QString hoverFg = pal.isDark ? pal.contrastLightTextHex : pal.textHex;

    if (m_toolbarPage) m_toolbarPage->syncThemeChrome(pal);
    if (m_docksPanelsPage) m_docksPanelsPage->syncFromMainWindow();
    if (!m_categoryTree) return;

    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    m_categoryTree->setFont(uiF);
    const QFontMetrics sideFm(uiF);
    const int itemMinH = (std::max)(22, sideFm.height() + 8);
    const int topRowH = (std::max)(30, sideFm.height() + 14);
    const int childRowH = (std::max)(26, sideFm.height() + 10);
    int widestLabel = sideFm.horizontalAdvance(tr("HPC Integration"));
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
        if (auto* it = m_categoryTree->topLevelItem(i)) {
            widestLabel = (std::max)(widestLabel, sideFm.horizontalAdvance(it->text(0)));
            it->setSizeHint(0, QSize(0, topRowH));
            for (int c = 0; c < it->childCount(); ++c) {
                if (auto* ch = it->child(c)) ch->setSizeHint(0, QSize(0, childRowH));
            }
        }
    }
    const int minSideW = (std::max)(185, widestLabel + 64);
    m_categoryTree->setMinimumWidth(minSideW);
    m_categoryTree->setMaximumWidth((std::max)(minSideW + 100, 340));

    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
    const QString treeCss = QStringLiteral(
        "QTreeWidget, QTreeView, QTreeWidget#preferencesCategoryTree { background-color: %1; color: %4; selection-background-color: %3; selection-color: %7; "
        "padding: 0px; margin: 0px; border: 1px solid transparent; border-right: 1px solid %2; border-radius: 0px; font-size: %8pt; }"
        "QTreeWidget#preferencesCategoryTree:focus { border: 1.5px solid %3; }"
        "QTreeWidget::item, QTreeView::item { padding: 5px 8px; min-height: %9px; background-color: %1; color: %4; }"
        "QTreeWidget::item:hover, QTreeView::item:hover { background-color: %5; color: %6; }"
        "QTreeWidget::item:selected, QTreeWidget::item:selected:active, QTreeWidget::item:selected:!active, "
        "QTreeView::item:selected, QTreeView::item:selected:active, QTreeView::item:selected:!active { "
        "background-color: %3; selection-background-color: %3; color: %7; selection-color: %7; font-weight: 600; }")
        .arg(pal.headerHex, pal.borderHex, pal.accentHex, pal.textHex, hoverBg, hoverFg, selFg,
             uiPt, QString::number(itemMinH));
    if (m_categoryTree->styleSheet() != treeCss) {
        m_categoryTree->setStyleSheet(treeCss);
        m_categoryTree->ensurePolished();
    }

    QPalette sidePal = m_categoryTree->palette();
    for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        sidePal.setColor(cg, QPalette::Window, QColor(pal.headerHex)); sidePal.setColor(cg, QPalette::Base, QColor(pal.headerHex));
        sidePal.setColor(cg, QPalette::WindowText, QColor(pal.textHex)); sidePal.setColor(cg, QPalette::Text, QColor(pal.textHex));
        sidePal.setColor(cg, QPalette::Highlight, accentCol); sidePal.setColor(cg, QPalette::HighlightedText, QColor(selFg));
    }
    m_categoryTree->setPalette(sidePal);
    if (m_categoryTree->viewport()) { m_categoryTree->viewport()->setPalette(sidePal); m_categoryTree->viewport()->setAutoFillBackground(true); }

    const QColor selFgCol(selFg), textCol(pal.textHex);
    const bool forceVectorIcons = property("gl_force_sidebar_vector_icons").toBool() ||
                                  (qApp && qApp->property("gl_force_sidebar_vector_icons").toBool());
    static const bool s_sysHasNerdFamily = QFontDatabase::hasFamily(QStringLiteral("Symbols Nerd Font"));
    static const QFont s_nerdFont(QStringLiteral("Symbols Nerd Font"), 11);
    const bool hasNerdFamily = !forceVectorIcons && s_sysHasNerdFamily;
    const QFont& nerdFont = s_nerdFont;
    const QFontMetrics nerdFm(nerdFont);

    auto renderCategoryPixmap = [&](int pageIdx, const QString& glyph, const QColor& fg) -> QPixmap {
        QPixmap pm(16, 16);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const uint ucs4 = !glyph.isEmpty() ? glyph.toUcs4().value(0, 0u) : 0u;
        if (hasNerdFamily && ucs4 != 0u && nerdFm.inFontUcs4(ucs4)) {
            p.setFont(nerdFont);
            p.setPen(fg);
            p.drawText(0, 0, 16, 16, Qt::AlignCenter, glyph);
            p.end();
            return pm;
        }
        p.setPen(QPen(fg, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        switch (pageIdx) {
            case 0: // Appearance
                p.drawEllipse(QRectF(2.5, 2.5, 11.0, 11.0));
                p.drawPoint(QPointF(6.0, 6.5)); p.drawPoint(QPointF(10.0, 6.5)); p.drawPoint(QPointF(8.0, 10.5));
                break;
            case 1: // Editing
                p.drawLine(QPointF(3.5, 12.5), QPointF(12.0, 4.0));
                p.drawLine(QPointF(3.0, 13.5), QPointF(13.0, 13.5));
                break;
            case 2: // Behavior
                p.drawLine(QPointF(2.5, 5.5), QPointF(13.5, 5.5));
                p.drawEllipse(QPointF(6.5, 5.5), 1.8, 1.8);
                p.drawLine(QPointF(2.5, 10.5), QPointF(13.5, 10.5));
                p.drawEllipse(QPointF(10.0, 10.5), 1.8, 1.8);
                break;
            case 3: // Keybindings
                p.drawRoundedRect(QRectF(2.0, 4.0, 12.0, 8.0), 1.5, 1.5);
                p.drawLine(QPointF(5.0, 9.5), QPointF(11.0, 9.5));
                break;
            case 4: // Debugger
                p.drawEllipse(QRectF(3.5, 3.5, 9.0, 9.0));
                p.drawLine(QPointF(8.0, 1.5), QPointF(8.0, 4.0));
                p.drawLine(QPointF(8.0, 12.0), QPointF(8.0, 14.5));
                break;
            case 5: // HPC / Cluster
                p.drawRoundedRect(QRectF(2.5, 3.0, 11.0, 4.0), 1.0, 1.0);
                p.drawRoundedRect(QRectF(2.5, 9.0, 11.0, 4.0), 1.0, 1.0);
                break;
            case 6: // HPC Integration
                p.drawEllipse(QPointF(8.0, 4.5), 5.0, 2.0);
                p.drawLine(QPointF(3.0, 4.5), QPointF(3.0, 11.5));
                p.drawLine(QPointF(13.0, 4.5), QPointF(13.0, 11.5));
                p.drawArc(QRectF(3.0, 9.5, 10.0, 4.0), 180 * 16, 180 * 16);
                break;
            case 7: // Terminal
                p.drawLine(QPointF(3.5, 5.0), QPointF(7.5, 8.0));
                p.drawLine(QPointF(7.5, 8.0), QPointF(3.5, 11.0));
                p.drawLine(QPointF(9.0, 11.5), QPointF(13.0, 11.5));
                break;
            case 8: // Docsets
                p.drawRoundedRect(QRectF(2.5, 3.0, 11.0, 10.0), 1.5, 1.5);
                p.drawLine(QPointF(8.0, 3.2), QPointF(8.0, 12.8));
                break;
            case 9: // Toolbar
                p.drawRoundedRect(QRectF(2.0, 3.5, 12.0, 9.0), 1.5, 1.5);
                p.drawLine(QPointF(2.5, 6.5), QPointF(13.5, 6.5));
                break;
            case 11: // Docks & Panels
                p.drawRoundedRect(QRectF(2.0, 2.5, 12.0, 11.0), 1.5, 1.5);
                p.drawLine(QPointF(5.5, 2.5), QPointF(5.5, 13.5));
                p.drawLine(QPointF(5.5, 9.5), QPointF(14.0, 9.5));
                break;
            default: // Plugins
                p.drawRoundedRect(QRectF(3.5, 5.5, 9.0, 7.0), 1.5, 1.5);
                p.drawLine(QPointF(6.0, 3.0), QPointF(6.0, 5.5));
                p.drawLine(QPointF(10.0, 3.0), QPointF(10.0, 5.5));
                break;
        }
        p.end();
        return pm;
    };

    QTreeWidgetItem* activeItem = m_categoryTree->currentItem();
    auto paintIcon = [&](auto& self, QTreeWidgetItem* item) -> void {
        if (!item) return;
        const int pageIdx = item->data(0, Qt::UserRole).toInt();
        const QString glyph = item->data(0, Qt::UserRole + 1).toString();
        const QColor fg = (item == activeItem) ? selFgCol : textCol;
        item->setIcon(0, QIcon(renderCategoryPixmap(pageIdx, glyph, fg)));
        for (int c = 0; c < item->childCount(); ++c) self(self, item->child(c));
    };
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) paintIcon(paintIcon, m_categoryTree->topLevelItem(i));
    refreshSidebarIcons();
}

void PreferencesDialog::selectCategoryPage(int pageIndex) {
    if (m_categoryTree) {
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> findByPage = [&](QTreeWidgetItem* n) -> QTreeWidgetItem* {
            if (!n) return nullptr;
            if (n->data(0, Qt::UserRole).toInt() == pageIndex) return n;
            for (int c = 0; c < n->childCount(); ++c) {
                if (auto* hit = findByPage(n->child(c))) return hit;
            }
            return nullptr;
        };
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            if (auto* hit = findByPage(m_categoryTree->topLevelItem(i))) {
                m_categoryTree->setCurrentItem(hit);
                break;
            }
        }
    }
    if (m_stack && pageIndex >= 0 && pageIndex < m_stack->count()) {
        m_stack->setCurrentIndex(pageIndex);
    }
    if (m_docksPanelsPage && pageIndex == 11) {
        m_docksPanelsPage->syncFromMainWindow();
    }
}

QStringList PreferencesDialog::pendingToolbarLayout() const {
    return m_toolbarPage ? m_toolbarPage->pendingToolbarLayout()
                         : gridlock::core::ConfigManager::instance().toolbarLayout();
}

bool PreferencesDialog::parseSlurmBatchScript(const QString& scriptText) {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->parseSlurmBatchScript(scriptText) : false;
}
bool PreferencesDialog::loadSlurmBatchScriptFile(const QString& filePath) {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->loadSlurmBatchScriptFile(filePath) : false;
}
QString PreferencesDialog::generateSlurmBatchScript() const {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->generateSlurmBatchScript() : QString();
}
QString PreferencesDialog::slurmFieldValue(const QString& key) const {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->slurmFieldValue(key) : QString();
}

}  // namespace gridlock::ui
