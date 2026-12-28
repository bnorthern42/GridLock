/**
 * @file KeyCaptureDialog.cpp
 * @brief Implementation of KeyCaptureDialog interactive key/chord capture and conflict resolution.
 */

#include "KeyCaptureDialog.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QHBoxLayout>
#include <QMetaEnum>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

bool isModifierOnlyKey(int key) {
  return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
         key == Qt::Key_Meta || key == Qt::Key_AltGr || key == Qt::Key_unknown;
}

QKeySequence sequenceFromStrokes(const std::vector<QKeyCombination>& strokes) {
  switch (strokes.size()) {
    case 0: return QKeySequence();
    case 1: return QKeySequence(strokes[0]);
    case 2: return QKeySequence(strokes[0], strokes[1]);
    case 3: return QKeySequence(strokes[0], strokes[1], strokes[2]);
    default: return QKeySequence(strokes[0], strokes[1], strokes[2], strokes[3]);
  }
}

QString formatModifierNames(Qt::KeyboardModifiers mods) {
  QStringList parts;
  if (mods & Qt::ControlModifier) parts << QStringLiteral("Ctrl");
  if (mods & Qt::ShiftModifier) parts << QStringLiteral("Shift");
  if (mods & Qt::AltModifier) parts << QStringLiteral("Alt");
  if (mods & Qt::MetaModifier) parts << QStringLiteral("Meta");
  if (mods & Qt::KeypadModifier) parts << QStringLiteral("Keypad");
  return parts.isEmpty() ? QStringLiteral("None") : parts.join(QLatin1Char('+'));
}

}  // namespace

QString KeyCaptureDialog::formatKeyDiagnostic(const QKeyEvent* event) {
  if (!event) return {};
  const QMetaEnum keyEnum = QMetaEnum::fromType<Qt::Key>();
  const char* keyNameRaw = keyEnum.valueToKey(event->key());
  const QString keyName = keyNameRaw ? QString::fromLatin1(keyNameRaw)
                                     : QStringLiteral("0x%1").arg(event->key(), 0, 16);
  const QString modStr = formatModifierNames(event->modifiers());
  QString textRepr = event->text();
  if (textRepr.isEmpty() || textRepr.at(0).unicode() < 0x20u || textRepr.at(0).unicode() == 0x7Fu) {
    textRepr = QStringLiteral("(non-printable)");
  } else {
    textRepr = QStringLiteral("\"%1\"").arg(textRepr);
  }
  return tr("Key: %1 | Modifiers: %2 | Text: %3").arg(keyName, modStr, textRepr);
}

