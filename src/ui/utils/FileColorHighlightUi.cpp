/**
 * @file FileColorHighlightUi.cpp
 * @brief Implementation of tinted editor tabs, Highlight Color context submenu, and management dialog.
 */

#include "FileColorHighlightUi.hpp"

#include <algorithm>

#include <QColorDialog>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "../../core/FileColorHighlightService.hpp"
#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

class RulesEmptyTableWidget final : public QTableWidget {
public:
    explicit RulesEmptyTableWidget(QWidget* parent = nullptr)
        : QTableWidget(0, 2, parent) {}

protected:
    void paintEvent(QPaintEvent* event) override {
        QTableWidget::paintEvent(event);
        if (rowCount() > 0 || !viewport()) return;
        QPainter p(viewport());
        const auto pal = core::ThemeManager::activePalette();
        p.setPen(QColor(pal.mutedTextHex));
        p.setFont(core::ThemeManager::uiFont());
        p.drawText(viewport()->rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap,
                   tr("No files or folders are currently highlighted in this project.\n"
                      "Right-click any file, folder, or editor tab and choose Highlight Color."));
    }
};

}  // namespace

TintedEditorTabBar::TintedEditorTabBar(QWidget* parent)
    : QTabBar(parent) {}

void TintedEditorTabBar::setTabPathResolver(std::function<QString(int)> resolver) {
    m_tabPathResolver = std::move(resolver);
}

void TintedEditorTabBar::paintEvent(QPaintEvent* event) {
    QTabBar::paintEvent(event);
    const auto& svc = core::FileColorHighlightService::instance();
    if (!svc.isEnabled() || !m_tabPathResolver) return;

    const auto pal = core::ThemeManager::activePalette();
    const bool isDark = pal.isDark;
    const int curIdx = currentIndex();
    const QRect clip = event ? event->rect() : rect();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int i = 0; i < count(); ++i) {
        const QRect r = tabRect(i);
        if (!r.isValid() || !clip.intersects(r)) continue;
        const QString path = m_tabPathResolver(i);
        if (path.isEmpty()) continue;
        const QColor accent = svc.effectiveColorForPath(path);
        if (!accent.isValid()) continue;

        const bool isCurrent = (i == curIdx);
        QColor wash = accent;
        wash.setAlpha(isDark ? (isCurrent ? 44 : 32) : (isCurrent ? 38 : 26));
        painter.fillRect(r.adjusted(1, 1, -1, isCurrent ? -2 : -1), wash);

        const int stripH = (std::max)(2, r.height() - 6);
        painter.fillRect(QRect(r.left() + 1, r.top() + 3, 3, stripH), accent);
    }
}

TintedEditorTabWidget::TintedEditorTabWidget(QWidget* parent)
    : QTabWidget(parent) {
    auto* tintedBar = new TintedEditorTabBar(this);
    tintedBar->setTabPathResolver([this](int idx) -> QString {
        QWidget* w = widget(idx);
        return w ? w->property("absolutePath").toString() : QString();
    });
    setTabBar(tintedBar);

    connect(&core::FileColorHighlightService::instance(),
            &core::FileColorHighlightService::colorsChanged,
            this, [this]() {
                if (tabBar()) tabBar()->update();
            });
}

QIcon makeHighlightSwatchIcon(const QColor& color, int sizePx) {
    const int s = (std::max)(10, sizePx);
    QPixmap pm(s, s);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const auto pal = core::ThemeManager::activePalette();
    p.setBrush(color.isValid() ? color : QColor(pal.mutedTextHex));
    p.setPen(QPen(QColor(pal.borderHex), 1.0));
    p.drawRoundedRect(QRectF(1.0, 1.0, s - 2.0, s - 2.0), 3.0, 3.0);
    return QIcon(pm);
}

