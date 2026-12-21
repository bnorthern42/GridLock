/**
 * @file PreferencesGitPage.cpp
 * @brief Implementation of PreferencesGitPage and safe `.git/info/exclude` file synchronization.
 */

#include "PreferencesGitPage.hpp"
#include "PreferencesFormHelpers.hpp"

#include "../../utils/FileDialogHelper.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

using namespace prefs_detail;

namespace {

constexpr const char* kKeyLocalExcludePatterns = "git/local_exclude_patterns";
const QString kManagedBeginMarker = QStringLiteral("# >>> GridLock local excludes");
const QString kManagedEndMarker = QStringLiteral("# <<< GridLock local excludes");

QStringList normalizePatterns(const QStringList& raw) {
  QStringList out;
  QSet<QString> seen;
  for (const QString& item : raw) {
    const QString trimmed = item.trimmed();
    if (trimmed.isEmpty() || seen.contains(trimmed)) continue;
    seen.insert(trimmed);
    out.push_back(trimmed);
  }
  return out;
}

QString resolveGitDir(const QString& workspaceDir) {
  const QString cleaned = workspaceDir.trimmed();
  if (cleaned.isEmpty()) return {};
  QDir dir(cleaned);
  if (!dir.exists()) return {};

  for (int depth = 0; depth < 32; ++depth) {
    const QString dotGitPath = dir.filePath(QStringLiteral(".git"));
    const QFileInfo fi(dotGitPath);
    if (fi.exists()) {
      if (fi.isDir()) {
        return fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath();
      }
      if (fi.isFile()) {
        QFile f(dotGitPath);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
          const QString firstLine = QString::fromUtf8(f.readLine()).trimmed();
          static const QString kGitDirPrefix = QStringLiteral("gitdir:");
          if (firstLine.startsWith(kGitDirPrefix, Qt::CaseInsensitive)) {
            const QString rawTarget = firstLine.mid(kGitDirPrefix.size()).trimmed();
            const QFileInfo targetInfo(QDir::isAbsolutePath(rawTarget) ? rawTarget
                                                                       : dir.filePath(rawTarget));
            if (targetInfo.exists() && targetInfo.isDir()) {
              return targetInfo.canonicalFilePath().isEmpty() ? targetInfo.absoluteFilePath()
                                                              : targetInfo.canonicalFilePath();
            }
          }
        }
      }
    }
    if (!dir.cdUp()) break;
  }
  return {};
}

}  // namespace

QString PreferencesGitPage::resolveGitInfoExcludePath(const QString& workspaceDir) {
  const QString gitDir = resolveGitDir(workspaceDir);
  if (gitDir.isEmpty()) return {};
  return QDir(gitDir).filePath(QStringLiteral("info/exclude"));
}

QStringList PreferencesGitPage::parseManagedExcludePatterns(const QString& fileContent) {
  QString normalized = fileContent;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

  const QStringList lines = normalized.split(QLatin1Char('\n'));
  bool inManaged = false;
  QStringList out;
  for (const QString& line : lines) {
    const QString trimmed = line.trimmed();
    if (trimmed == kManagedBeginMarker) {
      inManaged = true;
      continue;
    }
    if (trimmed == kManagedEndMarker) {
      inManaged = false;
      continue;
    }
    if (inManaged && !trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#'))) {
      out.push_back(trimmed);
    }
  }
  return normalizePatterns(out);
}

QString PreferencesGitPage::mergeExcludeFileContent(const QString& existingContent,
                                                    const QStringList& desiredPatterns) {
  QString normalized = existingContent;
  normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));

  QStringList preservedLines;
  QSet<QString> existingUnmanagedPatterns;
  if (!normalized.isEmpty()) {
    const QStringList lines = normalized.split(QLatin1Char('\n'));
    bool inManaged = false;
    for (const QString& line : lines) {
      const QString trimmed = line.trimmed();
      if (trimmed == kManagedBeginMarker) {
        inManaged = true;
        continue;
      }
      if (trimmed == kManagedEndMarker) {
        inManaged = false;
        continue;
      }
      if (!inManaged) {
        preservedLines.push_back(line);
        if (!trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#'))) {
          existingUnmanagedPatterns.insert(trimmed);
        }
      }
    }
  }

  // Trim trailing blank lines from preserved section so managed block spacing stays tidy.
  while (!preservedLines.isEmpty() && preservedLines.last().trimmed().isEmpty()) {
    preservedLines.removeLast();
  }

  const QStringList uniqueDesired = normalizePatterns(desiredPatterns);
  QStringList managedToWrite;
  for (const QString& pat : uniqueDesired) {
    if (!existingUnmanagedPatterns.contains(pat)) {
      managedToWrite.push_back(pat);
    }
  }

  QStringList finalLines = preservedLines;
  if (!managedToWrite.isEmpty()) {
    if (!finalLines.isEmpty()) {
      finalLines.push_back(QString());
    }
    finalLines.push_back(kManagedBeginMarker);
    for (const QString& pat : managedToWrite) {
      finalLines.push_back(pat);
    }
    finalLines.push_back(kManagedEndMarker);
  }

  if (finalLines.isEmpty()) return QString();
  return finalLines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

