/**
 * @file PreferencesDialog.cpp
 * @brief Implementation of the central PreferencesDialog shell, sidebar, page stack, and persistence flush.
 */

#include "PreferencesDialog.hpp"
#include "../../input/KeyChordDispatcher.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../../core/FileColorHighlightService.hpp"
#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/DocsetManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include <QtAwesome.h>

#include <algorithm>
#include <utility>

#include <QAbstractSpinBox>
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
#include <QMainWindow>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPointer>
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

PreferencesDialog::PreferencesDialog(QWidget* parent, bool lazyPages, int initialPage)
    : QDialog(parent), m_lazyPages(lazyPages), m_initialPage(std::clamp(initialPage, 0, 14)) {
    setObjectName(QStringLiteral("PreferencesDialog"));
    setWindowTitle(tr("Preferences - GridLock"));
    int minW = 1080, minH = 640, targetW = 1200, targetH = 720;
    if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
        if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            if (avail.width() > 0 && avail.height() > 0) {
                const int maxW = (std::max)(560, avail.width() - 40);
                const int maxH = (std::max)(360, avail.height() - 40);
                minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
                targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
            }
        }
    }
    setMinimumSize(minW, minH); resize(targetW, targetH);
    setAttribute(Qt::WA_StyledBackground, true); setAutoFillBackground(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0); rootLayout->setSpacing(0);
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setHandleWidth(1); m_splitter->setChildrenCollapsible(false);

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

    m_splitter->addWidget(m_categoryTree); m_splitter->addWidget(m_stack);
    m_splitter->setStretchFactor(0, 0); m_splitter->setStretchFactor(1, 1);
    const int initialSideW = m_categoryTree ? m_categoryTree->minimumWidth() : 168;
    m_splitter->setSizes({initialSideW, (std::max)(720, targetW - initialSideW)});
    rootLayout->addWidget(m_splitter, 1);

    auto* line = new QLabel(this); line->setFixedHeight(1); line->setObjectName(QStringLiteral("separator"));
    rootLayout->addWidget(line);
    setupButtonBox();
    rootLayout->addWidget(m_buttonBox);

    if (!m_lazyPages) {
        normalizePageControls(this);
    }
    applyDialogThemeChrome(); syncCategoryTreeChrome();
    if (m_initialPage != 0) {
        selectCategoryPage(m_initialPage);
    }
    auto& tm = gridlock::core::managers::ThemeManager::instance();
    connect(&tm, &gridlock::core::managers::ThemeManager::themeChanged,
            this, [this](const QString&) { applyDialogThemeChrome(); syncCategoryTreeChrome(); });
    connect(&tm, &gridlock::core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) { applyDialogThemeChrome(); syncCategoryTreeChrome(); });
}