QMenu* populateHighlightColorMenu(QMenu* parentMenu, const QString& targetPath, QWidget* dialogParent,
                                  std::function<void(const QString&)> openConfigFileCb) {
    auto& svc = core::FileColorHighlightService::instance();
    const QString cleanedPath = targetPath.trimmed();
    if (!parentMenu || !svc.isEnabled() || cleanedPath.isEmpty()) return nullptr;

    if (!parentMenu->isEmpty()) {
        parentMenu->addSeparator();
    }

    QMenu* sub = parentMenu->addMenu(QObject::tr("Highlight Color"));
    sub->setObjectName(QStringLiteral("highlightColorSubmenu"));

    const QColor exactColor = svc.exactColorForPath(cleanedPath);
    const QColor effectiveColor = svc.effectiveColorForPath(cleanedPath);
    const int swatchPx = (std::max)(12, QFontMetrics(core::ThemeManager::uiFont()).height() - 2);

    for (const auto& preset : core::FileColorHighlightService::presetPalette()) {
        QAction* act = sub->addAction(makeHighlightSwatchIcon(preset.color, swatchPx), preset.name);
        act->setCheckable(true);
        act->setChecked(exactColor.isValid() && exactColor.rgb() == preset.color.rgb());
        QObject::connect(act, &QAction::triggered, sub, [cleanedPath, color = preset.color]() {
            core::FileColorHighlightService::instance().setColor(cleanedPath, color, true);
        });
    }

    sub->addSeparator();

    QAction* customAct = sub->addAction(QObject::tr("Custom Color..."));
    customAct->setObjectName(QStringLiteral("highlightCustomColorAction"));
    QObject::connect(customAct, &QAction::triggered, sub, [cleanedPath, exactColor, effectiveColor, dialogParent]() {
        auto& service = core::FileColorHighlightService::instance();
        const QColor initial = exactColor.isValid()
                                   ? exactColor
                                   : (effectiveColor.isValid() ? effectiveColor : QColor(59, 130, 246));
        QColorDialog dlg(initial, dialogParent);
        dlg.setWindowTitle(QObject::tr("Choose Highlight Color"));
        dlg.setOption(QColorDialog::DontUseNativeDialog, true);
        QObject::connect(&dlg, &QColorDialog::currentColorChanged, &dlg,
                         [cleanedPath](const QColor& liveColor) {
                             if (liveColor.isValid()) {
                                 core::FileColorHighlightService::instance().previewColor(cleanedPath, liveColor);
                             }
                         });
        if (dlg.exec() == QDialog::Accepted && dlg.selectedColor().isValid()) {
            service.setColor(cleanedPath, dlg.selectedColor(), true);
        } else {
            service.restorePreviewColor(cleanedPath, exactColor);
        }
    });

    QAction* clearAct = sub->addAction(QObject::tr("Clear Color"));
    clearAct->setObjectName(QStringLiteral("highlightClearColorAction"));
    clearAct->setEnabled(exactColor.isValid());
    QObject::connect(clearAct, &QAction::triggered, sub, [cleanedPath]() {
        core::FileColorHighlightService::instance().clearColor(cleanedPath, true);
    });

    sub->addSeparator();

    QAction* manageAct = sub->addAction(QObject::tr("Manage Highlight Colors..."));
    manageAct->setObjectName(QStringLiteral("highlightManageColorsAction"));
    QObject::connect(manageAct, &QAction::triggered, sub, [dialogParent, openConfigFileCb]() {
        FileColorHighlightManageDialog dlg(dialogParent, openConfigFileCb);
        dlg.exec();
    });

    return sub;
}

