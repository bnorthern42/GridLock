/**
 * @file TerminalSessionContainer.cpp
 * @brief Implementation of the multi-tab TerminalSessionContainer dock widget.
 */

#include "TerminalSessionContainer.hpp"

#include <algorithm>

#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QPointer>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

TerminalSessionContainer::TerminalSessionContainer(QWidget* parent)
    : TerminalDockWidget(parent, true) {
    const auto ts = gridlock::core::ConfigManager::instance().terminalSettings();
    m_sharedFontFamily = ts.fontFamily;
    m_sharedFontSize = ts.fontSize;
    m_sharedColorScheme = ts.colorSchemeOverride.trimmed();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setObjectName(QStringLiteral("terminalTabWidget"));
    m_tabWidget->setTabsClosable(true);
    m_tabWidget->setMovable(true);
    m_tabWidget->setDocumentMode(true);
    m_tabWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    if (QTabBar* bar = m_tabWidget->tabBar()) {
        bar->setExpanding(false);
        bar->setElideMode(Qt::ElideRight);
        bar->setUsesScrollButtons(true);
        bar->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(bar, &QWidget::customContextMenuRequested, this, [this, bar](const QPoint& pos) {
            const int tabIdx = bar->tabAt(pos);
            if (tabIdx < 0) return;
            QPointer<QMenu> menu(createTabContextMenu(tabIdx, this));
            if (!menu) return;
            menu->exec(bar->mapToGlobal(pos));
            if (menu) menu->deleteLater();
        });
        bar->installEventFilter(this);
    }

    m_newTabBtn = new QToolButton(m_tabWidget);
    m_newTabBtn->setObjectName(QStringLiteral("terminalNewTabBtn"));
    m_newTabBtn->setText(QStringLiteral("+"));
    m_newTabBtn->setToolTip(tr("New Terminal Tab"));
    m_newTabBtn->setAccessibleName(tr("New Terminal Tab"));
    m_newTabBtn->setCursor(Qt::PointingHandCursor);
    m_newTabBtn->setFocusPolicy(Qt::TabFocus);
    const int btnH = (std::max)(22, QFontMetrics(gridlock::core::managers::ThemeManager::uiFont()).height() + 6);
    m_newTabBtn->setMinimumSize((std::max)(28, btnH + 4), btnH);
    m_tabWidget->setCornerWidget(m_newTabBtn, Qt::TopRightCorner);
    m_newTabBtn->installEventFilter(this);

    connect(m_newTabBtn, &QToolButton::clicked, this, [this]() { (void)createSession(); });
    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, &TerminalSessionContainer::closeSession);
    connect(m_tabWidget, &QTabWidget::tabBarDoubleClicked, this, [this](int index) {
        if (index >= 0) promptRenameSession(index);
    });
    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int index) {
        if (index >= 0 && isVisible()) {
            if (TerminalDockWidget* term = sessionAt(index)) {
                term->ensureShellStarted();
            }
        }
    });

    m_tabWidget->installEventFilter(this);
    installEventFilter(this);
    layout->addWidget(m_tabWidget, 1);

    // Create the default "Terminal 1" tab with deferred shell start preserved.
    (void)createSessionInternal(QString(), false);
    reloadStyle();
    enforceChromeFixedPitch();
}

TerminalSessionContainer::~TerminalSessionContainer() {
    shutdownTerminalSession();
}

TerminalDockWidget* TerminalSessionContainer::activeTerminal() {
    return m_tabWidget ? qobject_cast<TerminalDockWidget*>(m_tabWidget->currentWidget()) : nullptr;
}

const TerminalDockWidget* TerminalSessionContainer::activeTerminal() const {
    return m_tabWidget ? qobject_cast<const TerminalDockWidget*>(m_tabWidget->currentWidget()) : nullptr;
}

TerminalDockWidget* TerminalSessionContainer::sessionAt(int index) {
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count()) return nullptr;
    return qobject_cast<TerminalDockWidget*>(m_tabWidget->widget(index));
}

const TerminalDockWidget* TerminalSessionContainer::sessionAt(int index) const {
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count()) return nullptr;
    return qobject_cast<const TerminalDockWidget*>(m_tabWidget->widget(index));
}

int TerminalSessionContainer::sessionCount() const {
    return m_tabWidget ? m_tabWidget->count() : 0;
}

TerminalDockWidget* TerminalSessionContainer::createSession(const QString& title) {
    return createSessionInternal(title, true);
}