void PreferencesDialog::normalizePageControls(QWidget* root) {
    if (!root) return;
    const int ctrlMinH = (std::max)(26, fontMetrics().height() + 8);
    for (QPushButton* btn : root->findChildren<QPushButton*>()) {
        if (m_buttonBox && m_buttonBox->buttons().contains(btn)) continue;
        btn->setMinimumHeight(ctrlMinH);
        if (btn->text().contains(QStringLiteral("Browse"), Qt::CaseInsensitive)) btn->setMinimumWidth(96);
    }
    for (QLineEdit* edit : root->findChildren<QLineEdit*>()) {
        if (qobject_cast<QAbstractSpinBox*>(edit->parentWidget()) ||
            qobject_cast<QComboBox*>(edit->parentWidget())) {
            continue;
        }
        edit->setMinimumHeight(ctrlMinH);
    }
    for (QAbstractSpinBox* spin : root->findChildren<QAbstractSpinBox*>()) spin->setMinimumHeight(ctrlMinH);
    for (QComboBox* combo : root->findChildren<QComboBox*>()) {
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
}

void PreferencesDialog::setupSidebar() {
    m_categoryTree = new QTreeWidget(this);
    m_categoryTree->setObjectName(QStringLiteral("preferencesCategoryTree"));
    m_categoryTree->setAccessibleName(tr("Preferences categories"));
    m_categoryTree->setHeaderHidden(true); m_categoryTree->setRootIsDecorated(true);
    m_categoryTree->setIndentation(14);
    m_categoryTree->setIconSize(QSize(16, 16)); m_categoryTree->setFrameShape(QFrame::NoFrame);
    m_categoryTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_categoryTree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_categoryTree->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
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
    const bool sqlDocsetsAvailable = gridlock::core::DocsetManager::isSqlIndexingAvailable();
    for (const auto& e : {TopEntry{tr("Docks & Panels"), 11, QStringLiteral("\uf009")},
                          TopEntry{tr("Editing"), 1, QStringLiteral("\uf044")}, TopEntry{tr("Snippets"), 12, QStringLiteral("\uf121")},
                          TopEntry{tr("Refactor"), 13, QStringLiteral("\uf0d0")}, TopEntry{tr("Git"), 14, QStringLiteral("\uf126")},
                          TopEntry{tr("Behavior"), 2, QStringLiteral("\uf085")},
                          TopEntry{tr("Keybindings"), 3, QStringLiteral("\uf11c")}, TopEntry{tr("Debugger"), 4, QStringLiteral("\uf188")},
                          TopEntry{tr("HPC / Cluster"), 5, QStringLiteral("\uf233")}, TopEntry{tr("HPC Integration"), 6, QStringLiteral("\uf6ff")},
                          TopEntry{tr("Terminal"), 7, QStringLiteral("\uf120")}, TopEntry{tr("Docsets"), 8, QStringLiteral("\uf02d")},
                          TopEntry{tr("Plugins"), 10, QStringLiteral("\uf1e6")}}) {
        if (e.pageIdx == 8 && !sqlDocsetsAvailable) continue;
        m_categoryTree->addTopLevelItem(makeNode(e.label, e.pageIdx, e.iconGlyph));
    }
    const int snugSideW = computeSnugSidebarWidth(sideFont);
    applySidebarWidth(snugSideW);
    m_categoryTree->expandAll(); m_categoryTree->setCurrentItem(appearanceItem);
    connect(m_categoryTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem* previous) {
        if (current && m_stack) {
            const int pageIdx = current->data(0, Qt::UserRole).toInt();
            if (pageIdx >= 0 && pageIdx < m_stack->count()) {
                ensurePageCreated(pageIdx);
                m_stack->setCurrentIndex(pageIdx);
            }
        }
        updateCategoryItemIcon(previous, false);
        updateCategoryItemIcon(current, true);
    });
}

void PreferencesDialog::setupPages() {
    m_stack = new QStackedWidget(this);
    m_stack->setAttribute(Qt::WA_StyledBackground, true); m_stack->setAutoFillBackground(true);

    constexpr int kPageCount = 15;
    for (int i = 0; i < kPageCount; ++i) {
        auto* scroll = new QScrollArea(m_stack);
        scroll->setObjectName(QStringLiteral("preferencesPageScrollArea"));
        scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setAttribute(Qt::WA_StyledBackground, true); scroll->setAutoFillBackground(true);
        m_stack->addWidget(scroll);
    }

    if (m_lazyPages) {
        ensurePageCreated(m_initialPage);
    } else {
        for (int i = 0; i < kPageCount; ++i) ensurePageCreated(i);
    }

    connect(m_stack, &QStackedWidget::currentChanged, this, [this](int idx) {
        ensurePageCreated(idx);
        if (m_docksPanelsPage && idx == 11) {
            m_docksPanelsPage->refreshProfilePreview();
        } else if (m_snippetPage && idx == 12) {
            m_snippetPage->refreshAll();
        }
    });
    m_stack->setCurrentIndex(m_initialPage);
}

