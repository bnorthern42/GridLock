/**
 * @file ProjectSettingsDialog.cpp
 * @brief Implementation of the ProjectSettingsDialog modal configuration form.
 */

#include "ProjectSettingsDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "EnvVarsEditorWidget.hpp"
#include "ProjectDialogStyle.hpp"
#include "../calculator/ProgrammerCalculatorDialog.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/project/BuildProfileManager.hpp"

#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

namespace gridlock::ui {

// ============================================================================
// ProjectSettingsDialog Implementation
// ============================================================================

namespace {

/**
 * @brief Checks whether @p filePath is a runnable user ELF executable.
 * @param filePath Candidate file path on disk.
 * @return True if executable non-shared ELF with valid magic bytes.
 */
bool isRunnableElfCandidate(const QString& filePath) {
    // Reject empty strings before inspecting filesystem metadata.
    if (filePath.isEmpty()) return false;
    const QString lower = filePath.toLower();
    // Skip CMake/Meson internal probe binaries, shared libraries, objects, and split debuginfo files.
    if (lower.contains(QStringLiteral("/meson-private/")) || lower.contains(QStringLiteral("/cmakefiles/")) ||
        lower.contains(QStringLiteral("sanitycheck")) || lower.endsWith(QStringLiteral(".o")) ||
        lower.endsWith(QStringLiteral(".a")) || lower.endsWith(QStringLiteral(".so")) ||
        lower.contains(QStringLiteral(".so.")) || lower.endsWith(QStringLiteral(".debug"))) {
        return false;
    }
    // Require a regular executable file of at least 4 bytes so the ELF magic header can be read.
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || !fi.isExecutable() || fi.size() < 4) return false;
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    // Verify the standard 4-byte `\x7fELF` header signature.
    const QByteArray magic = f.read(4);
    return magic.size() == 4 && magic[0] == '\x7f' && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

/**
 * @brief Collects deduplicated ELF launch targets from toolbar state and workspace build folders.
 * @param wsRoot Active workspace root directory path.
 * @param toolbarTargetCombo Optional MainWindow `#toolbarTargetSelector` combo box.
 * @return Ordered list of absolute paths to discovered runnable executables.
 */
QStringList collectToolbarBinarySeeds(QComboBox* toolbarTargetCombo) {
    QStringList ordered;
    QSet<QString> seen;
    auto addCandidate = [&](const QString& path) {
        if (!isRunnableElfCandidate(path)) return;
        const QString absPath = QFileInfo(path).absoluteFilePath();
        const QString canon = QFileInfo(absPath).canonicalFilePath();
        const QString key = canon.isEmpty() ? absPath : canon;
        if (seen.contains(key)) return;
        seen.insert(key);
        ordered << absPath;
    };
    if (toolbarTargetCombo) {
        const int cur = toolbarTargetCombo->currentIndex();
        if (cur >= 0) addCandidate(toolbarTargetCombo->itemData(cur).toString());
        for (int i = 0; i < toolbarTargetCombo->count(); ++i) {
            const QString data = toolbarTargetCombo->itemData(i).toString();
            if (data != QStringLiteral("__open_binary__")) addCandidate(data);
        }
    }
    return ordered;
}

QStringList scanWorkspaceProjectBinaries(const QString& wsRoot, const std::shared_ptr<std::atomic<bool>>& cancelled) {
    QStringList ordered;
    QSet<QString> seen;
    auto isAborted = [&]() { return cancelled && cancelled->load(std::memory_order_acquire); };
    auto addCandidate = [&](const QString& path) {
        if (isAborted() || !isRunnableElfCandidate(path)) return;
        const QString absPath = QFileInfo(path).absoluteFilePath();
        const QString canon = QFileInfo(absPath).canonicalFilePath();
        const QString key = canon.isEmpty() ? absPath : canon;
        if (seen.contains(key)) return;
        seen.insert(key);
        ordered << absPath;
    };
    if (isAborted() || wsRoot.isEmpty() || !QFileInfo::exists(wsRoot)) return ordered;
    const QDir rootDir(wsRoot);
    for (const QFileInfo& fi : rootDir.entryInfoList(QDir::Files | QDir::Executable | QDir::NoDotAndDotDot)) {
        if (isAborted()) return {};
        addCandidate(fi.absoluteFilePath());
    }
    const QStringList subDirs = {QStringLiteral("build_meson"), QStringLiteral("build_cmake"),
                                 QStringLiteral("builddir"), QStringLiteral("build"),
                                 QStringLiteral("bin"), QStringLiteral("src")};
    QStringList discovered;
    for (const QString& sub : subDirs) {
        if (isAborted()) return {};
        const QString subPath = rootDir.filePath(sub);
        if (!QFileInfo(subPath).isDir()) continue;
        QDirIterator it(subPath, QDir::Files | QDir::Executable | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            if (isAborted()) return {};
            const QString candidate = it.next();
            if (isRunnableElfCandidate(candidate)) discovered << QFileInfo(candidate).absoluteFilePath();
        }
    }
    if (isAborted()) return {};
    discovered.sort(Qt::CaseInsensitive);
    for (const QString& bin : discovered) addCandidate(bin);
    return ordered;
}

} // namespace

ProjectSettingsDialog::~ProjectSettingsDialog() {
    if (m_scanCancelled) m_scanCancelled->store(true, std::memory_order_release);
}

/**
 * @brief Constructs and presents the project settings configuration dialog.
 * @param parent Optional parent widget.
 */
ProjectSettingsDialog::ProjectSettingsDialog(QWidget* parent) : QDialog(parent) {
    // Configure window title, theme-aware chrome, and screen-clamped modal geometry.
    setWindowTitle(tr("Project Settings"));
    int minW = 520, minH = 400;
    int targetW = 660, targetH = 540;
    if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
        if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            if (avail.width() > 0 && avail.height() > 0) {
                minW = (std::min)(minW, (std::max)(440, avail.width() - 40));
                minH = (std::min)(minH, (std::max)(360, avail.height() - 40));
                targetW = (std::min)(targetW, (std::max)(minW, avail.width() - 40));
                targetH = (std::min)(targetH, (std::max)(minH, avail.height() - 40));
            }
        }
    }
    setMinimumSize(minW, minH);
    resize(targetW, targetH);
    setStyleSheet(workstationDialogStyleSheet());
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
            this, [this](bool) { setStyleSheet(workstationDialogStyleSheet()); });

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setObjectName(QStringLiteral("projectSettingsScrollArea"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    auto* scrollContent = new QWidget(scrollArea);
    auto* scrollLayout = new QVBoxLayout(scrollContent);
    scrollLayout->setContentsMargins(0, 0, 4, 0);
    scrollLayout->setSpacing(8);

    // GroupBox card wrapping target binary, CLI args, working directory, and MPI execution settings.
    auto* card = new QGroupBox(tr("Target Execution Configuration"), scrollContent);
    auto* form = new QFormLayout(card);
    form->setContentsMargins(10, 12, 10, 10);
    form->setSpacing(8);

    // Target executable editable combo box paired with workspace-scoped Browse button.
    m_targetBinaryCombo = new QComboBox(card);
    m_targetBinaryCombo->setObjectName(QStringLiteral("targetBinaryCombo"));
    m_targetBinaryCombo->setEditable(true);
    m_targetBinaryCombo->setMinimumWidth(200);
    if (m_targetBinaryCombo->lineEdit()) {
        m_targetBinaryCombo->lineEdit()->setObjectName(QStringLiteral("targetBinaryEdit"));
    }
    m_targetBrowseBtn = new QPushButton(tr("Browse..."), card);
    m_targetBrowseBtn->setObjectName(QStringLiteral("targetBrowseBtn"));
    m_targetBrowseBtn->setMinimumWidth(88);
    auto* targetRow = new QHBoxLayout();
    targetRow->setContentsMargins(0, 0, 0, 0);
    targetRow->setSpacing(6);
    targetRow->addWidget(m_targetBinaryCombo, 1);
    targetRow->addWidget(m_targetBrowseBtn);

    m_binaryArguments = new QLineEdit(card);
    m_binaryArguments->setObjectName(QStringLiteral("targetArgsEdit"));
    m_binaryArguments->setPlaceholderText(tr("e.g., config.toml --threads 4"));

    m_workingDirectory = new QLineEdit(card);
    m_workingDirectory->setObjectName(QStringLiteral("workingDirEdit"));
    m_workingDirBrowseBtn = new QPushButton(tr("Browse..."), card);
    m_workingDirBrowseBtn->setObjectName(QStringLiteral("workingDirBrowseBtn"));
    m_workingDirBrowseBtn->setMinimumWidth(88);
    auto* wdRow = new QHBoxLayout();
    wdRow->setContentsMargins(0, 0, 0, 0);
    wdRow->setSpacing(6);
    wdRow->addWidget(m_workingDirectory, 1);
    wdRow->addWidget(m_workingDirBrowseBtn);

    m_mpiRanksSpin = new QSpinBox(card);
    m_mpiRanksSpin->setObjectName(QStringLiteral("mpiRanksSpin"));
    m_mpiRanksSpin->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
    m_mpiArgsEdit = new QLineEdit(card);
    m_mpiArgsEdit->setObjectName(QStringLiteral("mpiArgsEdit"));
    m_mpiArgsEdit->setPlaceholderText(tr("e.g., --oversubscribe --bind-to core"));
    auto* mpiRow = new QHBoxLayout();
    mpiRow->setContentsMargins(0, 0, 0, 0);
    mpiRow->setSpacing(6);
    mpiRow->addWidget(m_mpiRanksSpin);
    auto* mpiArgsLbl = new QLabel(tr("MPI Args:"), card);
    mpiRow->addWidget(mpiArgsLbl);
    mpiRow->addWidget(m_mpiArgsEdit, 1);

    m_buildProfileCombo = new QComboBox(card);
    m_buildProfileCombo->setObjectName(QStringLiteral("projectBuildProfileCombo"));
    m_buildProfileCombo->addItems(gridlock::core::BuildProfileManager::availableProfiles());

    m_buildDirectoryEdit = new QLineEdit(card);
    m_buildDirectoryEdit->setObjectName(QStringLiteral("projectBuildDirEdit"));
    m_buildDirectoryEdit->setPlaceholderText(tr("Auto-detect (builddir / build)"));
    m_buildDirBrowseBtn = new QPushButton(tr("Browse..."), card);
    m_buildDirBrowseBtn->setObjectName(QStringLiteral("projectBuildDirBrowseBtn"));
    m_buildDirBrowseBtn->setMinimumWidth(88);
    auto* bdRow = new QHBoxLayout();
    bdRow->setContentsMargins(0, 0, 0, 0);
    bdRow->setSpacing(6);
    bdRow->addWidget(m_buildDirectoryEdit, 1);
    bdRow->addWidget(m_buildDirBrowseBtn);

    m_envEditor = new EnvVarsEditorWidget(card);

    form->addRow(tr("Target Binary:"), targetRow);
    form->addRow(tr("Program Arguments:"), m_binaryArguments);
    form->addRow(tr("Working Directory:"), wdRow);
    form->addRow(tr("MPI Ranks (-np):"), mpiRow);
    form->addRow(tr("Build Profile:"), m_buildProfileCombo);
    form->addRow(tr("Build Directory:"), bdRow);
    form->addRow(tr("Environment Variables:"), m_envEditor);
    scrollLayout->addWidget(card);

    // Programmer's Calculator default configuration card (two compact rows so narrow widths never overflow).
    auto* calcCard = new QGroupBox(tr("Programmer's Calculator"), scrollContent);
    auto* calcForm = new QFormLayout(calcCard);
    calcForm->setContentsMargins(10, 12, 10, 10);
    calcForm->setSpacing(6);
    m_calcWidthCombo = new QComboBox(calcCard);
    m_calcWidthCombo->setObjectName(QStringLiteral("calcDefaultWidthCombo"));
    m_calcWidthCombo->addItem(QStringLiteral("64-bit (QWORD)"), 64);
    m_calcWidthCombo->addItem(QStringLiteral("32-bit (DWORD)"), 32);
    m_calcWidthCombo->addItem(QStringLiteral("16-bit (WORD)"), 16);
    m_calcWidthCombo->addItem(QStringLiteral("8-bit (BYTE)"), 8);
    m_calcSignedCheck = new QCheckBox(tr("Default Signed Decimal Display"), calcCard);
    m_calcSignedCheck->setObjectName(QStringLiteral("calcDefaultSignedCheck"));
    m_openCalcBtn = new QPushButton(tr("Open Programmer's Calculator..."), calcCard);
    m_openCalcBtn->setObjectName(QStringLiteral("openProgrammerCalculatorBtn"));
    QSettings calcSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const int savedCalcWidth = calcSettings.value(QStringLiteral("tools/calcDefaultWidth"), 64).toInt();
    const int widthIdx = m_calcWidthCombo->findData(savedCalcWidth);
    if (widthIdx >= 0) m_calcWidthCombo->setCurrentIndex(widthIdx);
    m_calcSignedCheck->setChecked(calcSettings.value(QStringLiteral("tools/calcDefaultSigned"), false).toBool());
    connect(m_openCalcBtn, &QPushButton::clicked, this, [this]() {
        if (QWidget* pw = parentWidget()) {
            if (QMetaObject::invokeMethod(pw, "openProgrammerCalculator")) return;
        }
        auto* dlg = new ProgrammerCalculatorDialog(parentWidget());
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        dlg->show();
    });
    auto* calcWidthRow = new QHBoxLayout();
    calcWidthRow->setContentsMargins(0, 0, 0, 0);
    calcWidthRow->setSpacing(10);
    calcWidthRow->addWidget(m_calcWidthCombo);
    calcWidthRow->addWidget(m_calcSignedCheck, 1);
    calcForm->addRow(tr("Default Width:"), calcWidthRow);

    auto* calcBtnRow = new QHBoxLayout();
    calcBtnRow->setContentsMargins(0, 0, 0, 0);
    calcBtnRow->addWidget(m_openCalcBtn);
    calcBtnRow->addStretch(1);
    calcForm->addRow(QString(), calcBtnRow);
    scrollLayout->addWidget(calcCard);
    scrollLayout->addStretch(1);

    scrollArea->setWidget(scrollContent);
    rootLayout->addWidget(scrollArea, 1);

    // Pinned Ok/Cancel dialog button strip outside the scroll area.
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttons);

    // Resolve active workspace root, discovered ELFs, and persisted ConfigManager project settings.
    auto& cfg = gridlock::core::ConfigManager::instance();
    const auto ps = cfg.loadProjectSettings();
    const QString wsRoot = FileDialogHelper::resolveDefaultDirectory(cfg.workspacePath());
    const QString wsCanon = QFileInfo(wsRoot).canonicalFilePath();
    auto* parentTargetCombo = parent ? parent->findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector")) : nullptr;
    auto* parentRankSpin = parent ? parent->findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin")) : nullptr;
    const QStringList toolbarSeeds = collectToolbarBinarySeeds(parentTargetCombo);
    for (const QString& bin : toolbarSeeds) m_targetBinaryCombo->addItem(bin, bin);

    // Offload recursive workspace ELF discovery onto a background thread so opening the dialog never stalls on Lustre/NFS.
    m_binaryScanWatcher = new QFutureWatcher<QStringList>(this);
    const QPointer<ProjectSettingsDialog> selfGuard(this);
    connect(m_binaryScanWatcher, &QFutureWatcherBase::finished, this, [selfGuard]() {
        if (!selfGuard || !selfGuard->m_targetBinaryCombo || !selfGuard->m_binaryScanWatcher) return;
        const QStringList found = selfGuard->m_binaryScanWatcher->result();
        if (found.isEmpty()) return;
        QSignalBlocker blocker(selfGuard->m_targetBinaryCombo);
        const QString prevText = selfGuard->m_targetBinaryCombo->currentText();
        QSet<QString> existingKeys;
        for (int i = 0; i < selfGuard->m_targetBinaryCombo->count(); ++i) {
            const QString d = selfGuard->m_targetBinaryCombo->itemData(i).toString();
            const QString c = QFileInfo(d).canonicalFilePath();
            existingKeys.insert(c.isEmpty() ? d : c);
        }
        for (const QString& bin : found) {
            const QString c = QFileInfo(bin).canonicalFilePath();
            const QString key = c.isEmpty() ? bin : c;
            if (!existingKeys.contains(key)) {
                existingKeys.insert(key);
                selfGuard->m_targetBinaryCombo->addItem(bin, bin);
            }
        }
        if (prevText.trimmed().isEmpty() && selfGuard->m_targetBinaryCombo->count() > 0) {
            selfGuard->m_targetBinaryCombo->setCurrentIndex(0);
        } else {
            selfGuard->m_targetBinaryCombo->setCurrentText(prevText);
        }
    });
    if (!wsRoot.isEmpty() && QFileInfo::exists(wsRoot)) {
        auto cancelFlag = m_scanCancelled;
        m_binaryScanWatcher->setFuture(QtConcurrent::run([wsRoot, cancelFlag]() {
            return scanWorkspaceProjectBinaries(wsRoot, cancelFlag);
        }));
    }

    // Pre-select persisted workspace target or auto-fill with active toolbar / discovered ELF target.
    const QString savedTarget = QString::fromStdString(ps.targetBinary).trimmed();
    const QString savedCanon = QFileInfo(savedTarget).canonicalFilePath();
    const bool savedInWs = !savedCanon.isEmpty() && !wsCanon.isEmpty() &&
                           (savedCanon == wsCanon || savedCanon.startsWith(wsCanon + QLatin1Char('/')));
    // Honor saved target only if it exists and belongs to the active workspace (or no workspace discovery exists).
    if (!savedTarget.isEmpty() && QFileInfo::exists(savedTarget) &&
        (wsCanon.isEmpty() || savedInWs || m_targetBinaryCombo->count() == 0)) {
        int matchIdx = -1;
        // Locate matching candidate inside the pre-populated combo box by canonical path.
        for (int i = 0; i < m_targetBinaryCombo->count(); ++i) {
            if (QFileInfo(m_targetBinaryCombo->itemData(i).toString()).canonicalFilePath() == savedCanon) {
                matchIdx = i;
                break;
            }
        }
        // Prepend explicit saved path if it lies outside the auto-scanned build subdirectories.
        if (matchIdx < 0) {
            m_targetBinaryCombo->insertItem(0, savedTarget, savedTarget);
            matchIdx = 0;
        }
        m_targetBinaryCombo->setCurrentIndex(matchIdx);
    } else if (m_targetBinaryCombo->count() > 0) {
        // Default to active toolbar target or first discovered workspace executable.
        m_targetBinaryCombo->setCurrentIndex(0);
    } else {
        // Fall back to editable text when no runnable workspace binary is present yet.
        m_targetBinaryCombo->setCurrentText(savedTarget);
    }

    // Populate per-target program arguments, working directory (defaulting to workspace root), and MPI fields.
    auto resolveSelectedTarget = [this]() -> QString {
        const QString typed = m_targetBinaryCombo->currentText().trimmed();
        const int idx = m_targetBinaryCombo->currentIndex();
        if (idx >= 0 && m_targetBinaryCombo->itemText(idx) == typed) {
            const QString dataPath = m_targetBinaryCombo->itemData(idx).toString().trimmed();
            if (!dataPath.isEmpty()) return dataPath;
        }
        return typed;
    };
    const QString initTarget = resolveSelectedTarget();
    const QString savedArgs = !initTarget.isEmpty() ? cfg.programArgs(initTarget)
                                                    : (!ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments));
    m_binaryArguments->setText(savedArgs);
    connect(m_targetBinaryCombo, &QComboBox::currentIndexChanged, this, [this, resolveSelectedTarget](int) {
        const QString selected = resolveSelectedTarget();
        if (!selected.isEmpty()) m_binaryArguments->setText(gridlock::core::ConfigManager::instance().programArgs(selected));
    });
    const QString savedWd = QString::fromStdString(ps.workingDirectory).trimmed();
    m_workingDirectory->setText((!savedWd.isEmpty() && QFileInfo(savedWd).isDir()) ? savedWd : wsRoot);
    const int initRanks = ps.mpiRanks > 0 ? ps.mpiRanks : (parentRankSpin ? parentRankSpin->value() : cfg.defaultRanks());
    m_mpiRanksSpin->setValue((std::max)(1, initRanks));
    m_mpiArgsEdit->setText(ps.mpiArgs);
    if (m_buildProfileCombo) {
        const int pIdx = m_buildProfileCombo->findText(ps.buildProfile, Qt::MatchFixedString);
        m_buildProfileCombo->setCurrentIndex(pIdx >= 0 ? pIdx : 0);
    }
    if (m_buildDirectoryEdit) {
        m_buildDirectoryEdit->setText(ps.buildDirectory);
    }
    if (m_envEditor) {
        m_envEditor->setSerializedEnvironment(QString::fromStdString(ps.environmentVariables));
    }

    // Wire workspace-aware executable picker to target combo box.
    connect(m_targetBrowseBtn, &QPushButton::clicked, this, [this, wsRoot]() {
        const QString wd = m_workingDirectory->text().trimmed();
        const QString seed = (!wd.isEmpty() && QFileInfo(wd).isDir()) ? wd : wsRoot;
        const QString picked = FileDialogHelper::getOpenFileName(
            this, QStringLiteral("Select Target Executable"), seed, QStringLiteral("Executables (*);;All Files (*)"));
        if (!picked.isEmpty()) {
            m_targetBinaryCombo->setCurrentText(picked);
            m_binaryArguments->setText(gridlock::core::ConfigManager::instance().programArgs(picked));
        }
    });
    // Wire workspace-aware folder picker to working directory input.
    connect(m_workingDirBrowseBtn, &QPushButton::clicked, this, [this, wsRoot]() {
        const QString wd = m_workingDirectory->text().trimmed();
        const QString seed = (!wd.isEmpty() && QFileInfo(wd).isDir()) ? wd : wsRoot;
        const QString picked = FileDialogHelper::getExistingDirectory(
            this, QStringLiteral("Select Working Directory"), seed);
        if (!picked.isEmpty()) m_workingDirectory->setText(picked);
    });
    connect(m_buildDirBrowseBtn, &QPushButton::clicked, this, [this, wsRoot]() {
        const QString picked = FileDialogHelper::getExistingDirectory(
            this, QStringLiteral("Select Build Directory"), wsRoot);
        if (!picked.isEmpty() && m_buildDirectoryEdit) m_buildDirectoryEdit->setText(picked);
    });
}