TerminalDockWidget* TerminalSessionContainer::createSessionInternal(const QString& title,
                                                                    bool focusAndStartIfVisible) {
    if (!m_tabWidget) return nullptr;
    const QString label = title.trimmed().isEmpty()
                              ? tr("Terminal %1").arg(m_nextSessionNumber++)
                              : title.trimmed();
    auto* session = new TerminalDockWidget(label, m_tabWidget);
    session->setObjectName(QStringLiteral("TerminalSession_%1").arg(m_tabWidget->count() + 1));

    if (!m_sharedFontFamily.isEmpty()) {
        session->setTerminalFont(m_sharedFontFamily, m_sharedFontSize);
    }
    if (!m_sharedColorScheme.isEmpty()) {
        session->setColorScheme(m_sharedColorScheme);
    } else {
        session->reloadStyle();
    }
    if (m_sharedScrollback > 0) {
        session->setScrollbackLines(m_sharedScrollback);
    }
    if (!m_sharedEnvironment.isEmpty()) {
        session->setEnvironment(m_sharedEnvironment);
    }
    if (!m_sharedShellProgram.isEmpty()) {
        session->setShellProgram(m_sharedShellProgram);
    }
    if (!m_sharedWorkingDir.isEmpty()) {
        session->setWorkingDirectory(m_sharedWorkingDir);
    }

    const int idx = m_tabWidget->addTab(session, label);
    if (focusAndStartIfVisible) {
        m_tabWidget->setCurrentIndex(idx);
        if (isVisible()) {
            session->ensureShellStarted();
        }
    }
    syncTabBarGeometry();
    return session;
}

void TerminalSessionContainer::closeSession(int index) {
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count()) return;
    TerminalDockWidget* victim = sessionAt(index);
    m_tabWidget->removeTab(index);
    if (victim) {
        victim->shutdownTerminalSession();
        delete victim;
    }
    if (m_tabWidget->count() == 0) {
        m_nextSessionNumber = 1;
        (void)createSessionInternal(QString(), isVisible());
    }
    syncTabBarGeometry();
}

void TerminalSessionContainer::closeOtherSessions(int keepIndex) {
    if (!m_tabWidget || keepIndex < 0 || keepIndex >= m_tabWidget->count()) return;
    for (int i = m_tabWidget->count() - 1; i >= 0; --i) {
        if (i == keepIndex) continue;
        TerminalDockWidget* victim = sessionAt(i);
        m_tabWidget->removeTab(i);
        if (victim) {
            victim->shutdownTerminalSession();
            delete victim;
        }
    }
    m_tabWidget->setCurrentIndex(0);
    syncTabBarGeometry();
}

bool TerminalSessionContainer::renameSession(int index, const QString& title) {
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count()) return false;
    const QString cleaned = title.trimmed();
    if (cleaned.isEmpty()) return false;
    m_tabWidget->setTabText(index, cleaned);
    return true;
}

void TerminalSessionContainer::promptRenameSession(int index) {
    if (!m_tabWidget || index < 0 || index >= m_tabWidget->count()) return;
    bool ok = false;
    const QString currentTitle = m_tabWidget->tabText(index);
    const QString nextTitle = QInputDialog::getText(
        this, tr("Rename Terminal Tab"), tr("Session name:"), QLineEdit::Normal, currentTitle, &ok);
    if (ok) {
        (void)renameSession(index, nextTitle);
    }
}

QMenu* TerminalSessionContainer::createTabContextMenu(int tabIndex, QWidget* parent) {
    auto* menu = new QMenu(parent ? parent : this);
    menu->setObjectName(QStringLiteral("terminalTabContextMenu"));
    QAction* newAct = menu->addAction(tr("New Tab"));
    connect(newAct, &QAction::triggered, this, [this]() { (void)createSession(); });

    QAction* renameAct = menu->addAction(tr("Rename Tab..."));
    connect(renameAct, &QAction::triggered, this, [this, tabIndex]() { promptRenameSession(tabIndex); });

    menu->addSeparator();

    QAction* closeAct = menu->addAction(tr("Close Tab"));
    connect(closeAct, &QAction::triggered, this, [this, tabIndex]() { closeSession(tabIndex); });

    QAction* closeOthersAct = menu->addAction(tr("Close Other Tabs"));
    closeOthersAct->setEnabled(sessionCount() > 1);
    connect(closeOthersAct, &QAction::triggered, this, [this, tabIndex]() { closeOtherSessions(tabIndex); });
    return menu;
}

void TerminalSessionContainer::setTerminalFont(const QString& family, int pointSize) {
    m_sharedFontFamily = family;
    m_sharedFontSize = pointSize;
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->setTerminalFont(family, pointSize);
        }
    }
    enforceChromeFixedPitch();
}

void TerminalSessionContainer::setColorScheme(const QString& scheme) {
    m_sharedColorScheme = scheme;
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->setColorScheme(scheme);
        }
    }
}

void TerminalSessionContainer::setColorSchemeOverride(const QString& schemeOverride) {
    const QString trimmed = schemeOverride.trimmed();
    m_sharedColorScheme =
        (trimmed.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) ? QString() : trimmed;
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->setColorSchemeOverride(m_sharedColorScheme);
        }
    }
}

