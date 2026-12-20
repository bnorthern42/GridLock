/**
 * @file AboutDialog.cpp
 * @brief Implementation of the About GridLock workstation dialog.
 */

#include "AboutDialog.hpp"
#include "../../../core/Version.hpp"
#include "ProjectDialogStyle.hpp"
#include <gridlock/plugin_api.h>

#include <QAbstractButton>
#include <QClipboard>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLibraryInfo>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>
#include <QtGlobal>

namespace gridlock::ui {

namespace {

QString cppStandardLabel() {
#if __cplusplus >= 202302L
    return QStringLiteral("C++23");
#elif __cplusplus >= 202002L
    return QStringLiteral("C++20");
#elif __cplusplus >= 201703L
    return QStringLiteral("C++17");
#else
    return QStringLiteral("C++ (%1)").arg(__cplusplus);
#endif
}

QString compilerLabel() {
#if defined(__clang__)
    return QStringLiteral("Clang %1").arg(QStringLiteral(__clang_version__));
#elif defined(__GNUC__)
    return QStringLiteral("GCC %1.%2.%3")
        .arg(__GNUC__)
        .arg(__GNUC_MINOR__)
        .arg(__GNUC_PATCHLEVEL__);
#else
    return QStringLiteral("Unknown Compiler");
#endif
}

QString pluginAbiVersionLabel() {
    return QStringLiteral("v%1.%2")
        .arg(static_cast<unsigned>(GRIDLOCK_PLUGIN_ABI_MAJOR))
        .arg(static_cast<unsigned>(GRIDLOCK_PLUGIN_ABI_MINOR));
}

QString compiledFeaturesLabel() {
    QStringList features;
#if defined(GRIDLOCK_HAS_QT_SQL) && GRIDLOCK_HAS_QT_SQL
    features << QStringLiteral("SQL");
#endif
#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
    features << QStringLiteral("SVG");
#endif
#if defined(HAVE_QTERMWIDGET6) && HAVE_QTERMWIDGET6
    features << QStringLiteral("QTermWidget");
#endif
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    features << QStringLiteral("LuaJIT");
#endif
#if defined(GRIDLOCK_HAS_CAPSTONE) && GRIDLOCK_HAS_CAPSTONE
    features << QStringLiteral("Capstone");
#endif
#if defined(GRIDLOCK_HAS_TREESITTER) && GRIDLOCK_HAS_TREESITTER
    features << QStringLiteral("Tree-sitter");
#endif
    features << QStringLiteral("DWARF/ELF")
             << QStringLiteral("OpenMP/OMPD")
             << QStringLiteral("STAT Stack Trie");
    return features.join(QStringLiteral(", "));
}

}  // namespace

QString AboutDialog::buildSystemInfoMarkdown() {
    const QString version = gridlock::core::Version::string();
    const QString qtRuntime = QString::fromLatin1(qVersion());
    const QString qtCompile = QStringLiteral(QT_VERSION_STR);
    const QString buildType = QLibraryInfo::isDebugBuild() ? QStringLiteral("Debug") : QStringLiteral("Release");
    const QString osArch = QStringLiteral("%1 (%2, %3 %4)")
                               .arg(QSysInfo::prettyProductName(),
                                    QSysInfo::currentCpuArchitecture(),
                                    QSysInfo::kernelType(),
                                    QSysInfo::kernelVersion());
    const QString platform = QGuiApplication::platformName().isEmpty()
                                 ? QStringLiteral("unknown")
                                 : QGuiApplication::platformName();
    return QStringLiteral(
               "### GridLock System Information\n"
               "- **GridLock Version:** v%1 (Plugin C99 ABI %2)\n"
               "- **Qt Version:** %3 (built against %4, %5)\n"
               "- **C++ Standard:** %6\n"
               "- **Compiler:** %7\n"
               "- **OS & Architecture:** %8\n"
               "- **Windowing Platform:** %9\n"
               "- **Compiled Features:** %10\n")
        .arg(version, pluginAbiVersionLabel(), qtRuntime, qtCompile, buildType, cppStandardLabel(),
             compilerLabel(), osArch, platform, compiledFeaturesLabel());
}

QString AboutDialog::buildSystemInfoHtml() {
    const QString version = gridlock::core::Version::string();
    const QString qtRuntime = QString::fromLatin1(qVersion());
    const QString qtCompile = QStringLiteral(QT_VERSION_STR);
    const QString buildType = QLibraryInfo::isDebugBuild() ? QStringLiteral("Debug") : QStringLiteral("Release");
    const QString osArch = QStringLiteral("%1 (%2, %3 %4)")
                               .arg(QSysInfo::prettyProductName().toHtmlEscaped(),
                                    QSysInfo::currentCpuArchitecture().toHtmlEscaped(),
                                    QSysInfo::kernelType().toHtmlEscaped(),
                                    QSysInfo::kernelVersion().toHtmlEscaped());
    const QString platform = (QGuiApplication::platformName().isEmpty()
                                  ? QStringLiteral("unknown")
                                  : QGuiApplication::platformName())
                                 .toHtmlEscaped();
    return QStringLiteral(
               "<b>Build &amp; Runtime Environment:</b><ul>"
               "<li><b>GridLock Version:</b> v%1 (Plugin C99 ABI %2)</li>"
               "<li><b>Qt Version:</b> %3 (built against %4, %5)</li>"
               "<li><b>C++ Standard:</b> %6</li>"
               "<li><b>Compiler:</b> %7</li>"
               "<li><b>OS &amp; Architecture:</b> %8</li>"
               "<li><b>Windowing Platform:</b> %9</li>"
               "<li><b>Compiled Features:</b> %10</li>"
               "</ul>")
        .arg(version.toHtmlEscaped(), pluginAbiVersionLabel().toHtmlEscaped(),
             qtRuntime.toHtmlEscaped(), qtCompile.toHtmlEscaped(), buildType,
             cppStandardLabel().toHtmlEscaped(), compilerLabel().toHtmlEscaped(),
             osArch, platform, compiledFeaturesLabel().toHtmlEscaped());
}

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QObject::tr("About GridLock Workstation"));
    int minW = 480, minH = 340, targetW = 520, targetH = 380;
    if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
        const QRect avail = scr->availableGeometry();
        if (avail.width() > 0 && avail.height() > 0) {
            const int maxW = (std::max)(360, avail.width() - 40);
            const int maxH = (std::max)(260, avail.height() - 40);
            minW = (std::min)(minW, maxW); minH = (std::min)(minH, maxH);
            targetW = (std::min)(targetW, maxW); targetH = (std::min)(targetH, maxH);
        }
    }
    setMinimumSize(minW, minH);
    resize(targetW, targetH);
    setStyleSheet(workstationDialogStyleSheet());
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
            this, [this](const QString&) { setStyleSheet(workstationDialogStyleSheet()); });

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setObjectName(QStringLiteral("aboutDialogScrollArea"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    auto* card = new QGroupBox(QObject::tr("GridLock Multi-Rank HPC & Binary Workstation"), scrollArea);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 12, 10, 10);
    cardLayout->setSpacing(6);

    const QString appVer = gridlock::core::Version::string();
    auto* versionLabel = new QLabel(
        QObject::tr("<b>Version:</b> v%1 &nbsp;|&nbsp; <b>ABI:</b> x86_64 ELF64 / System V")
            .arg(appVer),
        card);
    auto* summaryLabel = new QLabel(
        QStringLiteral("Synchronized multi-rank GDB/MI & DAP parallel debugger, static ELF64 binary "
                       "inspector, interactive CFG basic-block graph, and Wait-For Graph deadlock engine."),
        card);
    summaryLabel->setWordWrap(true);

    auto* envLabel = new QLabel(buildSystemInfoHtml(), card);
    envLabel->setTextFormat(Qt::RichText);
    envLabel->setWordWrap(true);
    envLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* noticesLabel = new QLabel(
        QStringLiteral(
            "<b>Copyright &amp; Attributions:</b>"
            "<ul style='margin-top:4px;margin-bottom:4px;'>"
            "<li><b>GridLock:</b> Copyright (c) Brad Northern (MIT License).</li>"
            "<li><b>kitpp (v0.1.0):</b> <a href=\"https://github.com/bnorthern42/Kitpp\">github.com/bnorthern42/Kitpp</a>"
            " (Copyright (c) 2025 Brad Northern, MIT License).</li>"
            "<li><b>LLNL Caliper (Optional Runtime Integration):</b> "
            "<a href=\"https://github.com/LLNL/Caliper\">github.com/LLNL/Caliper</a> / "
            "<a href=\"https://software.llnl.gov/Caliper/\">software.llnl.gov/Caliper</a>. "
            "Not bundled or required at build time; invoked optionally at runtime via cali-query and CALI_CONFIG/LD_PRELOAD. "
            "Copyright (c) 2015-2024, Lawrence Livermore National Security, LLC. All rights reserved. "
            "(BSD 3-Clause License, LLNL-CODE-678900). LLNL / Lawrence Livermore National Security, LLC does not endorse or sponsor GridLock.</li>"
            "</ul>"),
        card);
    noticesLabel->setTextFormat(Qt::RichText);
    noticesLabel->setWordWrap(true);
    noticesLabel->setOpenExternalLinks(true);
    noticesLabel->setTextInteractionFlags(Qt::TextBrowserInteraction);

    cardLayout->addWidget(versionLabel);
    cardLayout->addWidget(summaryLabel);
    cardLayout->addWidget(envLabel);
    cardLayout->addWidget(noticesLabel);
    cardLayout->addStretch(1);
    scrollArea->setWidget(card);
    rootLayout->addWidget(scrollArea, 1);

    const int btnMinH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
    auto* btnRow = new QHBoxLayout();
    auto* copyBtn = new QPushButton(QObject::tr("Copy System Info"), this);
    copyBtn->setObjectName(QStringLiteral("aboutCopySystemInfoBtn"));
    copyBtn->setMinimumHeight(btnMinH);
    connect(copyBtn, &QPushButton::clicked, this, [copyBtn]() {
        if (QClipboard* cb = QGuiApplication::clipboard()) {
            cb->setText(AboutDialog::buildSystemInfoMarkdown());
        }
        copyBtn->setText(QStringLiteral("Copied!"));
        QTimer::singleShot(1500, copyBtn, [copyBtn]() {
            copyBtn->setText(QStringLiteral("Copy System Info"));
        });
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    for (QAbstractButton* btn : buttons->buttons()) {
        btn->setMinimumHeight(btnMinH);
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    btnRow->addWidget(copyBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(buttons);
    rootLayout->addLayout(btnRow);
}

void AboutDialog::execAboutDialog(QWidget* parent) {
    const QString versionTag = QStringLiteral("v") + gridlock::core::Version::string();
    QMessageBox msgBox(parent);
    msgBox.setWindowTitle(QObject::tr("About GridLock"));
    msgBox.setIconPixmap(QPixmap(QStringLiteral(":/icon.png"))
                             .scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    msgBox.setTextFormat(Qt::RichText);
    msgBox.setText(QStringLiteral(
                       "<b>GridLock IDE %1</b><br><br>A high-performance graphical debugger for MPI applications.<br><br>"
                       "<a href=\"https://github.com/bnorthern42/GridLock\">GridLock on GitHub</a><br><br>"
                       "%2"
                       "<b>Acknowledgments &amp; Attributions:</b><ul>"
                       "<li><b>kitpp (v0.1.0):</b> <a href=\"https://github.com/bnorthern42/Kitpp\">github.com/bnorthern42/Kitpp</a> (Copyright (c) 2025 Brad Northern, MIT License).</li>"
                       "<li><b>LLNL Caliper (Optional Runtime Integration):</b> <a href=\"https://github.com/LLNL/Caliper\">github.com/LLNL/Caliper</a> / <a href=\"https://software.llnl.gov/Caliper/\">software.llnl.gov/Caliper</a>. Optional external profiling integration (not bundled or required at build time). Copyright (c) 2015-2024, Lawrence Livermore National Security, LLC. All rights reserved. (BSD 3-Clause License, LLNL-CODE-678900). LLNL / Lawrence Livermore National Security, LLC does not endorse or sponsor GridLock.</li>"
                       "<li><a href=\"https://www.gnu.org/software/ddd/\">GNU DDD</a>: For pioneering visual data display in debugging.</li>"
                       "<li><a href=\"https://www.kdbg.org/\">KDbg</a>: For early inspiration on KDE/Qt-based GDB frontend wrappers.</li>"
                       "<li><a href=\"https://www.gdbgui.com/\">gdbgui</a>: For demonstrating the power of browser-based debug visualization, which inspired our native DifferentialGrid.</li>"
                       "<li><a href=\"https://zealdocs.org/\">Zeal</a>: For the open-source .docset standard and offline documentation workflows that power our Reference Manual.</li>"
                       "</ul><br>Special thanks to the <b>Spack</b>, <b>SLURM</b>, and <b>OpenMPI</b> communities for the tools that power our HPC environments.")
                       .arg(versionTag, buildSystemInfoHtml()));
    msgBox.setTextInteractionFlags(Qt::TextBrowserInteraction);
    if (auto* msgLbl = msgBox.findChild<QLabel*>(QStringLiteral("qt_msgbox_label"))) {
        msgLbl->setWordWrap(true);
        msgLbl->setMinimumWidth(500);
    }
    msgBox.addButton(QMessageBox::Ok);
    if (auto* btnBox = msgBox.findChild<QDialogButtonBox*>()) {
        if (auto* btnLay = qobject_cast<QHBoxLayout*>(btnBox->layout())) {
            auto* copyBtn = new QPushButton(QObject::tr("Copy System Info"), &msgBox);
            copyBtn->setObjectName(QStringLiteral("aboutCopySystemInfoBtn"));
            connect(copyBtn, &QPushButton::clicked, &msgBox, [copyBtn]() {
                if (QClipboard* cb = QGuiApplication::clipboard()) {
                    cb->setText(AboutDialog::buildSystemInfoMarkdown());
                }
                copyBtn->setText(QStringLiteral("Copied!"));
                QTimer::singleShot(1500, copyBtn, [copyBtn]() {
                    copyBtn->setText(QStringLiteral("Copy System Info"));
                });
            });
            btnLay->insertWidget(0, copyBtn);
        }
    }
    msgBox.exec();
}

}  // namespace gridlock::ui
