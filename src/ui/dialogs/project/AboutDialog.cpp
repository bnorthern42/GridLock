/**
 * @file AboutDialog.cpp
 * @brief Implementation of the About GridLock workstation dialog.
 */

#include "AboutDialog.hpp"
#include "ProjectDialogStyle.hpp"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

namespace gridlock::ui {

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("About GridLock Workstation"));
    setMinimumSize(440, 240);
    resize(460, 260);
    setStyleSheet(workstationDialogStyleSheet());

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    auto* card = new QGroupBox(QStringLiteral("GridLock Multi-Rank HPC & Binary Workstation"), this);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 12, 10, 10);
    cardLayout->setSpacing(6);

    const QString appVer = QCoreApplication::applicationVersion().isEmpty()
                               ? QStringLiteral("0.9.1")
                               : QCoreApplication::applicationVersion();
    auto* versionLabel = new QLabel(
        QStringLiteral("<b>Version:</b> %1 &nbsp;|&nbsp; <b>ABI:</b> x86_64 ELF64 / System V")
            .arg(appVer),
        card);
    auto* summaryLabel = new QLabel(
        QStringLiteral("Synchronized multi-rank GDB/MI & DAP parallel debugger, static ELF64 binary "
                       "inspector, interactive CFG basic-block graph, and Wait-For Graph deadlock engine."),
        card);
    summaryLabel->setWordWrap(true);

    cardLayout->addWidget(versionLabel);
    cardLayout->addWidget(summaryLabel);
    cardLayout->addStretch(1);
    rootLayout->addWidget(card, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    for (QAbstractButton* btn : buttons->buttons()) {
        btn->setFixedHeight(24);
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    rootLayout->addWidget(buttons);
}

}  // namespace gridlock::ui
