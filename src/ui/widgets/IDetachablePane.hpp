/**
 * @file IDetachablePane.hpp
 * @brief Lightweight non-QObject virtual contract for detachable and movable UI tool panes.
 */

#pragma once

#include <QSize>
#include <QString>
#include <QtGlobal>

namespace gridlock::ui {

/**
 * @class IDetachablePane
 * @brief Optional mixin implemented by tool/dock panes hosted inside DetachablePaneHost to
 *        supply stable identity, preferred floating dimensions, detach callbacks, and live
 *        theme refresh notifications without requiring QObject multiple inheritance.
 */
class IDetachablePane {
 public:
  virtual ~IDetachablePane() = default;

  /** @brief Canonical dotted pane identifier (for example "memory.view" or "git.inspector"). */
  [[nodiscard]] virtual QString paneId() const = 0;

  /** @brief User-facing display title for headers, window titles, and accessibility labels. */
  [[nodiscard]] virtual QString paneTitle() const = 0;

  /** @brief Invoked whenever the pane transitions between docked and floating states. */
  virtual void onDetachedChanged(bool detached) { Q_UNUSED(detached); }

  /** @brief Invoked on live ThemeManager theme or polarity changes after host chrome updates. */
  virtual void onThemeChanged() {}

  /** @brief Default floating window size before clamping to available screen geometry. */
  [[nodiscard]] virtual QSize preferredFloatingSize() const { return QSize(720, 480); }
};

}  // namespace gridlock::ui