void PreferencesDialog::ensurePageCreated(int pageIdx) {
    if (!m_stack || pageIdx < 0 || pageIdx >= m_stack->count()) return;
    auto* scroll = qobject_cast<QScrollArea*>(m_stack->widget(pageIdx));
    if (!scroll || scroll->widget() != nullptr) return;

    MainWindow* hostMainWin = qobject_cast<MainWindow*>(parentWidget());
    gridlock::core::plugins::PluginManager* hostPlugMgr = hostMainWin ? hostMainWin->pluginManager() : nullptr;
    QWidget* page = nullptr;

    auto wireEditingRefactorSync = [this]() {
        if (!m_editingPage || !m_refactorPage) return;
        auto* edCombo = m_editingPage->findChild<QComboBox*>(QStringLiteral("lspCompletionPreviewModeCombo"));
        auto* refCombo = m_refactorPage->findChild<QComboBox*>(QStringLiteral("refactorCompletionPreviewModeCombo"));
        if (!edCombo || !refCombo) return;
        if (refCombo->property("gl_ed_sync_wired").toBool()) return;
        refCombo->setProperty("gl_ed_sync_wired", true);
        connect(edCombo, &QComboBox::currentIndexChanged, refCombo, [refCombo](int idx) {
            if (refCombo->currentIndex() != idx) {
                const QSignalBlocker b(refCombo);
                refCombo->setCurrentIndex(idx);
            }
        });
        connect(refCombo, &QComboBox::currentIndexChanged, edCombo, [edCombo](int idx) {
            if (edCombo->currentIndex() != idx) {
                const QSignalBlocker b(edCombo);
                edCombo->setCurrentIndex(idx);
            }
        });
    };
    auto wireBehaviorGitSync = [this]() {
        if (!m_behaviorPage || !m_gitPage) return;
        auto* behBadge = m_behaviorPage->findChild<QCheckBox*>(QStringLiteral("vcsShowStatusBadgeCheck"));
        auto* gitBadge = m_gitPage->findChild<QCheckBox*>(QStringLiteral("gitShowStatusBadgeCheck"));
        if (behBadge && gitBadge && !gitBadge->property("gl_beh_sync_wired").toBool()) {
            gitBadge->setProperty("gl_beh_sync_wired", true);
            connect(behBadge, &QCheckBox::toggled, gitBadge, [gitBadge](bool on) {
                if (gitBadge->isChecked() != on) {
                    const QSignalBlocker b(gitBadge);
                    gitBadge->setChecked(on);
                }
            });
            connect(gitBadge, &QCheckBox::toggled, behBadge, [behBadge](bool on) {
                if (behBadge->isChecked() != on) {
                    const QSignalBlocker b(behBadge);
                    behBadge->setChecked(on);
                }
            });
        }
        auto* behPath = m_behaviorPage->findChild<QLineEdit*>(QStringLiteral("vcsExecutablePathEdit"));
        auto* gitPath = m_gitPage->findChild<QLineEdit*>(QStringLiteral("gitVcsExecutableEdit"));
        if (behPath && gitPath && !gitPath->property("gl_beh_sync_wired").toBool()) {
            gitPath->setProperty("gl_beh_sync_wired", true);
            connect(behPath, &QLineEdit::textChanged, gitPath, [gitPath](const QString& t) {
                if (gitPath->text() != t) {
                    const QSignalBlocker b(gitPath);
                    gitPath->setText(t);
                }
            });
            connect(gitPath, &QLineEdit::textChanged, behPath, [behPath](const QString& t) {
                if (behPath->text() != t) {
                    const QSignalBlocker b(behPath);
                    behPath->setText(t);
                }
            });
        }
    };

    switch (pageIdx) {
        case 0: {
            m_appearancePage = new AppearanceSettingsPage(scroll);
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
                m_menuBarWindowControlsCheck->setToolTip(tr("Show Minimize, Maximize, and Close corner buttons and drag-to-move support on the menu bar (recommended for tiling/scrolling WMs without native titlebars; leave off on KDE/GNOME to avoid duplicate controls)."));
                appForm->addRow(tr("Window Chrome:"), m_menuBarWindowControlsCheck);
            }
            page = m_appearancePage;
            break;
        }
        case 1: m_editingPage = new EditingSettingsPage(scroll); wireEditingRefactorSync(); page = m_editingPage; break;
        case 2: m_behaviorPage = new BehaviorSettingsPage(scroll); wireBehaviorGitSync(); page = m_behaviorPage; break;
        case 3: m_keybindingsPage = new KeybindingsSettingsPage(scroll); page = m_keybindingsPage; break;
        case 4: m_debuggerPage = new DebuggerSettingsPage(scroll); page = m_debuggerPage; break;
        case 5: {
            m_hpcPage = new HpcSettingsPage(scroll);
            connect(m_hpcPage, &HpcSettingsPage::openHpcIntegrationRequested, this, [this]() {
                if (!m_categoryTree) return;
                for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
                    if (auto* item = m_categoryTree->topLevelItem(i); item && item->data(0, Qt::UserRole).toInt() == 6) {
                        m_categoryTree->setCurrentItem(item);
                        break;
                    }
                }
            });
            page = m_hpcPage;
            break;
        }
        case 6: m_hpcIntegrationPage = new HpcIntegrationSettingsPage(scroll); page = m_hpcIntegrationPage; break;
        case 7: m_terminalPage = new TerminalSettingsPage(scroll); page = m_terminalPage; break;
        case 8: m_docsetPage = new DocsetSettingsPage(scroll); page = m_docsetPage; break;
        case 9: m_toolbarPage = new ToolbarSettingsPage(scroll); page = m_toolbarPage; break;
        case 10: m_pluginPage = new PluginSettingsPage(hostPlugMgr, scroll); page = m_pluginPage; break;
        case 11: {
            DocksPanelsSettingsPage::WindowStateCaptureCallback captureCb = m_windowStateCaptureCallback;
            DocksPanelsSettingsPage::WindowStateRestoreCallback restoreCb = m_windowStateRestoreCallback;
            if (!captureCb) {
                if (auto* hostQmw = qobject_cast<QMainWindow*>(parentWidget())) {
                    captureCb = [mw = QPointer<QMainWindow>(hostQmw)]() -> QString {
                        return mw ? QString::fromLatin1(mw->saveState().toBase64()) : QString();
                    };
                }
            }
            if (!restoreCb) {
                if (auto* hostQmw = qobject_cast<QMainWindow*>(parentWidget())) {
                    restoreCb = [mw = QPointer<QMainWindow>(hostQmw)](const QByteArray& rawState) -> bool {
                        return mw ? mw->restoreState(rawState) : false;
                    };
                }
            }
            m_docksPanelsPage = new DocksPanelsSettingsPage(hostMainWin, scroll,
                                                            std::move(captureCb),
                                                            std::move(restoreCb));
            page = m_docksPanelsPage;
            break;
        }
        case 12: m_snippetPage = new SnippetSettingsPage(scroll); page = m_snippetPage; break;
        case 13: {
            m_refactorPage = new PreferencesRefactorPage(scroll);
            wireEditingRefactorSync();
            page = m_refactorPage;
            break;
        }
        case 14: {
            const QString wsDir = hostMainWin ? hostMainWin->effectiveWorkspaceDirectory() : QString();
            m_gitPage = new PreferencesGitPage(wsDir, scroll);
            wireBehaviorGitSync();
            page = m_gitPage;
            break;
        }
        default: return;
    }

    if (!page) return;
    page->setAttribute(Qt::WA_StyledBackground, true);
    page->setAutoFillBackground(true);
    scroll->setWidget(page);
    if (m_lazyPages) {
        normalizePageControls(page);
        const QPalette dlgPal = palette();
        page->setPalette(dlgPal);
        if (scroll->viewport()) scroll->viewport()->setPalette(dlgPal);
        if (pageIdx == 9 && m_toolbarPage) {
            m_toolbarPage->syncThemeChrome(gridlock::core::managers::ThemeManager::activePalette());
        }
    }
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
    auto* openCfgBtn = m_buttonBox->addButton(tr("Open Config File..."), QDialogButtonBox::ActionRole);
    openCfgBtn->setObjectName(QStringLiteral("prefsOpenConfigBtn"));
    openCfgBtn->setAccessibleName(tr("Open Global Config File (config.toml)"));
    openCfgBtn->setToolTip(tr("Open GridLock's raw global config.toml in the built-in editor"));
    connect(openCfgBtn, &QPushButton::clicked, this, &PreferencesDialog::openConfigFileRequested);
    for (QAbstractButton* btn : m_buttonBox->buttons()) if (btn) { btn->setIcon(QIcon()); btn->setIconSize(QSize(0, 0)); }
    m_buttonBox->installEventFilter(new IconStripFilter(m_buttonBox));
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &PreferencesDialog::acceptAndApply);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_buttonBox->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PreferencesDialog::apply);
}

