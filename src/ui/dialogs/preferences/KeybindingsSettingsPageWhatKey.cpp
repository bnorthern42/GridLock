/**
 * @file KeybindingsSettingsPageWhatKey.cpp
 * @brief Interactive Press-Key-to-Find capture, chord prefix detection, and keyboard event filter
 *        for KeybindingsSettingsPage.
 */

#include "KeybindingsSettingsPage.hpp"
#include "../../../core/managers/ShortcutManager.hpp"

#include <QApplication>
#include <QSignalBlocker>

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

}  // namespace

void KeybindingsSettingsPage::startWhatKeyCapture() {
    if (!m_whatKeySuspend) {
        m_whatKeySuspend = std::make_unique<core::ShortcutManager::ScopedCaptureSuspend>();
    }
    if (!m_whatKeyFilterInstalled && qApp) {
        qApp->installEventFilter(this);
        m_whatKeyFilterInstalled = true;
    }
    m_whatKeyCapturing = true;
    m_whatKeyStrokes.clear();
    m_whatKeyCapturedSeq = QKeySequence();
    m_whatKeyMatchedActionIds.clear();

    if (m_whatKeyBtn && !m_whatKeyBtn->isChecked()) {
        const QSignalBlocker sb(m_whatKeyBtn);
        m_whatKeyBtn->setChecked(true);
    }
    if (m_whatKeySeqLabel) {
        m_whatKeySeqLabel->setText(
            tr("<b>Press Key to Find:</b> Press any key combination or chord (Esc to cancel)..."));
    }
    if (m_whatKeyDiagLabel) {
        m_whatKeyDiagLabel->setText(
            tr("Global shortcuts are paused while capturing so pressed keys will not execute."));
    }
    if (m_whatKeyMatchesLabel) {
        m_whatKeyMatchesLabel->clear();
    }
    if (m_whatKeyJumpBtn) m_whatKeyJumpBtn->setEnabled(false);
    if (m_whatKeyRebindBtn) m_whatKeyRebindBtn->setEnabled(false);
    if (m_whatKeyClearBtn) m_whatKeyClearBtn->setEnabled(false);
    if (m_whatKeyPanel) {
        m_whatKeyPanel->setVisible(true);
        m_whatKeyPanel->setFocus();
    }
}

void KeybindingsSettingsPage::stopWhatKeyCapture() {
    m_whatKeyCapturing = false;
    m_whatKeyStrokes.clear();
    if (m_whatKeyFilterInstalled && qApp) {
        qApp->removeEventFilter(this);
        m_whatKeyFilterInstalled = false;
    }
    m_whatKeySuspend.reset();
    if (m_whatKeyBtn && m_whatKeyBtn->isChecked()) {
        const QSignalBlocker sb(m_whatKeyBtn);
        m_whatKeyBtn->setChecked(false);
    }
    if (m_whatKeyPanel) {
        m_whatKeyPanel->setVisible(false);
    }
}

bool KeybindingsSettingsPage::isPrefixOfAnyChord(const QKeySequence& prefix) const {
    if (prefix.isEmpty() || prefix.count() >= 4) return false;
    for (const auto& e : m_entries) {
        if (e.stagedShortcut.count() > prefix.count() &&
            e.stagedShortcut.matches(prefix) == QKeySequence::PartialMatch) {
            return true;
        }
    }
    return false;
}

void KeybindingsSettingsPage::handleWhatKeyEvent(QKeyEvent* event) {
    if (!event || !m_whatKeyCapturing) return;
    const int key = event->key();
    const Qt::KeyboardModifiers mods =
        event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);

    if (isModifierOnlyKey(key)) {
        event->accept();
        return;
    }
    if (key == Qt::Key_Escape && mods == Qt::NoModifier) {
        event->accept();
        stopWhatKeyCapture();
        return;
    }

    const QKeyCombination comb(mods, static_cast<Qt::Key>(key));
    if (!m_whatKeyStrokes.empty() && m_whatKeyStrokes.size() < 4 &&
        isPrefixOfAnyChord(sequenceFromStrokes(m_whatKeyStrokes))) {
        m_whatKeyStrokes.push_back(comb);
    } else {
        m_whatKeyStrokes.clear();
        m_whatKeyStrokes.push_back(comb);
    }

    m_whatKeyCapturedSeq = sequenceFromStrokes(m_whatKeyStrokes);
    updateWhatKeyMatchesDisplay(m_whatKeyCapturedSeq, KeyCaptureDialog::formatKeyDiagnostic(event));
    event->accept();
}

