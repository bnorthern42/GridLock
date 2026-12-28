/**
 * @file KeySequenceRecorder.cpp
 * @brief Implementation of arbitrary-depth KeySequenceRecorder with modifier-only release capture
 *        and safe suspension of ShortcutManager and the unified KeySequenceDispatcher.
 */

#include "KeySequenceRecorder.hpp"

#include "../../input/KeySequenceDispatcher.hpp"
#include "../../mainwindow/MainWindow.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

using core::keybindings::KeySequence;
using core::keybindings::KeyStroke;

Qt::KeyboardModifier modifierForQtKey(int key) noexcept {
  switch (key) {
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Alt: return Qt::AltModifier;
    case Qt::Key_Meta: return Qt::MetaModifier;
    default: return Qt::NoModifier;
  }
}

bool isModifierKey(int key) noexcept {
  return modifierForQtKey(key) != Qt::NoModifier || key == Qt::Key_AltGr;
}

QString formatModifierLabel(Qt::KeyboardModifiers mods) {
  const KeyStroke ks{Qt::Key_unknown, KeyStroke::normalizeModifiers(mods), true};
  return ks.toDisplayString(true);
}

}  // namespace

KeySequenceRecorder::KeySequenceRecorder(QWidget* parent) : QFrame(parent) {
  setObjectName(QStringLiteral("keySequenceRecorder"));
  setAccessibleName(tr("Key sequence recorder"));
  setProperty("gridlock_key_capture", true);
  setFrameShape(QFrame::NoFrame);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(6);

  const QFontMetrics uiFm(core::ThemeManager::uiFont());
  m_captureArea = new QFrame(this);
  m_captureArea->setObjectName(QStringLiteral("keySequenceCaptureArea"));
  m_captureArea->setAccessibleName(tr("Key sequence capture box"));
  m_captureArea->setProperty("gridlock_key_capture", true);
  m_captureArea->setFocusPolicy(Qt::StrongFocus);
  m_captureArea->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  m_captureArea->setMinimumHeight((std::max)(38, uiFm.height() + 20));
  m_captureArea->installEventFilter(this);

  m_chipsLayout = new QHBoxLayout(m_captureArea);
  m_chipsLayout->setContentsMargins(10, 6, 10, 6);
  m_chipsLayout->setSpacing(6);

  root->addWidget(m_captureArea);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("keySeqRecorderStatusLabel"));
  m_statusLabel->setWordWrap(true);
  m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  root->addWidget(m_statusLabel);

  auto* btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 0, 0, 0);
  btnRow->setSpacing(6);

  m_toggleBtn = new QPushButton(tr("Record"), this);
  m_toggleBtn->setObjectName(QStringLiteral("keySeqRecorderToggleBtn"));
  m_toggleBtn->setAccessibleName(tr("Start or finish key sequence recording"));
  m_toggleBtn->setAutoDefault(false);
  connect(m_toggleBtn, &QPushButton::clicked, this, [this]() {
    if (m_recording) finishRecording();
    else startRecording();
  });
  btnRow->addWidget(m_toggleBtn);

  m_backspaceBtn = new QPushButton(tr("Backspace"), this);
  m_backspaceBtn->setObjectName(QStringLiteral("keySeqRecorderBackspaceBtn"));
  m_backspaceBtn->setAccessibleName(tr("Remove last recorded keystroke"));
  m_backspaceBtn->setToolTip(tr("Remove the last stroke from the recorded sequence"));
  m_backspaceBtn->setAutoDefault(false);
  connect(m_backspaceBtn, &QPushButton::clicked, this, &KeySequenceRecorder::removeLastStroke);
  btnRow->addWidget(m_backspaceBtn);

  m_clearBtn = new QPushButton(tr("Clear"), this);
  m_clearBtn->setObjectName(QStringLiteral("keySeqRecorderClearBtn"));
  m_clearBtn->setAccessibleName(tr("Clear recorded key sequence"));
  m_clearBtn->setAutoDefault(false);
  connect(m_clearBtn, &QPushButton::clicked, this, &KeySequenceRecorder::clearSequence);
  btnRow->addWidget(m_clearBtn);

  m_recordEscBtn = new QPushButton(tr("Record Esc"), this);
  m_recordEscBtn->setObjectName(QStringLiteral("keySeqRecorderEscBtn"));
  m_recordEscBtn->setAccessibleName(tr("Explicitly append Escape key to sequence"));
  m_recordEscBtn->setToolTip(tr("Pressing Esc cancels recording; use this button to explicitly include Esc in a sequence"));
  m_recordEscBtn->setAutoDefault(false);
  connect(m_recordEscBtn, &QPushButton::clicked, this, [this]() {
    const KeyStroke escStroke{Qt::Key_Escape, Qt::NoModifier, false};
    if (m_singleStrokeOnly) m_sequence.clear();
    m_sequence.push_back(escStroke);
    rebuildChips();
    updateButtonsAndStatus();
    emit sequenceChanged(m_sequence);
    if (m_recording && m_captureArea) m_captureArea->setFocus();
  });
  btnRow->addWidget(m_recordEscBtn);

  m_cancelBtn = new QPushButton(tr("Cancel Recording"), this);
  m_cancelBtn->setObjectName(QStringLiteral("keySeqRecorderCancelBtn"));
  m_cancelBtn->setAccessibleName(tr("Cancel active key sequence recording"));
  m_cancelBtn->setAutoDefault(false);
  connect(m_cancelBtn, &QPushButton::clicked, this, &KeySequenceRecorder::cancelRecording);
  btnRow->addWidget(m_cancelBtn);

  btnRow->addStretch(1);
  root->addLayout(btnRow);

  reloadStyle();
  rebuildChips();
  updateButtonsAndStatus();
}