KeyCaptureDialog::KeyCaptureDialog(const QString& actionLabel,
                                   const QString& actionScope,
                                   const QKeySequence& initialSequence,
                                   ConflictQueryFn conflictQuery,
                                   QWidget* parent)
    : QDialog(parent),
      m_captureSuspend(std::in_place),
      m_actionLabel(actionLabel),
      m_actionScope(actionScope.trimmed().isEmpty() ? QStringLiteral("Global") : actionScope.trimmed()),
      m_conflictQuery(std::move(conflictQuery)),
      m_sequence(initialSequence) {
  setObjectName(QStringLiteral("keyCaptureDialog"));
  setProperty("gridlock_key_capture", true);
  setWindowTitle(tr("Bind Shortcut"));
  setAccessibleName(tr("Bind Shortcut Dialog"));
  setModal(true);
  setMinimumWidth(460);

  for (int i = 0; i < initialSequence.count() && i < 4; ++i) {
    m_strokes.push_back(initialSequence[i]);
  }

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(12);

  m_titleLabel = new QLabel(
      tr("Press a new key combination for <b>%1</b> (Scope: %2)").arg(
          m_actionLabel.toHtmlEscaped(), m_actionScope.toHtmlEscaped()),
      this);
  m_titleLabel->setObjectName(QStringLiteral("keyCaptureTitleLabel"));
  m_titleLabel->setWordWrap(true);
  layout->addWidget(m_titleLabel);

  m_captureBox = new QFrame(this);
  m_captureBox->setObjectName(QStringLiteral("keyCaptureBox"));
  m_captureBox->setProperty("gridlock_key_capture", true);
  m_captureBox->setAccessibleName(tr("Shortcut key capture area"));
  m_captureBox->setFocusPolicy(Qt::StrongFocus);
  m_captureBox->installEventFilter(this);

  auto* boxLay = new QVBoxLayout(m_captureBox);
  boxLay->setContentsMargins(14, 14, 14, 14);
  boxLay->setSpacing(4);

  m_sequenceLabel = new QLabel(this);
  m_sequenceLabel->setObjectName(QStringLiteral("keyCaptureSequenceLabel"));
  m_sequenceLabel->setAlignment(Qt::AlignCenter);
  boxLay->addWidget(m_sequenceLabel);

  m_diagLabel = new QLabel(tr("Press Escape to cancel, Backspace to clear."), this);
  m_diagLabel->setObjectName(QStringLiteral("keyCaptureDiagLabel"));
  m_diagLabel->setAlignment(Qt::AlignCenter);
  m_diagLabel->setWordWrap(true);
  boxLay->addWidget(m_diagLabel);

  layout->addWidget(m_captureBox);

  m_chordCheck = new QCheckBox(tr("Append multi-key chord strokes (up to 4 strokes, e.g. Ctrl+W, H)"), this);
  m_chordCheck->setObjectName(QStringLiteral("keyCaptureChordCheck"));
  m_chordCheck->setAccessibleName(tr("Append multi-key chord strokes"));
  m_chordCheck->setToolTip(tr("When checked, each key press appends another stroke to the chord until you click Clear or Save."));
  layout->addWidget(m_chordCheck);

  m_conflictLabel = new QLabel(this);
  m_conflictLabel->setObjectName(QStringLiteral("keyCaptureConflictLabel"));
  m_conflictLabel->setWordWrap(true);
  m_conflictLabel->setVisible(false);
  layout->addWidget(m_conflictLabel);

  auto* btnRow = new QHBoxLayout();
  btnRow->setSpacing(8);

  m_clearBtn = new QPushButton(tr("Clear / Unbind"), this);
  m_clearBtn->setObjectName(QStringLiteral("keyCaptureClearBtn"));
  m_clearBtn->setAccessibleName(tr("Clear or unbind shortcut"));
  m_clearBtn->setAutoDefault(false);
  connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
    m_strokes.clear();
    m_sequence = QKeySequence();
    if (m_diagLabel) m_diagLabel->setText(tr("Binding cleared (Unassigned). Click Save to apply."));
    refreshDisplayAndConflicts();
    if (m_captureBox) m_captureBox->setFocus();
  });
  btnRow->addWidget(m_clearBtn);
  btnRow->addStretch(1);

  m_replaceBtn = new QPushButton(tr("Replace Conflicting"), this);
  m_replaceBtn->setObjectName(QStringLiteral("keyCaptureReplaceBtn"));
  m_replaceBtn->setAccessibleName(tr("Replace conflicting shortcut binding"));
  m_replaceBtn->setAutoDefault(false);
  connect(m_replaceBtn, &QPushButton::clicked, this, [this]() {
    m_resolution = Resolution::ReplaceConflicting;
    accept();
  });
  btnRow->addWidget(m_replaceBtn);

  m_keepBothBtn = new QPushButton(tr("Keep Both"), this);
  m_keepBothBtn->setObjectName(QStringLiteral("keyCaptureKeepBothBtn"));
  m_keepBothBtn->setAccessibleName(tr("Keep both shortcut bindings"));
  m_keepBothBtn->setAutoDefault(false);
  connect(m_keepBothBtn, &QPushButton::clicked, this, [this]() {
    m_resolution = Resolution::KeepBoth;
    accept();
  });
  btnRow->addWidget(m_keepBothBtn);

  m_saveBtn = new QPushButton(tr("Save"), this);
  m_saveBtn->setObjectName(QStringLiteral("keyCaptureSaveBtn"));
  m_saveBtn->setAccessibleName(tr("Save shortcut binding"));
  m_saveBtn->setAutoDefault(false);
  connect(m_saveBtn, &QPushButton::clicked, this, [this]() {
    m_resolution = Resolution::Save;
    accept();
  });
  btnRow->addWidget(m_saveBtn);

  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("keyCaptureCancelBtn"));
  m_cancelBtn->setAccessibleName(tr("Cancel shortcut editing"));
  m_cancelBtn->setAutoDefault(false);
  connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  btnRow->addWidget(m_cancelBtn);

  layout->addLayout(btnRow);

  reloadStyle();
  refreshDisplayAndConflicts();
  m_captureBox->setFocus();
}

void KeyCaptureDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
  const QString bigPt = QString::number(uiF.pointSizeF() + 3.0, 'g', 4);
  const QString warnBg = pal.isDark ? QStringLiteral("rgba(245, 158, 11, 0.14)")
                                    : QStringLiteral("rgba(180, 83, 9, 0.10)");

  setStyleSheet(QStringLiteral(
      "QDialog#keyCaptureDialog { background-color: %1; color: %2; font-family: %8; font-size: %9pt; }"
      "QFrame#keyCaptureBox { background-color: %3; border: 1.5px solid %4; border-radius: 6px; }"
      "QFrame#keyCaptureBox:focus { border: 1.5px solid %5; }"
      "QLabel#keyCaptureSequenceLabel { color: %2; font-size: %10pt; font-weight: 600; background: transparent; }"
      "QLabel#keyCaptureDiagLabel { color: %6; font-size: %9pt; background: transparent; }"
      "QLabel#keyCaptureConflictLabel { color: %7; background-color: %11; border: 1px solid %7; "
      "  border-radius: 4px; padding: 8px 10px; font-weight: 600; }"
      "QPushButton { background-color: %3; color: %2; border: 1px solid %4; border-radius: 4px; "
      "  padding: 5px 12px; font-family: %8; font-size: %9pt; }"
      "QPushButton:hover { border-color: %5; }"
      "QPushButton:focus { border: 1.5px solid %5; }"
      "QCheckBox { color: %2; spacing: 6px; }"
      "QCheckBox:focus { border: 1.5px solid %5; border-radius: 3px; padding: 1px 3px; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.accentHex, pal.mutedTextHex, pal.warningHex, uiStack, uiPt, bigPt, warnBg));
}

void KeyCaptureDialog::setCapturedSequence(const QKeySequence& sequence) {
  m_strokes.clear();
  for (int i = 0; i < sequence.count() && i < 4; ++i) {
    m_strokes.push_back(sequence[i]);
  }
  m_sequence = sequence;
  refreshDisplayAndConflicts();
}

void KeyCaptureDialog::processCapturedKeyEvent(QKeyEvent* event) {
  handleKeyPressInternal(event);
}

bool KeyCaptureDialog::event(QEvent* ev) {
  if (ev && ev->type() == QEvent::ShortcutOverride) {
    auto* ke = static_cast<QKeyEvent*>(ev);
    const int k = ke->key();
    const auto nonShiftMods = ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if ((k == Qt::Key_Tab || k == Qt::Key_Backtab) && nonShiftMods == Qt::NoModifier) {
      return QDialog::event(ev);
    }
    ev->accept();
    return true;
  }
  return QDialog::event(ev);
}

bool KeyCaptureDialog::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_captureBox && event) {
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
      auto* ke = static_cast<QKeyEvent*>(event);
      const int k = ke->key();
      const auto nonShiftMods = ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
      if ((k == Qt::Key_Tab || k == Qt::Key_Backtab) && nonShiftMods == Qt::NoModifier) {
        return false;
      }
    }
    if (event->type() == QEvent::ShortcutOverride) {
      event->accept();
      return true;
    }
    if (event->type() == QEvent::KeyPress) {
      handleKeyPressInternal(static_cast<QKeyEvent*>(event));
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

void KeyCaptureDialog::showEvent(QShowEvent* event) {
  if (!m_captureSuspend.has_value()) {
    m_captureSuspend.emplace();
  }
  QDialog::showEvent(event);
}

void KeyCaptureDialog::hideEvent(QHideEvent* event) {
  m_captureSuspend.reset();
  QDialog::hideEvent(event);
}

void KeyCaptureDialog::done(int r) {
  m_captureSuspend.reset();
  QDialog::done(r);
}

void KeyCaptureDialog::keyPressEvent(QKeyEvent* event) {
  if (!event) return;
  handleKeyPressInternal(event);
}

void KeyCaptureDialog::handleKeyPressInternal(QKeyEvent* event) {
  if (!event) return;
  const int key = event->key();
  const Qt::KeyboardModifiers mods =
      event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);

  if (isModifierOnlyKey(key)) {
    if (m_diagLabel) {
      m_diagLabel->setText(tr("Waiting for key (%1+)...").arg(formatModifierNames(mods)));
    }
    event->accept();
    return;
  }

  if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
    event->accept();
    reject();
    return;
  }

  if (key == Qt::Key_Backspace && mods == Qt::NoModifier) {
    m_strokes.clear();
    m_sequence = QKeySequence();
    if (m_diagLabel) m_diagLabel->setText(tr("Binding cleared (Unassigned). Click Save to apply."));
    refreshDisplayAndConflicts();
    event->accept();
    return;
  }

  const QKeyCombination comb(mods, static_cast<Qt::Key>(key));
  const bool appendChord = m_chordCheck && m_chordCheck->isChecked();
  if (appendChord && m_strokes.size() < 4) {
    m_strokes.push_back(comb);
  } else {
    m_strokes.clear();
    m_strokes.push_back(comb);
  }
  m_sequence = sequenceFromStrokes(m_strokes);
  if (m_diagLabel) m_diagLabel->setText(formatKeyDiagnostic(event));
  refreshDisplayAndConflicts();
  event->accept();
}