bool PreferencesGitPage::writeExcludePatternsToRepo(const QString& workspaceDir,
                                                    const QStringList& patterns,
                                                    QString* outError,
                                                    QString* outExcludePath) {
  const QString excludePath = resolveGitInfoExcludePath(workspaceDir);
  if (outExcludePath) *outExcludePath = excludePath;
  if (excludePath.isEmpty()) {
    if (outError) *outError = tr("No active Git repository detected.");
    return false;
  }

  const QFileInfo fi(excludePath);
  if (!QDir().mkpath(fi.absolutePath())) {
    if (outError) {
      *outError = tr("Could not create directory '%1'.").arg(fi.absolutePath());
    }
    return false;
  }

  QString existingContent;
  QFile readFile(excludePath);
  if (readFile.exists()) {
    if (!readFile.open(QIODevice::ReadOnly)) {
      if (outError) *outError = tr("Could not read '%1': %2").arg(excludePath, readFile.errorString());
      return false;
    }
    existingContent = QString::fromUtf8(readFile.readAll());
    readFile.close();
  }

  const QString merged = mergeExcludeFileContent(existingContent, patterns);
  QFile writeFile(excludePath);
  if (!writeFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (outError) {
      *outError = tr("Could not write '%1': %2").arg(excludePath, writeFile.errorString());
    }
    return false;
  }
  const QByteArray bytes = merged.toUtf8();
  if (writeFile.write(bytes) != bytes.size()) {
    if (outError) *outError = tr("Incomplete write to '%1'.").arg(excludePath);
    return false;
  }
  writeFile.close();
  return true;
}