FileColorHighlightManageDialog::FileColorHighlightManageDialog(
    QWidget* parent, std::function<void(const QString&)> openConfigFileCb)
    : QDialog(parent),
      m_openConfigFileCb(std::move(openConfigFileCb)) {
    setObjectName(QStringLiteral("FileColorHighlightManageDialog"));
    setWindowTitle(tr("Manage Highlight Colors"));

    const QFont uiF = core::ThemeManager::uiFont();
    const QFontMetrics fm(uiF);
    const int minW = (std::max)(460, fm.horizontalAdvance(QStringLiteral("X")) * 54);
    const int minH = (std::max)(320, fm.height() * 18);
    if (QScreen* scr = screen()) {
        const QRect avail = scr->availableGeometry();
        resize((std::min)(minW + 80, avail.width() - 40), (std::min)(minH + 60, avail.height() - 40));
    } else {
        resize(minW + 80, minH + 60);
    }

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(8);

    auto* subtitle = new QLabel(
        tr("Per-project file and folder highlight rules (exact file colors override parent folders)."),
        this);
    subtitle->setWordWrap(true);
    root->addWidget(subtitle);

    m_table = new RulesEmptyTableWidget(this);
    m_table->setObjectName(QStringLiteral("highlightRulesTable"));
    m_table->setAccessibleName(tr("Highlight color rules table"));
    m_table->setHorizontalHeaderLabels({tr("Relative Path"), tr("Color")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    root->addWidget(m_table, 1);

    auto* actionsRow = new QHBoxLayout();
    actionsRow->setSpacing(6);

    m_removeBtn = new QPushButton(tr("Remove Selected"), this);
    m_removeBtn->setObjectName(QStringLiteral("highlightRemoveRuleBtn"));
    m_removeBtn->setAccessibleName(tr("Remove selected highlight color rule"));
    actionsRow->addWidget(m_removeBtn);

    m_resetAllBtn = new QPushButton(tr("Reset All..."), this);
    m_resetAllBtn->setObjectName(QStringLiteral("highlightResetAllBtn"));
    m_resetAllBtn->setAccessibleName(tr("Reset all highlight color rules for this project"));
    actionsRow->addWidget(m_resetAllBtn);

    actionsRow->addStretch(1);

    m_openConfigBtn = new QPushButton(tr("Open Config File"), this);
    m_openConfigBtn->setObjectName(QStringLiteral("highlightOpenConfigBtn"));
    m_openConfigBtn->setAccessibleName(tr("Open project highlight colors JSON config file"));
    actionsRow->addWidget(m_openConfigBtn);

    root->addLayout(actionsRow);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::accept);
    root->addWidget(buttonBox);

    connect(m_table, &QTableWidget::itemSelectionChanged, this, &FileColorHighlightManageDialog::updateButtonStates);
    connect(m_removeBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_table ? m_table->currentRow() : -1;
        if (row < 0) return;
        const QTableWidgetItem* pathItem = m_table->item(row, 0);
        if (!pathItem) return;
        core::FileColorHighlightService::instance().clearColor(pathItem->text(), true);
    });
    connect(m_resetAllBtn, &QPushButton::clicked, this, [this]() {
        QMessageBox box(QMessageBox::Question, tr("Reset Highlight Colors"),
                        tr("Clear all file and folder highlight colors for this project?"),
                        QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() == QMessageBox::Yes) {
            core::FileColorHighlightService::instance().resetAll(true);
        }
    });
    connect(m_openConfigBtn, &QPushButton::clicked, this, [this]() {
        auto& svc = core::FileColorHighlightService::instance();
        const QString cfgPath = svc.configFilePath();
        if (cfgPath.isEmpty()) return;
        (void)svc.saveToDisk();
        if (m_openConfigFileCb) {
            m_openConfigFileCb(cfgPath);
            accept();
        } else {
            QDesktopServices::openUrl(QUrl::fromLocalFile(cfgPath));
        }
    });

    connect(&core::FileColorHighlightService::instance(),
            &core::FileColorHighlightService::colorsChanged,
            this, &FileColorHighlightManageDialog::populateTable);
    connect(&core::managers::ThemeManager::instance(),
            &core::managers::ThemeManager::themeModeChanged,
            this, [this](bool) {
                applyTheme();
                populateTable();
            });

    applyTheme();
    populateTable();
}

void FileColorHighlightManageDialog::applyTheme() {
    const auto pal = core::ThemeManager::activePalette();
    setFont(core::ThemeManager::uiFont());
    setStyleSheet(QStringLiteral(
        "QDialog#FileColorHighlightManageDialog { background-color: %1; color: %2; }"
        "QDialog#FileColorHighlightManageDialog QTableWidget#highlightRulesTable { "
        "  background-color: %3; color: %2; border: 1px solid %4; gridline-color: %4; }"
        "QDialog#FileColorHighlightManageDialog QHeaderView::section { "
        "  background-color: %5; color: %2; border: none; border-bottom: 1px solid %4; padding: 4px 8px; }")
                      .arg(pal.surfaceHex, pal.textHex, pal.canvasHex, pal.borderHex, pal.headerHex));
}

void FileColorHighlightManageDialog::populateTable() {
    if (!m_table) return;
    const auto rules = core::FileColorHighlightService::instance().allRules();
    const int swatchPx = (std::max)(12, QFontMetrics(core::ThemeManager::uiFont()).height() - 2);
    m_table->setRowCount(0);
    for (auto it = rules.constBegin(); it != rules.constEnd(); ++it) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto* pathItem = new QTableWidgetItem(it.key());
        pathItem->setToolTip(it.key());
        auto* colorItem = new QTableWidgetItem(makeHighlightSwatchIcon(it.value(), swatchPx),
                                               it.value().name(QColor::HexRgb));
        colorItem->setToolTip(it.value().name(QColor::HexRgb));
        m_table->setItem(row, 0, pathItem);
        m_table->setItem(row, 1, colorItem);
    }
    updateButtonStates();
}

void FileColorHighlightManageDialog::updateButtonStates() {
    const bool hasRows = m_table && m_table->rowCount() > 0;
    const bool hasSel = m_table && m_table->currentRow() >= 0;
    if (m_removeBtn) m_removeBtn->setEnabled(hasSel);
    if (m_resetAllBtn) m_resetAllBtn->setEnabled(hasRows);
    if (m_openConfigBtn) {
        m_openConfigBtn->setEnabled(!core::FileColorHighlightService::instance().configFilePath().isEmpty());
    }
}

}  // namespace gridlock::ui
