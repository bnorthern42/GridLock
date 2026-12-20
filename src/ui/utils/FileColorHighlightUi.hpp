/**
 * @file FileColorHighlightUi.hpp
 * @brief Shared UI helpers for file/folder color highlighting: tinted editor tabs,
 *        context-menu builder with live custom color preview, and rules management dialog.
 */

#pragma once

#include <functional>

#include <QColor>
#include <QDialog>
#include <QIcon>
#include <QString>
#include <QTabBar>
#include <QTabWidget>

class QMenu;
class QPushButton;
class QTableWidget;

namespace gridlock::ui {

/**
 * @class TintedEditorTabBar
 * @brief QTabBar subclass that overlays a subtle highlight tint on tabs matching FileColorHighlightService.
 */
class TintedEditorTabBar : public QTabBar {
    Q_OBJECT

public:
    explicit TintedEditorTabBar(QWidget* parent = nullptr);

    /// @brief Sets the callback used to resolve a tab index to its file path.
    void setTabPathResolver(std::function<QString(int)> resolver);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::function<QString(int)> m_tabPathResolver;
};

/**
 * @class TintedEditorTabWidget
 * @brief QTabWidget using TintedEditorTabBar and repainting automatically when highlight colors change.
 */
class TintedEditorTabWidget : public QTabWidget {
    Q_OBJECT

public:
    explicit TintedEditorTabWidget(QWidget* parent = nullptr);
};

/**
 * @class FileColorHighlightManageDialog
 * @brief Dialog listing per-project highlight rules with remove, reset-all, and open-config actions.
 */
class FileColorHighlightManageDialog : public QDialog {
    Q_OBJECT

public:
    explicit FileColorHighlightManageDialog(QWidget* parent = nullptr,
                                            std::function<void(const QString&)> openConfigFileCb = {});

private:
    void populateTable();
    void applyTheme();
    void updateButtonStates();

    QTableWidget* m_table = nullptr;
    QPushButton* m_removeBtn = nullptr;
    QPushButton* m_resetAllBtn = nullptr;
    QPushButton* m_openConfigBtn = nullptr;
    std::function<void(const QString&)> m_openConfigFileCb;
};

/**
 * @brief Creates a rounded square swatch icon for a given color.
 */
QIcon makeHighlightSwatchIcon(const QColor& color, int sizePx = 14);

/**
 * @brief Appends a "Highlight Color" submenu to `parentMenu` when the feature is enabled.
 *
 * Does nothing when FileColorHighlightService::instance().isEnabled() is false.
 */
QMenu* populateHighlightColorMenu(QMenu* parentMenu, const QString& targetPath, QWidget* dialogParent,
                                  std::function<void(const QString&)> openConfigFileCb = {});

}  // namespace gridlock::ui