void KeybindingsSettingsPage::updateWhatKeyMatchesDisplay(const QKeySequence& seq,
                                                          const QString& diagText) {
    m_whatKeyMatchedActionIds.clear();
    const QString seqStr = seq.isEmpty() ? tr("(none)") : seq.toString(QKeySequence::NativeText);
    const bool isChordPrefix = isPrefixOfAnyChord(seq);

    if (m_whatKeySeqLabel) {
        m_whatKeySeqLabel->setText(
            isChordPrefix
                ? tr("<b>Captured:</b> %1 <i>(chord prefix - press next stroke or inspect matches below)</i>")
                      .arg(seqStr.toHtmlEscaped())
                : tr("<b>Captured:</b> %1").arg(seqStr.toHtmlEscaped()));
    }
    if (m_whatKeyDiagLabel) m_whatKeyDiagLabel->setText(diagText);

    QVector<StagedEntry> matches;
    if (!seq.isEmpty()) {
        for (const auto& e : m_entries) {
            if (!e.stagedShortcut.isEmpty() && e.stagedShortcut == seq) {
                matches.append(e);
                m_whatKeyMatchedActionIds.append(e.id);
            }
        }
    }

    if (m_whatKeyMatchesLabel) {
        if (matches.isEmpty()) {
            m_whatKeyMatchesLabel->setText(tr("No action is currently bound to '%1'.").arg(seqStr));
        } else if (matches.size() == 1) {
            const auto& m = matches.first();
            m_whatKeyMatchesLabel->setText(
                tr("Bound to: <b>%1</b> (%2, Scope: %3)")
                    .arg(m.label.toHtmlEscaped(), m.category.toHtmlEscaped(), m.scope.toHtmlEscaped()));
        } else {
            bool overlapping = false;
            for (int i = 0; i < matches.size() && !overlapping; ++i) {
                for (int j = i + 1; j < matches.size(); ++j) {
                    if (core::ShortcutManager::scopesOverlap(matches[i].scope, matches[j].scope)) {
                        overlapping = true;
                        break;
                    }
                }
            }
            QStringList items;
            for (const auto& m : matches) {
                items.append(tr("%1 (%2, %3)").arg(m.label, m.category, m.scope));
            }
            m_whatKeyMatchesLabel->setText(
                overlapping
                    ? tr("<b>CONFLICT (%1 overlapping bindings):</b> %2")
                          .arg(matches.size())
                          .arg(items.join(QStringLiteral("; ")).toHtmlEscaped())
                    : tr("<b>Shared across distinct scopes (%1):</b> %2")
                          .arg(matches.size())
                          .arg(items.join(QStringLiteral("; ")).toHtmlEscaped()));
        }
    }

    const bool hasMatch = !m_whatKeyMatchedActionIds.isEmpty();
    if (m_whatKeyJumpBtn) m_whatKeyJumpBtn->setEnabled(hasMatch);
    if (m_whatKeyRebindBtn) m_whatKeyRebindBtn->setEnabled(hasMatch);
    if (m_whatKeyClearBtn) m_whatKeyClearBtn->setEnabled(hasMatch);
}

bool KeybindingsSettingsPage::eventFilter(QObject* watched, QEvent* event) {
    if (m_whatKeyCapturing && event) {
        QWidget* activeModal = QApplication::activeModalWidget();
        if (activeModal && activeModal != window()) {
            return QWidget::eventFilter(watched, event);
        }
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            handleWhatKeyEvent(static_cast<QKeyEvent*>(event));
            return true;
        }
    }
    if (watched == m_tree && event && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
            ke->modifiers() == Qt::NoModifier) {
            if (const QString id = selectedActionId(); !id.isEmpty()) {
                openBindDialogForAction(id);
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

}  // namespace gridlock::ui