void PreferencesDialog::apply() {
    QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    auto& cfg = gridlock::core::ConfigManager::instance();
    if (m_appearancePage) {
        s.setValue("appearance/theme", m_appearancePage->selectedTheme()); s.setValue("appearance/dark_mode", m_appearancePage->isDarkMode());
        s.setValue("appearance/file_tree_style", m_appearancePage->fileTreeStyle()); s.setValue("appearance/colorize_icons", m_appearancePage->colorizeIcons());
        gridlock::core::FileColorHighlightService::instance().setEnabled(
            m_appearancePage->fileColorHighlightEnabled(), true);
        s.setValue("appearance/ui_font_family", m_appearancePage->uiFontFamily()); s.setValue("appearance/ui_font_size", m_appearancePage->uiFontSize());
        s.setValue("appearance/code_font_family", m_appearancePage->codeFontFamily()); s.setValue("appearance/code_font_size", m_appearancePage->codeFontSize());
        s.sync();
        if (!m_appearancePage->selectedTheme().trimmed().isEmpty()) {
            cfg.setThemeName(m_appearancePage->selectedTheme());
        }
        cfg.setMemoryMapColorScheme(m_appearancePage->memoryMapColorScheme());
        cfg.setReducedMotion(m_appearancePage->reducedMotion());
        cfg.setColorizeBuildRawLog(m_appearancePage->colorizeBuildRawLog());
        cfg.setColorizeBuildDiagnosticsTable(m_appearancePage->colorizeBuildDiagnosticsTable());
        auto& tm = gridlock::core::managers::ThemeManager::instance();
        const bool appearanceDirtyBeforeCommit = m_appearancePage->hasAppearanceOrFontChanges();
        m_appearancePage->commitStagedPaletteOverrides();
        const bool themeOrFontsDirty =
            appearanceDirtyBeforeCommit ||
            tm.activeThemeId() != m_appearancePage->selectedTheme() ||
            (qApp && qRound(qApp->font().pointSizeF() > 0.0 ? qApp->font().pointSizeF() : 10.0) != m_appearancePage->uiFontSize());
        if (themeOrFontsDirty) {
            tm.applyThemeAndFonts();
            applyDialogThemeChrome();
            syncCategoryTreeChrome();
        } else {
            tm.invalidateTypographyCache();
        }
        m_appearancePage->snapshotCurrentTheme();
    }

    if (m_editingPage) {
        s.setValue("editing/tab_width", m_editingPage->tabWidth()); s.setValue("editing/insert_spaces", m_editingPage->insertSpaces());
        s.setValue("editing/show_whitespace", m_editingPage->showWhitespace()); s.setValue("editing/word_wrap", m_editingPage->wordWrap());
        s.setValue("editing/show_edge_column", m_editingPage->showEdgeColumn()); s.setValue("editing/edge_column", m_editingPage->edgeColumn());
        s.setValue("editing/rainbow_brackets", m_editingPage->rainbowBrackets()); s.setValue("editing/data_doc_highlighting", m_editingPage->dataDocHighlighting());
        s.setValue("editor/inline_variable_values", m_editingPage->inlineVariableValues());
        s.setValue(QStringLiteral("editor.sticky_scroll"), m_editingPage->stickyScroll());
        cfg.setShowEdgeColumn(m_editingPage->showEdgeColumn());
        cfg.setEdgeColumn(m_editingPage->edgeColumn());
        cfg.setEdgeColumnLineColor(m_editingPage->edgeColumnLineColor());
        cfg.setLspCompletionMinChars(m_editingPage->lspCompletionMinChars());
        cfg.setCompletionPreviewMode(m_editingPage->completionPreviewMode());
        cfg.setRainbowBracketsEnabled(m_editingPage->rainbowBrackets());
        cfg.setDataDocHighlightingEnabled(m_editingPage->dataDocHighlighting());
        cfg.setShowWhitespaceEnabled(m_editingPage->showWhitespace());
        cfg.setMinimapEnabled(m_editingPage->minimapEnabled());
        cfg.setMinimapScrollbarMode(m_editingPage->minimapScrollbarMode());
        cfg.setInlineVariableValuesEnabled(m_editingPage->inlineVariableValues());
        cfg.setHideInlayHintsInZenMode(m_editingPage->hideInlayHintsInZenMode());
        cfg.setInlayHintBlockEnd(m_editingPage->inlayHintBlockEnd());
        cfg.setInlayHintDefaultArguments(m_editingPage->inlayHintDefaultArguments());
        cfg.setInlayHintTypeNameLimit(m_editingPage->inlayHintTypeNameLimit());
        cfg.setInlayHintsEnabled(m_editingPage->inlayHints());
        cfg.setFormatOnSaveEnabled(m_editingPage->formatOnSave());
        cfg.setSemanticHighlightingEnabled(m_editingPage->semanticHighlighting());
        if (m_editingPage->emacsMode()) {
            cfg.setEmacsModeEnabled(true);
        } else if (m_editingPage->vimMode()) {
            cfg.setVimModeEnabled(true);
        } else {
            cfg.setVimModeEnabled(false);
            cfg.setEmacsModeEnabled(false);
        }
        cfg.setRelativeLineNumbersEnabled(m_editingPage->relativeLineNumbers());
        cfg.setGutterWidthBoundsPx(m_editingPage->gutterMinWidthPx(), m_editingPage->gutterMaxWidthPx());
        cfg.saveTreeSitterConfig(m_editingPage->treeSitterConfig());
    }
    if (m_behaviorPage) {
        cfg.setOpenProjectWindowMode(m_behaviorPage->openProjectWindowMode());
        s.setValue("behavior/restore_breakpoints", m_behaviorPage->restoreBreakpoints());
        cfg.setConfirmQuitEnabled(m_behaviorPage->confirmQuit());
        s.setValue("behavior/focus_on_stop", m_behaviorPage->focusOnStop());
        cfg.setAutoFocusStoppedRank(m_behaviorPage->autoFocusStoppedRank());
        if (auto* c = m_behaviorPage->findChild<QComboBox*>(QStringLiteral("telemetryFormatCombo"))) cfg.setTelemetryDisplayFormat(c->currentData().toString());
        cfg.setShowVcsStatusBadge(m_behaviorPage->showVcsStatusBadge());
        cfg.setVcsExecutablePath(m_behaviorPage->vcsExecutablePath());
        cfg.setTerminalLogLevel(m_behaviorPage->terminalLogLevel());
    }
    if (m_searchPopupSizeCombo) cfg.setSearchPopupSize(m_searchPopupSizeCombo->currentData().toString());
    if (m_menuBarWindowControlsCheck) cfg.setShowMenuBarWindowControls(m_menuBarWindowControlsCheck->isChecked());

    gridlock::core::DebuggerSettings ds = cfg.debuggerSettings();
    auto ps = cfg.loadProjectSettings();
    if (m_debuggerPage) {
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
        cfg.setColorizeGdbOutput(m_debuggerPage->colorizeGdbOutput());
        ps.customGdbPath = m_debuggerPage->gdbPath().toStdString();
        cfg.saveProjectSettings(ps);
    }

    if (m_hpcPage) {
        const int slurmRanks = m_hpcIntegrationPage ? (m_hpcIntegrationPage->slurmNodes() * m_hpcIntegrationPage->slurmTasks()) : 1;
        const int configuredRanks = (std::max)({1, ds.defaultRanks, ps.mpiRanks, slurmRanks});
        const bool portValid = m_hpcPage->validatePortRange(configuredRanks);
        const int savedBasePort = portValid ? m_hpcPage->baseGdbserverPort() : cfg.hpcSettings().baseGdbserverPort;
        cfg.saveHpcSettings({m_hpcPage->hostsFile(), m_hpcPage->envVars(), m_hpcPage->strictAffinity(),
                             m_hpcPage->enableSlurmMenu(), savedBasePort,
                             m_hpcPage->attachRetryTimeout()});
    }
    if (m_hpcIntegrationPage) {
        cfg.saveSshSettings({m_hpcIntegrationPage->sshHost(), m_hpcIntegrationPage->sshUser(), m_hpcIntegrationPage->sshKeyPath()});
        cfg.saveSlurmSettings(m_hpcIntegrationPage->toSlurmSettings());
    }

    if (m_docsetPage) m_docsetPage->applySettings();
    if (m_terminalPage) {
        const QString prevShell = cfg.terminalSettings().shellPath.trimmed();
        const QString nextShell = m_terminalPage->shellPath().trimmed();
        cfg.saveTerminalSettings({nextShell, m_terminalPage->fontFamily(),
                                  m_terminalPage->fontSize(), m_terminalPage->colorSchemeOverride()});
        m_terminalPage->setShellRestartNoticeVisible(prevShell != nextShell);
    }
    if (m_keybindingsPage) {
        m_keybindingsPage->applyPendingChanges();
        if (auto* mw = qobject_cast<MainWindow*>(parentWidget()); mw && mw->keyChordDispatcher()) {
            mw->keyChordDispatcher()->reloadBindings();
        }
    }
    if (m_toolbarPage) m_toolbarPage->applySettings();
    if (m_docksPanelsPage) m_docksPanelsPage->applySettings();
    if (m_snippetPage) m_snippetPage->applySettings();
    if (m_refactorPage) m_refactorPage->applySettings();
    if (m_gitPage) m_gitPage->applySettings();
    if (m_pluginPage) (void)m_pluginPage->applyChanges();

    s.sync();
    if (qApp) qApp->setProperty("gridlock_disasm_prefs_rev", qApp->property("gridlock_disasm_prefs_rev").toInt() + 1);
    emit preferencesChanged();
}