PreferencesGitPage::PreferencesGitPage(const QString& activeWorkspaceDir, QWidget* parent)
    : QWidget(parent), m_workspaceDir(activeWorkspaceDir) {
  setObjectName(QStringLiteral("PreferencesGitPage"));
  auto* form = createStandardPageForm(this, tr("<b>Git &amp; Version Control</b>"));

  // --- Section 1: General VCS Integration ---
  m_showVcsBadgeCheck =
      new QCheckBox(tr("Show workspace VCS branch badge in the status bar"), this);
  m_showVcsBadgeCheck->setObjectName(QStringLiteral("gitShowStatusBadgeCheck"));
  m_showVcsBadgeCheck->setAccessibleName(tr("Show workspace VCS branch badge in the status bar"));
  m_showVcsBadgeCheck->setToolTip(
      tr("Display the active repository branch or bookmark in the bottom status bar."));
  form->addRow(QString(), m_showVcsBadgeCheck);

  auto* vcsRow = new QWidget(this);
  auto* vcsLay = new QHBoxLayout(vcsRow);
  vcsLay->setContentsMargins(0, 0, 0, 0);
  vcsLay->setSpacing(6);
  m_vcsExecutableEdit = new QLineEdit(vcsRow);
  m_vcsExecutableEdit->setObjectName(QStringLiteral("gitVcsExecutableEdit"));
  m_vcsExecutableEdit->setAccessibleName(tr("Git or VCS executable path override"));
  m_vcsExecutableEdit->setPlaceholderText(tr("Auto-detect git on PATH"));
  m_vcsExecutableEdit->setToolTip(
      tr("Optional explicit path to the Git or VCS CLI binary (leave blank to auto-detect on PATH)."));
  m_vcsBrowseBtn = new QPushButton(tr("Browse..."), vcsRow);
  m_vcsBrowseBtn->setObjectName(QStringLiteral("gitVcsExecutableBrowseBtn"));
  m_vcsBrowseBtn->setAccessibleName(tr("Browse for Git or VCS executable"));
  connect(m_vcsBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString picked = FileDialogHelper::getOpenFileName(
        this, tr("Select Git / VCS Executable"),
        m_vcsExecutableEdit ? m_vcsExecutableEdit->text() : QString());
    if (!picked.isEmpty() && m_vcsExecutableEdit) m_vcsExecutableEdit->setText(picked);
  });
  vcsLay->addWidget(m_vcsExecutableEdit, 1);
  vcsLay->addWidget(m_vcsBrowseBtn);
  form->addRow(tr("Git / VCS Executable:"), vcsRow);

  // --- Section 2: Local Excludes (.git/info/exclude) ---
  auto* excludeGroup = new QGroupBox(tr("Local Ignore Patterns (.git/info/exclude)"), this);
  excludeGroup->setObjectName(QStringLiteral("gitLocalExcludeGroup"));
  auto* exLay = new QVBoxLayout(excludeGroup);
  exLay->setContentsMargins(10, 12, 10, 10);
  exLay->setSpacing(8);

  m_excludePathLabel = new QLabel(excludeGroup);
  m_excludePathLabel->setObjectName(QStringLiteral("gitExcludePathLabel"));
  m_excludePathLabel->setWordWrap(true);
  m_excludePathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_excludePathLabel->setProperty("role", QStringLiteral("formNote"));
  exLay->addWidget(m_excludePathLabel);

  auto* addRow = new QHBoxLayout();
  addRow->setContentsMargins(0, 0, 0, 0);
  addRow->setSpacing(6);
  m_patternEdit = new QLineEdit(excludeGroup);
  m_patternEdit->setObjectName(QStringLiteral("gitExcludePatternEdit"));
  m_patternEdit->setAccessibleName(tr("New local ignore pattern"));
  m_patternEdit->setPlaceholderText(tr("Enter pattern (e.g. *.local, build-debug/, .scratch/)"));
  m_patternEdit->setToolTip(
      tr("Glob pattern written to .git/info/exclude without modifying tracked .gitignore."));
  m_addPatternBtn = new QPushButton(tr("Add"), excludeGroup);
  m_addPatternBtn->setObjectName(QStringLiteral("gitExcludeAddBtn"));
  m_addPatternBtn->setAccessibleName(tr("Add local ignore pattern"));
  m_addPatternBtn->setAutoDefault(false);
  m_addPatternBtn->setEnabled(false);
  connect(m_patternEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
    if (m_addPatternBtn) m_addPatternBtn->setEnabled(!text.trimmed().isEmpty());
  });
  connect(m_addPatternBtn, &QPushButton::clicked, this, [this]() {
    if (!m_patternEdit) return;
    addExcludePattern(m_patternEdit->text());
    m_patternEdit->clear();
    m_patternEdit->setFocus();
  });
  m_patternEdit->installEventFilter(this);
  addRow->addWidget(m_patternEdit, 1);
  addRow->addWidget(m_addPatternBtn);
  exLay->addLayout(addRow);

  m_patternList = new QListWidget(excludeGroup);
  m_patternList->setObjectName(QStringLiteral("gitExcludePatternList"));
  m_patternList->setAccessibleName(tr("Local Git ignore patterns list"));
  m_patternList->setSelectionMode(QAbstractItemView::ExtendedSelection);
  const int listMinH = (std::max)(120, QFontMetrics(core::ThemeManager::uiFont()).lineSpacing() * 6 + 12);
  m_patternList->setMinimumHeight(listMinH);
  connect(m_patternList, &QListWidget::itemSelectionChanged, this,
          &PreferencesGitPage::updateRemoveButtonState);
  auto* delShortcut = new QShortcut(QKeySequence::Delete, m_patternList);
  delShortcut->setContext(Qt::WidgetShortcut);
  connect(delShortcut, &QShortcut::activated, this, &PreferencesGitPage::removeSelectedPatterns);
  exLay->addWidget(m_patternList, 1);

  auto* btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 0, 0, 0);
  btnRow->setSpacing(6);
  m_removePatternBtn = new QPushButton(tr("Remove"), excludeGroup);
  m_removePatternBtn->setObjectName(QStringLiteral("gitExcludeRemoveBtn"));
  m_removePatternBtn->setAccessibleName(tr("Remove selected local ignore patterns"));
  m_removePatternBtn->setEnabled(false);
  m_removePatternBtn->setAutoDefault(false);
  connect(m_removePatternBtn, &QPushButton::clicked, this,
          &PreferencesGitPage::removeSelectedPatterns);

  m_applyToRepoBtn = new QPushButton(tr("Apply to Current Repo"), excludeGroup);
  m_applyToRepoBtn->setObjectName(QStringLiteral("gitExcludeApplyRepoBtn"));
  m_applyToRepoBtn->setAccessibleName(tr("Write local ignore patterns to current repository .git/info/exclude"));
  m_applyToRepoBtn->setAutoDefault(false);
  connect(m_applyToRepoBtn, &QPushButton::clicked, this, [this]() {
    (void)applyExcludesToCurrentRepo();
  });

  btnRow->addWidget(m_removePatternBtn);
  btnRow->addStretch(1);
  btnRow->addWidget(m_applyToRepoBtn);
  exLay->addLayout(btnRow);

  m_statusLabel = new QLabel(excludeGroup);
  m_statusLabel->setObjectName(QStringLiteral("gitExcludeStatusLabel"));
  m_statusLabel->setWordWrap(true);
  m_statusLabel->setProperty("role", QStringLiteral("formNote"));
  m_statusLabel->setVisible(false);
  exLay->addWidget(m_statusLabel);

  form->addRow(excludeGroup);
  addFormNote(
      this, form,
      tr("Local ignore patterns are saved in user defaults and synced only to the repository's "
         "private .git/info/exclude file. Tracked .gitignore files are never modified."));

  loadFromSettings();
  reloadStyle();
}

