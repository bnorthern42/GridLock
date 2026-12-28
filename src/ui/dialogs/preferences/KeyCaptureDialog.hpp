/**
 * @file KeyCaptureDialog.hpp
 * @brief Themed interactive key-sequence and chord capture dialog with live conflict detection.
 */

#pragma once

#include "../../../core/managers/ShortcutManager.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QFrame>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>
#include <vector>

namespace gridlock::ui {

/** @brief Describes an existing action whose shortcut collides with a captured key sequence. */
struct KeyCaptureConflict {
  QString actionId;
  QString label;
  QString category;
  QString scope;
};

/**
 * @class KeyCaptureDialog
 * @brief Modal shortcut capture dialog (`>= 420px`) supporting single keys, multi-stroke chords,
 *        live conflict resolution, and automatic `ShortcutManager` capture suspension.
 */
class KeyCaptureDialog : public QDialog {
  Q_OBJECT

 public:
  enum class Resolution {
    None = 0,
    Save = 1,
    ReplaceConflicting = 2,
    KeepBoth = 3,
  };

  using ConflictQueryFn = std::function<QVector<KeyCaptureConflict>(const QKeySequence&)>;

  KeyCaptureDialog(const QString& actionLabel,
                   const QString& actionScope,
                   const QKeySequence& initialSequence,
                   ConflictQueryFn conflictQuery,
                   QWidget* parent = nullptr);

  [[nodiscard]] QKeySequence capturedSequence() const noexcept { return m_sequence; }
  [[nodiscard]] Resolution resolution() const noexcept { return m_resolution; }
  [[nodiscard]] const QVector<KeyCaptureConflict>& conflicts() const noexcept { return m_conflicts; }

  /** @brief Programmatically feeds a key press event (for tests or parent forwarding). */
  void processCapturedKeyEvent(QKeyEvent* event);

  /** @brief Applies a sequence directly and updates live conflict state. */
  void setCapturedSequence(const QKeySequence& sequence);

  /** @brief Formats raw Qt key, modifier flags, and text for diagnosing layout/Wayland/X11 quirks. */
  [[nodiscard]] static QString formatKeyDiagnostic(const QKeyEvent* event);

  /** @brief Re-applies active `ThemeManager` palette styling and `:focus` rings. */
  Q_INVOKABLE void reloadStyle();

 protected:
  bool event(QEvent* ev) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void done(int r) override;

 private:
  void refreshDisplayAndConflicts();
  void handleKeyPressInternal(QKeyEvent* event);

  std::optional<core::ShortcutManager::ScopedCaptureSuspend> m_captureSuspend;
  QString m_actionLabel;
  QString m_actionScope;
  ConflictQueryFn m_conflictQuery;

  std::vector<QKeyCombination> m_strokes;
  QKeySequence m_sequence;
  QVector<KeyCaptureConflict> m_conflicts;
  Resolution m_resolution = Resolution::None;

  QLabel* m_titleLabel = nullptr;
  QFrame* m_captureBox = nullptr;
  QLabel* m_sequenceLabel = nullptr;
  QLabel* m_diagLabel = nullptr;
  QCheckBox* m_chordCheck = nullptr;
  QLabel* m_conflictLabel = nullptr;
  QPushButton* m_clearBtn = nullptr;
  QPushButton* m_saveBtn = nullptr;
  QPushButton* m_replaceBtn = nullptr;
  QPushButton* m_keepBothBtn = nullptr;
  QPushButton* m_cancelBtn = nullptr;
};

}  // namespace gridlock::ui