KeySequenceRecorder::~KeySequenceRecorder() {
  restoreHostDispatchers();
}

void KeySequenceRecorder::setSequence(const KeySequence& seq) {
  m_sequence = seq;
  rebuildChips();
  updateButtonsAndStatus();
  emit sequenceChanged(m_sequence);
}

void KeySequenceRecorder::setCaseSensitive(bool caseSensitive) {
  if (m_caseSensitive == caseSensitive) return;
  m_caseSensitive = caseSensitive;
  rebuildChips();
}

void KeySequenceRecorder::setAllowModifierOnly(bool allowModifierOnly) {
  m_allowModifierOnly = allowModifierOnly;
  updateButtonsAndStatus();
}

void KeySequenceRecorder::setSingleStrokeOnly(bool singleStrokeOnly) {
  m_singleStrokeOnly = singleStrokeOnly;
  updateButtonsAndStatus();
}

void KeySequenceRecorder::setDispatcher(KeySequenceDispatcher* dispatcher) {
  m_explicitDispatcher = dispatcher;
}

void KeySequenceRecorder::pauseHostDispatchers() {
  m_pausedDispatchers.clear();
  // Capture each dispatcher's explicit pause state BEFORE suspending ShortcutManager,
  // because KeySequenceDispatcher::isPaused() also reflects ShortcutManager::isCaptureSuspended().
  auto trackAndPause = [this](KeySequenceDispatcher* disp) {
    if (!disp) return;
    for (const auto& entry : m_pausedDispatchers) {
      if (entry.first == disp) return;
    }
    const bool prevPaused = disp->isPaused();
    disp->setPaused(true);
    m_pausedDispatchers.emplace_back(QPointer<KeySequenceDispatcher>(disp), prevPaused);
  };
  if (m_explicitDispatcher) {
    trackAndPause(m_explicitDispatcher.data());
  }
  if (qApp) {
    for (QWidget* w : qApp->topLevelWidgets()) {
      if (auto* mw = qobject_cast<MainWindow*>(w)) {
        trackAndPause(mw->keySequenceDispatcher());
      }
      for (KeySequenceDispatcher* childDisp : w->findChildren<KeySequenceDispatcher*>()) {
        trackAndPause(childDisp);
      }
    }
  }
  if (!m_shortcutSuspend.has_value()) {
    m_shortcutSuspend.emplace();
  }
}