void PreferencesGitPage::setActiveWorkspaceDirectory(const QString& workspaceDir) {
  m_workspaceDir = workspaceDir;
  refreshRepoStateUi();
  if (!m_excludeFilePath.isEmpty()) {
    QFile f(m_excludeFilePath);
    if (f.open(QIODevice::ReadOnly)) {
      QStringList merged = localExcludePatterns();
      merged.append(parseManagedExcludePatterns(QString::fromUtf8(f.readAll())));
      setPatternList(normalizePatterns(merged));
    }
  }
}

bool PreferencesGitPage::showVcsStatusBadge() const {
  return !m_showVcsBadgeCheck || m_showVcsBadgeCheck->isChecked();
}

QString PreferencesGitPage::vcsExecutablePath() const {
  return m_vcsExecutableEdit ? m_vcsExecutableEdit->text().trimmed() : QString();
}

QStringList PreferencesGitPage::localExcludePatterns() const {
  QStringList out;
  if (!m_patternList) return out;
  out.reserve(m_patternList->count());
  for (int i = 0; i < m_patternList->count(); ++i) {
    if (const QListWidgetItem* item = m_patternList->item(i)) {
      const QString t = item->text().trimmed();
      if (!t.isEmpty()) out.push_back(t);
    }
  }
  return normalizePatterns(out);
}

void PreferencesGitPage::addExcludePattern(const QString& rawPattern) {
  const QString trimmed = rawPattern.trimmed();
  if (trimmed.isEmpty() || !m_patternList) return;
  for (int i = 0; i < m_patternList->count(); ++i) {
    if (m_patternList->item(i)->text().trimmed() == trimmed) {
      m_patternList->setCurrentRow(i);
      return;
    }
  }
  m_patternList->addItem(trimmed);
  m_patternList->setCurrentRow(m_patternList->count() - 1);
  updateRemoveButtonState();
}

void PreferencesGitPage::removeSelectedPatterns() {
  if (!m_patternList) return;
  const QList<QListWidgetItem*> selected = m_patternList->selectedItems();
  for (QListWidgetItem* item : selected) {
    delete m_patternList->takeItem(m_patternList->row(item));
  }
  updateRemoveButtonState();
}

bool PreferencesGitPage::applyExcludesToCurrentRepo() {
  QString err;
  QString outPath;
  const QStringList patterns = localExcludePatterns();
  const bool ok = writeExcludePatternsToRepo(m_workspaceDir, patterns, &err, &outPath);
  if (m_statusLabel) {
    m_statusLabel->setVisible(true);
    if (ok) {
      m_statusLabel->setProperty("role", QStringLiteral("formNote"));
      m_statusLabel->setText(
          tr("Updated %1 with %2 local pattern(s).").arg(outPath).arg(patterns.size()));
    } else {
      m_statusLabel->setProperty("role", QStringLiteral("warning"));
      m_statusLabel->setText(err);
    }
    if (QStyle* st = m_statusLabel->style()) {
      st->unpolish(m_statusLabel);
      st->polish(m_statusLabel);
    }
  }
  return ok;
}