/**
 * @brief Serializes form inputs back to ConfigManager and synchronizes MainWindow toolbar controls.
 */
void ProjectSettingsDialog::accept() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    auto ps = cfg.loadProjectSettings();
    // Resolve typed text vs combo user data, normalizing relative binary paths against working directory.
    const QString typedTarget = m_targetBinaryCombo->currentText().trimmed();
    QString chosenTarget = typedTarget;
    const int curIdx = m_targetBinaryCombo->currentIndex();
    if (curIdx >= 0 && m_targetBinaryCombo->itemText(curIdx) == typedTarget) {
        const QString dataPath = m_targetBinaryCombo->itemData(curIdx).toString().trimmed();
        if (!dataPath.isEmpty()) chosenTarget = dataPath;
    }
    // Fall back to workspace root when the user leaves Working Directory empty.
    QString wd = m_workingDirectory->text().trimmed();
    if (wd.isEmpty()) wd = FileDialogHelper::resolveDefaultDirectory(cfg.workspacePath());
    if (!chosenTarget.isEmpty() && !QDir::isAbsolutePath(chosenTarget) && !wd.isEmpty()) {
        const QString candidate = QDir(wd).filePath(chosenTarget);
        if (QFileInfo::exists(candidate)) chosenTarget = QFileInfo(candidate).absoluteFilePath();
    }

    // Persist updated project execution parameters into `.gridlock/settings.toml` (target-scoped args).
    ps.targetBinary = chosenTarget.toStdString();
    ps.targetArguments = m_binaryArguments->text().trimmed();
    ps.programArguments = ps.targetArguments.toStdString();
    ps.workingDirectory = wd.toStdString();
    ps.mpiRanks = m_mpiRanksSpin->value();
    ps.mpiArgs = m_mpiArgsEdit->text().trimmed();
    if (m_buildProfileCombo) ps.buildProfile = m_buildProfileCombo->currentText().trimmed();
    if (m_buildDirectoryEdit) ps.buildDirectory = m_buildDirectoryEdit->text().trimmed();
    if (m_envEditor) {
        ps.environmentVariables = m_envEditor->serializedEnvironment().toStdString();
    }
    cfg.saveProjectSettings(ps);
    if (!chosenTarget.isEmpty()) cfg.setProgramArgs(chosenTarget, ps.targetArguments);

    // Persist Programmer's Calculator default bit-width and signed display settings.
    QSettings calcSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    if (m_calcWidthCombo) calcSettings.setValue(QStringLiteral("tools/calcDefaultWidth"), m_calcWidthCombo->currentData().toInt());
    if (m_calcSignedCheck) calcSettings.setValue(QStringLiteral("tools/calcDefaultSigned"), m_calcSignedCheck->isChecked());
    calcSettings.sync();

    // Mirror updated MPI rank count and flags into global DebuggerSettings defaults.
    auto ds = cfg.debuggerSettings();
    ds.defaultRanks = ps.mpiRanks;
    ds.mpiArgs = ps.mpiArgs;
    cfg.saveDebuggerSettings(ds);

    // Synchronize parent MainWindow toolbar rank spinbox and TARGET selector immediately.
    if (QWidget* parentWin = parentWidget()) {
        // Update main toolbar RANKS (-np) spinbox if present on the parent window.
        if (auto* rankSpin = parentWin->findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"))) {
            rankSpin->setValue(ps.mpiRanks);
        }
        // Update main toolbar TARGET selector combo box and trigger binary/DWARF loading on switch.
        if (auto* targetCombo = parentWin->findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"))) {
            if (!chosenTarget.isEmpty()) {
                const QString chosenCanon = QFileInfo(chosenTarget).canonicalFilePath();
                int matchIdx = -1;
                int openBinIdx = -1;
                // Search existing toolbar entries while tracking the sentinel Open Binary action index.
                for (int i = 0; i < targetCombo->count(); ++i) {
                    const QString data = targetCombo->itemData(i).toString();
                    if (data == QStringLiteral("__open_binary__")) { openBinIdx = i; continue; }
                    if (data == chosenTarget || (!chosenCanon.isEmpty() && QFileInfo(data).canonicalFilePath() == chosenCanon)) {
                        matchIdx = i;
                        break;
                    }
                }
                // Insert custom binary right before `Open ELF / Binary...` when not already listed.
                if (matchIdx < 0) {
                    const int insertAt = (openBinIdx >= 0) ? openBinIdx : targetCombo->count();
                    targetCombo->insertItem(insertAt, QFileInfo(chosenTarget).fileName(), chosenTarget);
                    matchIdx = insertAt;
                }
                // Activating the combo entry invokes MainWindow's connected selectTargetByName handler.
                targetCombo->setCurrentIndex(matchIdx);
            }
        }
    }
    QDialog::accept();
}

}  // namespace gridlock::ui