void KeySequenceRecorder::restoreHostDispatchers() {
  for (const auto& [dispPtr, prevPaused] : m_pausedDispatchers) {
    if (dispPtr) {
      dispPtr->setPaused(prevPaused);
    }
  }
  m_pausedDispatchers.clear();
  m_shortcutSuspend.reset();
}

void KeySequenceRecorder::startRecording() {
  if (m_recording) {
    if (m_captureArea) m_captureArea->setFocus();
    return;
  }
  m_backupBeforeRecording = m_sequence;
  m_pendingModChord = Qt::NoModifier;
  m_modChordTainted = false;
  m_recording = true;
  pauseHostDispatchers();
  updateButtonsAndStatus();
  reloadStyle();
  if (m_captureArea) m_captureArea->setFocus(Qt::OtherFocusReason);
  emit recordingStateChanged(true);
}

void KeySequenceRecorder::finishRecording() {
  if (!m_recording) return;
  m_recording = false;
  m_pendingModChord = Qt::NoModifier;
  m_modChordTainted = false;
  restoreHostDispatchers();
  updateButtonsAndStatus();
  reloadStyle();
  emit recordingStateChanged(false);
  emit recordingFinished(m_sequence);
}

void KeySequenceRecorder::cancelRecording() {
  if (!m_recording) return;
  m_recording = false;
  m_pendingModChord = Qt::NoModifier;
  m_modChordTainted = false;
  restoreHostDispatchers();
  m_sequence = m_backupBeforeRecording;
  rebuildChips();
  updateButtonsAndStatus();
  reloadStyle();
  emit sequenceChanged(m_sequence);
  emit recordingStateChanged(false);
  emit recordingCancelled();
}

void KeySequenceRecorder::clearSequence() {
  m_pendingModChord = Qt::NoModifier;
  m_modChordTainted = false;
  if (m_sequence.empty()) return;
  m_sequence.clear();
  rebuildChips();
  updateButtonsAndStatus();
  emit sequenceChanged(m_sequence);
  if (m_recording && m_captureArea) m_captureArea->setFocus();
}

void KeySequenceRecorder::removeLastStroke() {
  if (m_sequence.empty()) return;
  m_sequence.pop_back();
  rebuildChips();
  updateButtonsAndStatus();
  emit sequenceChanged(m_sequence);
  if (m_recording && m_captureArea) m_captureArea->setFocus();
}

bool KeySequenceRecorder::processKeyEvent(QKeyEvent* event) {
  if (!event) return false;
  if (!m_recording) startRecording();
  if (event->type() == QEvent::KeyPress) return handleKeyPress(event);
  if (event->type() == QEvent::KeyRelease) return handleKeyRelease(event);
  return false;
}