QString TerminalSessionContainer::colorSchemeOverride() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->colorSchemeOverride();
    return m_sharedColorScheme;
}

QString TerminalSessionContainer::colorScheme() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->colorScheme();
    return m_sharedColorScheme;
}

QColor TerminalSessionContainer::activeBackgroundColor() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->activeBackgroundColor();
    return TerminalDockWidget::activeBackgroundColor();
}

QColor TerminalSessionContainer::activeForegroundColor() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->activeForegroundColor();
    return TerminalDockWidget::activeForegroundColor();
}

QColor TerminalSessionContainer::activeCursorColor() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->activeCursorColor();
    return TerminalDockWidget::activeCursorColor();
}

QColor TerminalSessionContainer::activeSelectionBackgroundColor() const {
    if (const TerminalDockWidget* active = activeTerminal()) {
        return active->activeSelectionBackgroundColor();
    }
    return TerminalDockWidget::activeSelectionBackgroundColor();
}

QVector<QColor> TerminalSessionContainer::activeAnsiPalette() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->activeAnsiPalette();
    return TerminalDockWidget::activeAnsiPalette();
}

void TerminalSessionContainer::reloadStyle() {
    TerminalDockWidget::reloadStyle();
    const auto pal = gridlock::core::managers::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::managers::ThemeManager::uiFont();
    const double uiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
    const int tabMinH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    setStyleSheet(QStringLiteral(
        "QWidget#TerminalDock { background-color: %1; border: none; }"
        "QTabWidget#terminalTabWidget::pane { border: none; background-color: %1; }"
        "QTabWidget#terminalTabWidget > QTabBar { background-color: %2; border-bottom: 1px solid %3; }"
        "QTabWidget#terminalTabWidget > QTabBar::tab { "
        "  background-color: %2; color: %4; border: none; border-right: 1px solid %3; "
        "  padding: 2px 10px; font-size: %8pt; font-weight: 400; min-height: %9px; "
        "}"
        "QTabWidget#terminalTabWidget > QTabBar::tab:selected { "
        "  background-color: %1; color: %5; border-bottom: 2px solid %6; font-weight: 600; "
        "}"
        "QTabWidget#terminalTabWidget > QTabBar::tab:hover:!selected { "
        "  background-color: %7; color: %5; "
        "}"
        "QToolButton#terminalNewTabBtn { "
        "  background-color: %2; color: %5; border: none; border-left: 1px solid %3; "
        "  font-size: %10pt; font-weight: 500; padding: 0px; margin: 0px; "
        "}"
        "QToolButton#terminalNewTabBtn:hover { background-color: %7; color: %6; }"
        "QToolButton#terminalNewTabBtn:focus { border: 1.5px solid %6; }")
                      .arg(pal.canvasHex, pal.headerHex, pal.borderHex, pal.mutedTextHex,
                           pal.textHex, pal.accentHex, pal.hoverHex,
                           QString::number(uiPt, 'f', 1), QString::number(tabMinH),
                           QString::number(uiPt + 1.0, 'f', 1)));

    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->reloadStyle();
        }
    }
    enforceChromeFixedPitch();
    syncTabBarGeometry();
}

void TerminalSessionContainer::setScrollbackLines(int lines) {
    m_sharedScrollback = lines;
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->setScrollbackLines(lines);
        }
    }
}

int TerminalSessionContainer::scrollbackLines() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->scrollbackLines();
    return m_sharedScrollback;
}

void TerminalSessionContainer::setShellProgram(const QString& shellPath) {
    m_sharedShellProgram = shellPath.trimmed();
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i); sess && !sess->isShellStarted()) {
            sess->setShellProgram(m_sharedShellProgram);
        }
    }
}

QString TerminalSessionContainer::shellProgram() const {
    if (const TerminalDockWidget* active = activeTerminal()) {
        return active->shellProgram();
    }
    return resolveShellExecutable(
        m_sharedShellProgram.isEmpty()
            ? gridlock::core::ConfigManager::instance().terminalSettings().shellPath
            : m_sharedShellProgram);
}

void TerminalSessionContainer::setEnvironment(const QStringList& env) {
    m_sharedEnvironment = env;
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->setEnvironment(env);
        }
    }
}

QStringList TerminalSessionContainer::environment() const {
    if (const TerminalDockWidget* active = activeTerminal()) return active->environment();
    return m_sharedEnvironment;
}

void TerminalSessionContainer::sendCommand(const QString& command) {
    if (TerminalDockWidget* active = activeTerminal()) {
        active->sendCommand(command);
    }
}