void PreferencesDialog::acceptAndApply() {
    if (m_hpcPage) {
        auto& cfg = gridlock::core::ConfigManager::instance();
        const int defaultRanks = m_debuggerPage ? m_debuggerPage->defaultRanks() : cfg.debuggerSettings().defaultRanks;
        const int mpiRanks = cfg.projectSettings().mpiRanks;
        const int slurmRanks = m_hpcIntegrationPage
                                   ? (m_hpcIntegrationPage->slurmNodes() * m_hpcIntegrationPage->slurmTasks())
                                   : 1;
        const int configuredRanks = (std::max)({1, defaultRanks, mpiRanks, slurmRanks});
        if (!m_hpcPage->validatePortRange(configuredRanks) || !m_hpcPage->portValidationText().isEmpty()) {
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
    }
    apply();
    accept();
}

void PreferencesDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_appliedInitialSidebarSize && m_categoryTree) {
        m_appliedInitialSidebarSize = true;
        applySidebarWidth(computeSnugSidebarWidth(m_categoryTree->font()));
    }
    if (m_docksPanelsPage) {
        m_docksPanelsPage->refreshProfilePreview();
    }
    if (m_gitPage) {
        if (auto* hostMainWin = qobject_cast<MainWindow*>(parentWidget())) {
            m_gitPage->setActiveWorkspaceDirectory(hostMainWin->effectiveWorkspaceDirectory());
        }
    }
}

