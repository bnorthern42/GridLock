/**
 * @file EditorBreadcrumbBar.hpp
 * @brief Interactive clickable file-path and symbol-scope breadcrumb bar above EditorTabManager.
 */

#pragma once

#include <functional>

#include <QHBoxLayout>
#include <QMenu>
#include <QString>
#include <QStringList>
#include <QToolButton>
#include <QVector>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class EditorBreadcrumbBar
 * @brief Clickable workspace path + symbol scope breadcrumb strip with quick-jump popup menus.
 */
class EditorBreadcrumbBar : public QWidget {
  Q_OBJECT

 public:
  /** @brief Constructs the breadcrumb bar widget. */
  explicit EditorBreadcrumbBar(QWidget* parent = nullptr);

  /** @brief Updates displayed path and symbol segments from the active editor context. */
  void setContext(const QString& workspaceRoot,
                  const QString& filePath,
                  const QString& scopeBreadcrumb,
                  const QString& bufferText,
                  bool largeFileMode = false);

  /** @brief Updates displayed path and symbol segments with a lazy buffer-text fetcher. */
  void setContext(const QString& workspaceRoot,
                  const QString& filePath,
                  const QString& scopeBreadcrumb,
                  std::function<QString()> bufferTextProvider,
                  bool largeFileMode = false);

  /** @brief Optional symbol item contributed by an ABI v2.2 plugin outline provider. */
  struct CustomOutlineSymbol {
    QString label;
    QString kind;
    int lineOneBased = 1;
  };

  /** @brief Installs or clears plugin-provided outline symbols for the symbol dropdown menu. */
  void setCustomOutlineSymbols(QVector<CustomOutlineSymbol> symbols);

  /** @brief Refreshes `ThemeManager::uiFont()` and `activePalette()` chrome styling. */
  void reloadStyle();

  /** @brief Returns the currently rendered breadcrumb segment labels (excluding separators). */
  QStringList segmentTexts() const;

  static constexpr int kDefaultMaxPopupItems = 20;

  /** @brief Builds a sibling-files popup menu for @p dirPath (exposed for UI testing). */
  QMenu* createSiblingFilesMenuForTesting(const QString& dirPath,
                                          QWidget* parent = nullptr,
                                          int maxItems = kDefaultMaxPopupItems);

  /** @brief Builds a symbol-jump popup menu for the active file buffer (exposed for UI testing). */
  QMenu* createSymbolMenuForTesting(QWidget* parent = nullptr,
                                    int maxItems = kDefaultMaxPopupItems);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 signals:
  /** @brief Emitted when the user picks a sibling file from a path-segment menu. */
  void openFileRequested(const QString& absPath);

  /** @brief Emitted when the user picks a symbol from a symbol-segment menu. */
  void jumpToLineRequested(int oneBasedLine);

  /** @brief Emitted when the user selects the Quick Open overflow action from a truncated sibling-files menu. */
  void quickOpenRequested();

  /** @brief Emitted when the user selects the Go to Symbol overflow action from a truncated symbol menu. */
  void goToSymbolRequested();

 protected:
  void changeEvent(QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  enum class SegmentKind : uint8_t { Directory = 0, Symbol = 1 };

  int computeBarHeight() const;
  int computeCollapsedDirectoryCount(const QStringList& dirNames,
                                     const QString& fileName,
                                     const QStringList& symbolNames) const;
  void rebuildSegments();
  void addSegmentButton(const QString& label,
                        const QString& fullTarget,
                        const QString& tooltipText,
                        SegmentKind kind);

  QString m_workspaceRoot;
  QString m_filePath;
  QString m_scopeBreadcrumb;
  QString m_bufferText;
  std::function<QString()> m_bufferTextProvider;
  bool m_largeFileMode = false;
  int m_collapsedDirCount = 0;
  QHBoxLayout* m_layout = nullptr;
  QStringList m_segmentTexts;
  QVector<CustomOutlineSymbol> m_customOutlineSymbols;
};

}  // namespace gridlock::ui
