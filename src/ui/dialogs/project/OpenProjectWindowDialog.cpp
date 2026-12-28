/**
 * @file OpenProjectWindowDialog.cpp
 * @brief Implementation of OpenProjectWindowDialog ("This Window" / "New Window" / "Cancel").
 */

#include "OpenProjectWindowDialog.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QVBoxLayout>

namespace gridlock::ui {

OpenProjectWindowDialog::OpenProjectWindowDialog(const QString& targetWorkspacePath,
                                                 QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("openProjectWindowDialog"));
  setWindowTitle(tr("Open Project"));
  setAccessibleName(tr("Open Project Window Choice"));
  setModal(true);
  setMinimumWidth(440);

  const QString cleanPath = QDir::cleanPath(targetWorkspacePath.trimmed());
  const QString projectName = QFileInfo(cleanPath).fileName().isEmpty()
                                  ? cleanPath
                                  : QFileInfo(cleanPath).fileName();

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(20, 18, 20, 16);
  layout->setSpacing(12);

  m_titleLabel = new QLabel(
      tr("Where would you like to open <b>%1</b>?").arg(projectName.toHtmlEscaped()), this);
  m_titleLabel->setObjectName(QStringLiteral("openProjectTitleLabel"));
  m_titleLabel->setWordWrap(true);
  layout->addWidget(m_titleLabel);

  m_pathLabel = new QLabel(cleanPath, this);
  m_pathLabel->setObjectName(QStringLiteral("openProjectPathLabel"));
  m_pathLabel->setWordWrap(true);
  m_pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(m_pathLabel);

  m_dontAskCheck = new QCheckBox(tr("Do not ask again (remember my choice in Preferences)"), this);
  m_dontAskCheck->setObjectName(QStringLiteral("openProjectDontAskCheck"));
  m_dontAskCheck->setAccessibleName(tr("Do not ask again"));
  m_dontAskCheck->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  m_dontAskCheck->setToolTip(
      tr("Save this choice to Preferences -> Behavior -> Open project in. Canceling never saves this option."));
  layout->addWidget(m_dontAskCheck);

  auto* btnRow = new QHBoxLayout();
  btnRow->setSpacing(8);
  btnRow->addStretch(1);

  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("openProjectCancelBtn"));
  m_cancelBtn->setAccessibleName(tr("Cancel opening project"));
  m_cancelBtn->setAutoDefault(false);
  connect(m_cancelBtn, &QPushButton::clicked, this, [this]() {
    m_choice = Choice::Cancel;
    reject();
  });
  btnRow->addWidget(m_cancelBtn);

  m_thisWindowBtn = new QPushButton(tr("This Window"), this);
  m_thisWindowBtn->setObjectName(QStringLiteral("openProjectThisWindowBtn"));
  m_thisWindowBtn->setAccessibleName(tr("Open project in this window"));
  m_thisWindowBtn->setAutoDefault(false);
  connect(m_thisWindowBtn, &QPushButton::clicked, this, [this]() {
    m_choice = Choice::ThisWindow;
    accept();
  });
  btnRow->addWidget(m_thisWindowBtn);

  m_newWindowBtn = new QPushButton(tr("New Window"), this);
  m_newWindowBtn->setObjectName(QStringLiteral("openProjectNewWindowBtn"));
  m_newWindowBtn->setAccessibleName(tr("Open project in a new window"));
  m_newWindowBtn->setDefault(true);
  connect(m_newWindowBtn, &QPushButton::clicked, this, [this]() {
    m_choice = Choice::NewWindow;
    accept();
  });
  btnRow->addWidget(m_newWindowBtn);

  layout->addLayout(btnRow);
  reloadStyle();
  m_newWindowBtn->setFocus();
}

void OpenProjectWindowDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);
  const QString titlePt = QString::number(uiF.pointSizeF() + 1.0, 'g', 4);

  setStyleSheet(QStringLiteral(
      "QDialog#openProjectWindowDialog { background-color: %1; color: %2; font-family: %7; font-size: %8pt; }"
      "QLabel#openProjectTitleLabel { color: %2; font-size: %9pt; background: transparent; }"
      "QLabel#openProjectPathLabel { color: %5; background-color: %3; border: 1px solid %4; "
      "  border-radius: 4px; padding: 6px 8px; }"
      "QCheckBox#openProjectDontAskCheck { color: %2; spacing: 6px; border: 1.5px solid transparent; border-radius: 3px; padding: 1px 3px; }"
      "QCheckBox#openProjectDontAskCheck:focus { border: 1.5px solid %6; border-radius: 3px; padding: 1px 3px; }"
      "QPushButton { background-color: %3; color: %2; border: 1px solid %4; border-radius: 4px; "
      "  padding: 5px 14px; font-family: %7; font-size: %8pt; }"
      "QPushButton:hover { border-color: %6; }"
      "QPushButton:focus { border: 1.5px solid %6; }"
      "QPushButton#openProjectNewWindowBtn { background-color: %6; color: %10; border: 1px solid %6; font-weight: 600; }"
      "QPushButton#openProjectNewWindowBtn:focus { border: 1.5px solid %2; }")
                    .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
                         pal.mutedTextHex, pal.accentHex, uiStack, uiPt, titlePt, pal.accentTextHex));
}

}  // namespace gridlock::ui