void PreferencesDialog::reject() {
    if (m_keybindingsPage) m_keybindingsPage->stopWhatKeyCapture();
    if (m_appearancePage) m_appearancePage->revertThemePreview();
    if (m_toolbarPage) m_toolbarPage->revertExecutionToolbarPreview();
    if (m_docksPanelsPage) m_docksPanelsPage->revertChanges();
    if (m_snippetPage) m_snippetPage->revertChanges();
    QDialog::reject();
}

int PreferencesDialog::computeSnugSidebarWidth(const QFont& sideFont) const {
    QFont boldFont = sideFont;
    boldFont.setWeight(QFont::DemiBold);
    const QFontMetrics boldFm(boldFont);
    const int indent = m_categoryTree ? m_categoryTree->indentation() : 14;
    const int iconW = m_categoryTree ? m_categoryTree->iconSize().width() : 16;
    constexpr int kIconGapAndPaddingPx = 30;  // 6px icon-text gap + 16px item L/R padding + 8px breathing room
    int maxRowW = indent + iconW + boldFm.horizontalAdvance(tr("HPC Integration")) + kIconGapAndPaddingPx;
    if (m_categoryTree) {
        std::function<void(QTreeWidgetItem*, int)> measure = [&](QTreeWidgetItem* item, int depth) {
            if (!item) return;
            const int rowW = (depth + 1) * indent + iconW + boldFm.horizontalAdvance(item->text(0)) + kIconGapAndPaddingPx;
            maxRowW = (std::max)(maxRowW, rowW);
            for (int c = 0; c < item->childCount(); ++c) measure(item->child(c), depth + 1);
        };
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            measure(m_categoryTree->topLevelItem(i), 0);
        }
    }
    return std::clamp(maxRowW, 136, 260);
}

