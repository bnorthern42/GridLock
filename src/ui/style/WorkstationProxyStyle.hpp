/**
 * @file WorkstationProxyStyle.hpp
 * @brief Custom QProxyStyle painting HiDPI vector QCheckBox and QRadioButton indicators.
 *
 * Renders crisp 15x15 anti-aliased vector checkboxes (unchecked neutral border,
 * hover highlight, 2px keyboard focus ring, checked checkmark, indeterminate dash,
 * and disabled 0.5 contrast) and circular radio buttons sourced from ThemeManager,
 * independent of QtSvg availability.
 */

#pragma once

#include <QProxyStyle>

namespace gridlock::ui {

/**
 * @class WorkstationProxyStyle
 * @brief Application proxy style providing theme-aware vector indicators and spacing metrics.
 */
class WorkstationProxyStyle : public QProxyStyle {
  Q_OBJECT

 public:
  explicit WorkstationProxyStyle(QStyle *baseStyle = nullptr);
  ~WorkstationProxyStyle() override = default;

  /** @brief Ensures `WorkstationProxyStyle` is installed as the active `QApplication` base style. */
  static void ensureInstalled();

  /** @brief Returns true if `WorkstationProxyStyle` is currently alive as the `QApplication` base style. */
  [[nodiscard]] static bool isInstalled();

  int pixelMetric(PixelMetric metric,
                  const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr) const override;

  int styleHint(StyleHint hint,
                const QStyleOption *option = nullptr,
                const QWidget *widget = nullptr,
                QStyleHintReturn *returnData = nullptr) const override;

  void drawPrimitive(PrimitiveElement element,
                     const QStyleOption *option,
                     QPainter *painter,
                     const QWidget *widget = nullptr) const override;

  QSize sizeFromContents(ContentsType type,
                         const QStyleOption *option,
                         const QSize &size,
                         const QWidget *widget = nullptr) const override;

  void polish(QWidget *widget) override;

 protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
};

}  // namespace gridlock::ui