void KeyCaptureDialog::refreshDisplayAndConflicts() {
  if (m_sequenceLabel) {
    m_sequenceLabel->setText(m_sequence.isEmpty()
                                 ? tr("Unassigned (press a key...)")
                                 : m_sequence.toString(QKeySequence::NativeText));
  }

  m_conflicts.clear();
  if (!m_sequence.isEmpty() && m_conflictQuery) {
    m_conflicts = m_conflictQuery(m_sequence);
  }

  const bool hasConflict = !m_conflicts.isEmpty();
  if (m_conflictLabel) {
    if (hasConflict) {
      QStringList lines;
      for (const auto& c : m_conflicts) {
        const bool overlaps = core::ShortcutManager::scopesOverlap(m_actionScope, c.scope);
        lines.append(tr("%1 (%2, Scope: %3%4)")
                         .arg(c.label, c.category, c.scope,
                              overlaps ? tr(" - overlapping scope") : tr(" - distinct scope")));
      }
      m_conflictLabel->setText(
          tr("Warning: '%1' is already assigned to: %2")
              .arg(m_sequence.toString(QKeySequence::NativeText), lines.join(QStringLiteral("; "))));
      m_conflictLabel->setVisible(true);
    } else {
      m_conflictLabel->clear();
      m_conflictLabel->setVisible(false);
    }
  }

  if (m_saveBtn) m_saveBtn->setVisible(!hasConflict);
  if (m_replaceBtn) m_replaceBtn->setVisible(hasConflict);
  if (m_keepBothBtn) m_keepBothBtn->setVisible(hasConflict);
}

}  // namespace gridlock::ui