void PreferencesDialog::applySidebarWidth(int snugW) {
    if (!m_categoryTree) return;
    m_categoryTree->setMinimumWidth(snugW);
    m_categoryTree->setMaximumWidth(snugW + 72);
    if (m_splitter) {
        const int totalW = (std::max)(width(), snugW + 720);
        m_splitter->setSizes({snugW, (std::max)(720, totalW - snugW)});
    }
}

void PreferencesDialog::syncCategoryTreeChrome() {
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor accentCol(pal.accentHex);
    const QString selFg = pal.accentTextHex;
    const QString hoverBg = pal.isDark ? pal.hoverHex : pal.canvasHex;
    const QString hoverFg = pal.isDark ? pal.contrastLightTextHex : pal.textHex;

    if (m_toolbarPage) m_toolbarPage->syncThemeChrome(pal);
    if (m_docksPanelsPage) m_docksPanelsPage->reloadTheme();
    if (m_editingPage) m_editingPage->refreshEdgeColumnLineSwatch();
    if (m_refactorPage) m_refactorPage->reloadStyle();
    if (m_gitPage) m_gitPage->reloadStyle();
    if (!m_categoryTree) return;

    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    m_categoryTree->setFont(uiF);
    const QFontMetrics sideFm(uiF);
    const int itemMinH = (std::max)(22, sideFm.height() + 8);
    const int topRowH = (std::max)(30, sideFm.height() + 14);
    const int childRowH = (std::max)(26, sideFm.height() + 10);
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
        if (auto* it = m_categoryTree->topLevelItem(i)) {
            it->setSizeHint(0, QSize(0, topRowH));
            for (int c = 0; c < it->childCount(); ++c) {
                if (auto* ch = it->child(c)) ch->setSizeHint(0, QSize(0, childRowH));
            }
        }
    }
    applySidebarWidth(computeSnugSidebarWidth(uiF));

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

    QTreeWidgetItem* activeItem = m_categoryTree->currentItem();
    auto paintIcon = [&](auto& self, QTreeWidgetItem* item) -> void {
        if (!item) return;
        updateCategoryItemIcon(item, item == activeItem);
        for (int c = 0; c < item->childCount(); ++c) self(self, item->child(c));
    };
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) paintIcon(paintIcon, m_categoryTree->topLevelItem(i));
    refreshSidebarIcons();
}

