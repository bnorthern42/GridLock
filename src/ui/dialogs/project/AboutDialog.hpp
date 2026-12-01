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

    /** @brief Returns structured Markdown system, Qt, compiler, and feature metadata for bug reports. */
    static QString buildSystemInfoMarkdown();

    /** @brief Returns formatted HTML Build & Runtime Environment metadata for About dialogs. */
    static QString buildSystemInfoHtml();

    /** @brief Displays the modal About GridLock dialog with Acknowledgments and Copy System Info. */
    static void execAboutDialog(QWidget* parent);
};

}  // namespace gridlock::ui
