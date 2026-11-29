/**
 * @file AboutDialog.hpp
 * @brief Modal workstation dialog displaying GridLock build metadata and architecture overview.
 */

#pragma once

#include <QDialog>

namespace gridlock::ui {

/**
 * @class AboutDialog
 * @brief Modal workstation dialog displaying GridLock build metadata and subsystem telemetry capabilities.
 */
class AboutDialog : public QDialog {
    Q_OBJECT
public:
    /**
     * @brief Constructs the dark-slate About GridLock dialog.
     * @param parent Optional parent widget.
     */
    explicit AboutDialog(QWidget* parent = nullptr);
};

}  // namespace gridlock::ui