void PreferencesDialog::updateCategoryItemIcon(QTreeWidgetItem* item, bool selected) {
    if (!item) return;
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QColor fg(selected ? pal.accentTextHex : pal.textHex);
    const int pageIdx = item->data(0, Qt::UserRole).toInt();
    QStringView role = u"pref_plugins";
    switch (pageIdx) {
        case 0:  role = u"pref_appearance"; break;
        case 1:  role = u"pref_editor"; break;
        case 2:  role = u"pref_behavior"; break;
        case 3:  role = u"pref_keybindings"; break;
        case 4:  role = u"pref_debugger"; break;
        case 5:  role = u"pref_hpc"; break;
        case 6:  role = u"pref_hpc_integration"; break;
        case 7:  role = u"pref_terminal"; break;
        case 8:  role = u"pref_docsets"; break;
        case 9:  role = u"pref_toolbar"; break;
        case 10: role = u"pref_plugins"; break;
        case 11: role = u"pref_docks"; break;
        case 12: role = u"pref_snippets"; break;
        case 13: role = u"pref_refactor"; break;
        case 14: role = u"pref_git"; break;
        default: break;
    }
    item->setIcon(0, gridlock::core::ThemeManager::iconForRole(role, fg));
}

void PreferencesDialog::setWindowStateCaptureCallback(
    DocksPanelsSettingsPage::WindowStateCaptureCallback callback) {
    m_windowStateCaptureCallback = std::move(callback);
    if (m_docksPanelsPage) {
        m_docksPanelsPage->setWindowStateCaptureCallback(m_windowStateCaptureCallback);
    }
}

void PreferencesDialog::setWindowStateRestoreCallback(
    DocksPanelsSettingsPage::WindowStateRestoreCallback callback) {
    m_windowStateRestoreCallback = std::move(callback);
    if (m_docksPanelsPage) {
        m_docksPanelsPage->setWindowStateRestoreCallback(m_windowStateRestoreCallback);
    }
}

void PreferencesDialog::selectCategoryPage(int pageIndex) {
    ensurePageCreated(pageIndex);
    if (pageIndex == 14 && m_gitPage) {
        if (auto* hostMainWin = qobject_cast<MainWindow*>(parentWidget())) {
            m_gitPage->setActiveWorkspaceDirectory(hostMainWin->effectiveWorkspaceDirectory());
        }
    }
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
        m_docksPanelsPage->refreshProfilePreview();
    }
}

QStringList PreferencesDialog::pendingToolbarLayout() const {
    return m_toolbarPage ? m_toolbarPage->pendingToolbarLayout()
                         : gridlock::core::ConfigManager::instance().toolbarLayout();
}

bool PreferencesDialog::parseSlurmBatchScript(const QString& scriptText) {
    ensurePageCreated(6);
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->parseSlurmBatchScript(scriptText) : false;
}
bool PreferencesDialog::loadSlurmBatchScriptFile(const QString& filePath) {
    ensurePageCreated(6);
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->loadSlurmBatchScriptFile(filePath) : false;
}
QString PreferencesDialog::generateSlurmBatchScript() const {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->generateSlurmBatchScript() : QString();
}
QString PreferencesDialog::slurmFieldValue(const QString& key) const {
    return m_hpcIntegrationPage ? m_hpcIntegrationPage->slurmFieldValue(key) : QString();
}

}  // namespace gridlock::ui