void PreferencesGitPage::loadFromSettings() {
  const auto& cfg = core::ConfigManager::instance();
  if (m_showVcsBadgeCheck) m_showVcsBadgeCheck->setChecked(cfg.showVcsStatusBadge());
  if (m_vcsExecutableEdit) m_vcsExecutableEdit->setText(cfg.vcsExecutablePath());

  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  QStringList patterns =
      s.value(QString::fromLatin1(kKeyLocalExcludePatterns)).toStringList();

  refreshRepoStateUi();
  if (!m_excludeFilePath.isEmpty()) {
    QFile f(m_excludeFilePath);
    if (f.open(QIODevice::ReadOnly)) {
      patterns.append(parseManagedExcludePatterns(QString::fromUtf8(f.readAll())));
    }
  }
  setPatternList(normalizePatterns(patterns));
}

void PreferencesGitPage::applySettings() {
  auto& cfg = core::ConfigManager::instance();
  cfg.setShowVcsStatusBadge(showVcsStatusBadge());
  cfg.setVcsExecutablePath(vcsExecutablePath());

  const QStringList patterns = localExcludePatterns();
  QSettings s(core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QString::fromLatin1(kKeyLocalExcludePatterns), patterns);
  s.sync();

  if (!m_excludeFilePath.isEmpty()) {
    (void)applyExcludesToCurrentRepo();
  }
}

bool PreferencesGitPage::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_patternEdit && event && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) &&
        !m_patternEdit->text().trimmed().isEmpty()) {
      addExcludePattern(m_patternEdit->text());
      m_patternEdit->clear();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PreferencesGitPage::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  setFont(uiF);
  if (m_patternList) {
    m_patternList->setFont(codeF);
    const int itemMinH = (std::max)(22, QFontMetrics(codeF).height() + 6);
    const int listMinH = (std::max)(120, QFontMetrics(uiF).lineSpacing() * 6 + 12);
    m_patternList->setMinimumHeight(listMinH);
    m_patternList->setStyleSheet(
        QStringLiteral(
            "QListWidget#gitExcludePatternList { background-color: %1; color: %2; "
            "border: 1px solid %3; border-radius: 4px; padding: 2px; }"
            "QListWidget#gitExcludePatternList::item { padding: 3px 6px; min-height: %6px; }"
            "QListWidget#gitExcludePatternList::item:hover { background-color: %7; color: %2; }"
            "QListWidget#gitExcludePatternList::item:selected { background-color: %4; color: %5; }"
            "QListWidget#gitExcludePatternList:focus { border: 1.5px solid %4; }")
            .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, pal.accentTextHex,
                 QString::number(itemMinH), pal.hoverHex));
  }
}

void PreferencesGitPage::refreshRepoStateUi() {
  m_excludeFilePath = resolveGitInfoExcludePath(m_workspaceDir);
  const bool hasRepo = !m_excludeFilePath.isEmpty();
  if (m_excludePathLabel) {
    if (hasRepo) {
      m_excludePathLabel->setText(tr("Active repository exclude file: %1").arg(m_excludeFilePath));
      m_excludePathLabel->setToolTip(m_excludeFilePath);
    } else {
      m_excludePathLabel->setText(
          tr("No active Git repository open. Patterns are saved as user defaults and can be "
             "applied once a Git workspace is opened."));
      m_excludePathLabel->setToolTip(
          tr("Open a workspace containing a .git directory to sync directly to .git/info/exclude."));
    }
  }
  if (m_applyToRepoBtn) {
    m_applyToRepoBtn->setEnabled(hasRepo);
    m_applyToRepoBtn->setToolTip(
        hasRepo ? tr("Write managed patterns into %1 immediately.").arg(m_excludeFilePath)
                : tr("Open a Git repository workspace to apply patterns to .git/info/exclude."));
  }
}

void PreferencesGitPage::updateRemoveButtonState() {
  if (!m_removePatternBtn || !m_patternList) return;
  m_removePatternBtn->setEnabled(!m_patternList->selectedItems().isEmpty());
}

void PreferencesGitPage::setPatternList(const QStringList& patterns) {
  if (!m_patternList) return;
  m_patternList->clear();
  for (const QString& pat : patterns) {
    m_patternList->addItem(pat);
  }
  updateRemoveButtonState();
}

}  // namespace gridlock::ui