QString TerminalSessionContainer::lastSentCommand() const {
    const TerminalDockWidget* active = activeTerminal();
    return active ? active->lastSentCommand() : QString();
}

void TerminalSessionContainer::setWorkingDirectory(const QString& dirPath) {
    const QString trimmed = dirPath.trimmed();
    if (trimmed.isEmpty()) return;
    const QFileInfo rawInfo(trimmed);
    if (!rawInfo.exists()) return;
    const QFileInfo dirInfo(rawInfo.isDir() ? rawInfo.absoluteFilePath() : rawInfo.absolutePath());
    const QString canonical = !dirInfo.canonicalFilePath().isEmpty()
                                  ? dirInfo.canonicalFilePath()
                                  : QDir::cleanPath(dirInfo.absoluteFilePath());
    if (canonical.isEmpty() || !QDir(canonical).exists()) return;
    m_sharedWorkingDir = canonical;
    if (TerminalDockWidget* active = activeTerminal()) {
        active->setWorkingDirectory(canonical);
    }
}

QString TerminalSessionContainer::workingDirectory() const {
    if (const TerminalDockWidget* active = activeTerminal()) {
        if (!active->workingDirectory().isEmpty()) return active->workingDirectory();
    }
    return m_sharedWorkingDir;
}

bool TerminalSessionContainer::areAllChildWidgetsFixedPitch() const {
    const_cast<TerminalSessionContainer*>(this)->enforceChromeFixedPitch();
    const TerminalDockWidget* active = activeTerminal();
    return active ? active->areAllChildWidgetsFixedPitch() : true;
}

void TerminalSessionContainer::ensureShellStarted() {
    if (TerminalDockWidget* active = activeTerminal()) {
        active->ensureShellStarted();
    }
}

bool TerminalSessionContainer::isShellStarted() const {
    const TerminalDockWidget* active = activeTerminal();
    return active ? active->isShellStarted() : false;
}

int TerminalSessionContainer::shellPid() const {
    const TerminalDockWidget* active = activeTerminal();
    return active ? active->shellPid() : 0;
}

void TerminalSessionContainer::shutdownTerminalSession() {
    for (int i = 0; i < sessionCount(); ++i) {
        if (TerminalDockWidget* sess = sessionAt(i)) {
            sess->shutdownTerminalSession();
        }
    }
}

void TerminalSessionContainer::clearTerminal() {
    if (TerminalDockWidget* active = activeTerminal()) {
        active->clearTerminal();
    }
}

bool TerminalSessionContainer::lastClearSentFormFeed() const {
    const TerminalDockWidget* active = activeTerminal();
    return active ? active->lastClearSentFormFeed() : false;
}

QMenu* TerminalSessionContainer::createContextMenu(QWidget* parent) {
    if (TerminalDockWidget* active = activeTerminal()) {
        return active->createContextMenu(parent ? parent : active);
    }
    return nullptr;
}

void TerminalSessionContainer::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    syncTabBarGeometry();
    ensureShellStarted();
}

void TerminalSessionContainer::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    syncTabBarGeometry();
}

bool TerminalSessionContainer::eventFilter(QObject* watched, QEvent* event) {
    if (event) {
        const QEvent::Type t = event->type();
        if (t == QEvent::ShortcutOverride) {
            auto* ke = static_cast<QKeyEvent*>(event);
            const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
            if (mods == Qt::ControlModifier && ke->key() >= Qt::Key_A && ke->key() <= Qt::Key_Z) {
                ke->accept();
                return true;
            }
        } else if (!m_enforcingChromeFont && (t == QEvent::FontChange || t == QEvent::StyleChange)) {
            enforceChromeFixedPitch();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void TerminalSessionContainer::syncTabBarGeometry() {
    if (!m_tabWidget) return;
    if (QTabBar* bar = m_tabWidget->tabBar()) {
        const int cornerW = m_newTabBtn ? m_newTabBtn->width() : 28;
        const int targetW = (std::max)(0, width() - cornerW - 2);
        bar->setMinimumWidth(0);
        bar->setMaximumWidth(targetW > 0 ? targetW : QWIDGETSIZE_MAX);
    }
}

void TerminalSessionContainer::enforceChromeFixedPitch() {
    if (m_enforcingChromeFont) return;
    m_enforcingChromeFont = true;
    QFont mono = activeTerminal() ? activeTerminal()->activeTerminalFont() : activeTerminalFont();
    mono.setFixedPitch(true);
    mono.setStyleHint(QFont::Monospace);
    if (m_tabWidget) {
        m_tabWidget->setFont(mono);
        if (QTabBar* bar = m_tabWidget->tabBar()) bar->setFont(mono);
    }
    if (m_newTabBtn) m_newTabBtn->setFont(mono);
    m_enforcingChromeFont = false;
}

}  // namespace gridlock::ui