bool KeySequenceRecorder::handleKeyPress(QKeyEvent* event) {
  if (!event || !m_recording) return false;
  if (event->isAutoRepeat()) {
    event->accept();
    return true;
  }

  const int key = event->key();
  const Qt::KeyboardModifiers mods = KeyStroke::normalizeModifiers(event->modifiers());

  if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
    event->accept();
    cancelRecording();
    return true;
  }

  if (key == Qt::Key_Backspace && mods == Qt::NoModifier) {
    event->accept();
    removeLastStroke();
    return true;
  }

  if (isModifierKey(key)) {
    const Qt::KeyboardModifier bit = modifierForQtKey(key);
    const Qt::KeyboardModifiers combined = KeyStroke::normalizeModifiers(mods | bit);
    if (m_pendingModChord == Qt::NoModifier) {
      m_modChordTainted = false;
    }
    m_pendingModChord = KeyStroke::normalizeModifiers(m_pendingModChord | combined);
    if (m_statusLabel) {
      if (m_allowModifierOnly) {
        m_statusLabel->setText(
            tr("Holding %1 (release to record modifier-only leader, or press another key)...")
                .arg(formatModifierLabel(m_pendingModChord)));
      } else {
        m_statusLabel->setText(
            tr("Holding %1 (press a key; modifier-only leaders are disabled)...")
                .arg(formatModifierLabel(m_pendingModChord)));
      }
    }
    event->accept();
    return true;
  }

  // Non-modifier key pressed: taint any armed modifier-only chord and record the stroke.
  if (m_pendingModChord != Qt::NoModifier) {
    m_modChordTainted = true;
  }

  const KeyStroke stroke = KeyStroke::fromQtKeyEvent(event, false);
  if (!stroke.isValid()) {
    event->accept();
    return true;
  }

  if (m_singleStrokeOnly) {
    m_sequence.clear();
  }
  m_sequence.push_back(stroke);
  rebuildChips();
  updateButtonsAndStatus();
  emit sequenceChanged(m_sequence);
  event->accept();
  return true;
}

bool KeySequenceRecorder::handleKeyRelease(QKeyEvent* event) {
  if (!event || !m_recording) return false;
  const int key = event->key();
  if (!isModifierKey(key)) return false;

  const Qt::KeyboardModifier releasedBit = modifierForQtKey(key);
  const Qt::KeyboardModifiers remaining =
      KeyStroke::normalizeModifiers(event->modifiers() & ~releasedBit);
  if (remaining != Qt::NoModifier) {
    event->accept();
    return true;
  }

  const Qt::KeyboardModifiers candidate = m_pendingModChord;
  const bool tainted = m_modChordTainted;
  m_pendingModChord = Qt::NoModifier;
  m_modChordTainted = false;

  if (candidate != Qt::NoModifier && !tainted && m_allowModifierOnly) {
    const KeyStroke modStroke{Qt::Key_unknown, candidate, true};
    if (m_singleStrokeOnly) {
      m_sequence.clear();
    }
    m_sequence.push_back(modStroke);
    rebuildChips();
    updateButtonsAndStatus();
    emit sequenceChanged(m_sequence);
  } else {
    updateButtonsAndStatus();
  }
  event->accept();
  return true;
}

bool KeySequenceRecorder::event(QEvent* ev) {
  if (m_recording && ev && ev->type() == QEvent::ShortcutOverride) {
    ev->accept();
    return true;
  }
  return QFrame::event(ev);
}

bool KeySequenceRecorder::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_captureArea && event) {
    if (event->type() == QEvent::MouseButtonPress && !m_recording) {
      startRecording();
      return true;
    }
    if (m_recording) {
      if (event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
      }
      if (event->type() == QEvent::KeyPress) {
        return handleKeyPress(static_cast<QKeyEvent*>(event));
      }
      if (event->type() == QEvent::KeyRelease) {
        return handleKeyRelease(static_cast<QKeyEvent*>(event));
      }
    }
  }
  return QFrame::eventFilter(watched, event);
}

void KeySequenceRecorder::hideEvent(QHideEvent* event) {
  if (m_recording) {
    m_recording = false;
    m_pendingModChord = Qt::NoModifier;
    m_modChordTainted = false;
    restoreHostDispatchers();
    updateButtonsAndStatus();
    emit recordingStateChanged(false);
  }
  QFrame::hideEvent(event);
}

