/**
 * @file KeySequenceRecorder.hpp
 * @brief Arbitrary-depth key-sequence recorder widget pausing both ShortcutManager and the
 *        unified KeySequenceDispatcher while active, supporting modifier-only leaders on release.
 */

#pragma once

#include "../../../core/keybindings/KeyStroke.hpp"
#include "../../../core/managers/ShortcutManager.hpp"

#include <QFrame>
#include <QPointer>
#include <QString>
#include <QVector>

#include <optional>
#include <utility>
#include <vector>

class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QPushButton;

namespace gridlock::ui {

class KeySequenceDispatcher;

/**
 * @class KeySequenceRecorder
 * @brief Interactive arbitrary-depth key sequence recorder with live keycap chips.
 *
 * Captures all 8 keybinding types without Qt's 4-key `QKeySequence` limit: single key,
 * modifier chord, modifier-only leader (captured on clean release without intervening key),
 * sequential, modified sequence, multiple modified strokes, mixed sequences, and nested leaders.
 */
class KeySequenceRecorder : public QFrame {
  Q_OBJECT

 public:
  explicit KeySequenceRecorder(QWidget* parent = nullptr);
  ~KeySequenceRecorder() override;

  void setSequence(const core::keybindings::KeySequence& seq);
  [[nodiscard]] const core::keybindings::KeySequence& sequence() const noexcept { return m_sequence; }

  void setCaseSensitive(bool caseSensitive);
  void setAllowModifierOnly(bool allowModifierOnly);
  void setSingleStrokeOnly(bool singleStrokeOnly);
  void setDispatcher(KeySequenceDispatcher* dispatcher);

  [[nodiscard]] bool isRecording() const noexcept { return m_recording; }
  void startRecording();
  void finishRecording();
  void cancelRecording();
  void clearSequence();
  void removeLastStroke();

  /// @brief Feeds a synthetic `QKeyEvent` (`KeyPress` or `KeyRelease`) for deterministic headless tests.
  bool processKeyEvent(QKeyEvent* event);

  void reloadStyle();

  [[nodiscard]] QFrame* captureArea() const noexcept { return m_captureArea; }
  [[nodiscard]] QPushButton* toggleRecordButton() const noexcept { return m_toggleBtn; }
  [[nodiscard]] QPushButton* backspaceButton() const noexcept { return m_backspaceBtn; }
  [[nodiscard]] QPushButton* clearButton() const noexcept { return m_clearBtn; }
  [[nodiscard]] QPushButton* recordEscButton() const noexcept { return m_recordEscBtn; }
  [[nodiscard]] QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
  [[nodiscard]] QLabel* statusLabel() const noexcept { return m_statusLabel; }

 signals:
  void sequenceChanged(const core::keybindings::KeySequence& seq);
  void recordingStateChanged(bool recording);
  void recordingFinished(const core::keybindings::KeySequence& seq);
  void recordingCancelled();

 protected:
  bool event(QEvent* ev) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void hideEvent(QHideEvent* event) override;

 private:
  void pauseHostDispatchers();
  void restoreHostDispatchers();
  void rebuildChips();
  void updateButtonsAndStatus();
  bool handleKeyPress(QKeyEvent* event);
  bool handleKeyRelease(QKeyEvent* event);

  core::keybindings::KeySequence m_sequence;
  core::keybindings::KeySequence m_backupBeforeRecording;
  bool m_caseSensitive = true;
  bool m_allowModifierOnly = true;
  bool m_singleStrokeOnly = false;
  bool m_recording = false;

  Qt::KeyboardModifiers m_pendingModChord = Qt::NoModifier;
  bool m_modChordTainted = false;

  QPointer<KeySequenceDispatcher> m_explicitDispatcher;
  std::vector<std::pair<QPointer<KeySequenceDispatcher>, bool>> m_pausedDispatchers;
  std::optional<core::ShortcutManager::ScopedCaptureSuspend> m_shortcutSuspend;

  QFrame* m_captureArea = nullptr;
  QHBoxLayout* m_chipsLayout = nullptr;
  QLabel* m_statusLabel = nullptr;
  QPushButton* m_toggleBtn = nullptr;
  QPushButton* m_backspaceBtn = nullptr;
  QPushButton* m_clearBtn = nullptr;
  QPushButton* m_recordEscBtn = nullptr;
  QPushButton* m_cancelBtn = nullptr;
};

}  // namespace gridlock::ui