void KeySequenceRecorder::rebuildChips() {
  if (!m_chipsLayout) return;
  while (QLayoutItem* item = m_chipsLayout->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }

  const auto pal = core::ThemeManager::activePalette();
  const QFont monoF = core::ThemeManager::codeFont();
  const QString uiPt = QString::number(core::ThemeManager::uiFont().pointSizeF(), 'g', 4);

  if (m_sequence.empty()) {
    auto* emptyLbl = new QLabel(
        m_recording ? tr("Listening... press keys (or release Ctrl+Alt for modifier leader)")
                    : tr("No keys recorded yet. Click Record or click here to capture."),
        m_captureArea);
    emptyLbl->setObjectName(QStringLiteral("keySeqRecorderEmptyLabel"));
    emptyLbl->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                                .arg(pal.mutedTextHex));
    m_chipsLayout->addWidget(emptyLbl);
    m_chipsLayout->addStretch(1);
    return;
  }

  const QString chipCss = QStringLiteral(
      "background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; "
      "padding: 3px 8px; font-weight: 600; font-size: %4pt;")
                              .arg(pal.surfaceHex, pal.accentHex, pal.borderHex, uiPt);
  const QString arrowCss = QStringLiteral("color: %1; background: transparent; border: none; font-weight: 600;")
                               .arg(pal.mutedTextHex);
  const int chipMinH = (std::max)(22, QFontMetrics(core::ThemeManager::uiFont()).height() + 8);

  for (size_t i = 0; i < m_sequence.size(); ++i) {
    if (i > 0) {
      auto* arrow = new QLabel(QStringLiteral("->"), m_captureArea);
      arrow->setStyleSheet(arrowCss);
      m_chipsLayout->addWidget(arrow);
    }
    auto* chip = new QLabel(m_sequence[i].toDisplayString(m_caseSensitive), m_captureArea);
    chip->setObjectName(QStringLiteral("keySeqRecorderChip_%1").arg(i));
    chip->setFont(monoF);
    chip->setMinimumHeight(chipMinH);
    chip->setAlignment(Qt::AlignCenter);
    chip->setStyleSheet(chipCss);
    m_chipsLayout->addWidget(chip);
  }
  m_chipsLayout->addStretch(1);
  if (m_captureArea) m_captureArea->updateGeometry();
  updateGeometry();
}

void KeySequenceRecorder::updateButtonsAndStatus() {
  if (m_toggleBtn) {
    m_toggleBtn->setText(m_recording ? tr("Finish Recording") : tr("Record"));
  }
  if (m_backspaceBtn) m_backspaceBtn->setEnabled(!m_sequence.empty());
  if (m_clearBtn) m_clearBtn->setEnabled(!m_sequence.empty());
  if (m_cancelBtn) m_cancelBtn->setVisible(m_recording);

  if (m_statusLabel) {
    if (m_recording) {
      m_statusLabel->setText(
          m_singleStrokeOnly
              ? tr("Recording: press a key (Esc cancels; Backspace removes; Finish Recording accepts).")
              : tr("Recording (%1 stroke(s)): press next key, Backspace to undo, Esc to cancel, or Finish Recording.")
                    .arg(m_sequence.size()));
    } else if (m_sequence.empty()) {
      m_statusLabel->setText(tr("Click Record to capture arbitrary-depth key sequences or modifier-only leaders."));
    } else {
      m_statusLabel->setText(
          tr("Captured %1 stroke(s). Click Record to append more or Clear to start over.")
              .arg(m_sequence.size()));
    }
  }
}

void KeySequenceRecorder::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QString borderCol = m_recording ? pal.accentHex : pal.borderHex;
  const QString areaCss = QStringLiteral(
      "QFrame#keySequenceCaptureArea { background-color: %1; border: 1.5px solid %2; border-radius: 5px; }"
      "QFrame#keySequenceCaptureArea:focus { border: 1.5px solid %3; }")
                              .arg(pal.canvasHex, borderCol, pal.accentHex);
  if (m_captureArea) m_captureArea->setStyleSheet(areaCss);
  if (m_statusLabel) {
    m_statusLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                                     .arg(pal.mutedTextHex));
  }
  rebuildChips();
}

}  // namespace gridlock::ui
