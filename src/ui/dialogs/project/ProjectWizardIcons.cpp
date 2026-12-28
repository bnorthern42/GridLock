/**
 * @file ProjectWizardIcons.cpp
 * @brief Crisp theme-aware 16x16 template icons and category classification for ProjectWizard.
 */

#include "ProjectWizardIcons.hpp"

#include <QFont>
#include <QPainter>
#include <QPen>
#include <QPixmap>

namespace gridlock::ui::dialogs {

QString projectWizardCategoryForTemplate(core::ProjectTemplateId id) {
  switch (id) {
    case core::ProjectTemplateId::MpiCpp:
    case core::ProjectTemplateId::MpiC:
    case core::ProjectTemplateId::MpiOpenMpCpp:
    case core::ProjectTemplateId::MpiOpenMpC:
    case core::ProjectTemplateId::MpiFortran:
    case core::ProjectTemplateId::MpiOpenMpFortran:
    case core::ProjectTemplateId::OpenMpCpp:
    case core::ProjectTemplateId::OpenMpC:
    case core::ProjectTemplateId::OpenMpFortran:
    case core::ProjectTemplateId::PthreadsCpp:
    case core::ProjectTemplateId::PthreadsC:
      return QStringLiteral("Parallel & HPC");
    case core::ProjectTemplateId::Cpp23:
    case core::ProjectTemplateId::CApp:
      return QStringLiteral("C / C++");
    case core::ProjectTemplateId::FortranFpm:
      return QStringLiteral("Fortran");
    case core::ProjectTemplateId::AsmX86_64:
    case core::ProjectTemplateId::AsmArm64:
      return QStringLiteral("Assembly");
    case core::ProjectTemplateId::RustCargo:
    case core::ProjectTemplateId::OdinApp:
    case core::ProjectTemplateId::ZigApp:
      return QStringLiteral("Other Languages");
    case core::ProjectTemplateId::ImportExisting:
    case core::ProjectTemplateId::ExistingBinarySlurm:
      return QStringLiteral("Import & Existing");
    case core::ProjectTemplateId::Custom:
    default:
      return QStringLiteral("Custom Templates");
  }
}

QIcon makeProjectWizardBadgeIcon(const QString& tag,
                                 const QColor& bg,
                                 const core::managers::ThemeManager::ThemePalette& pal) {
  constexpr int kPx = 18;
  QPixmap pm(kPx * 2, kPx * 2);
  pm.setDevicePixelRatio(2.0);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  p.setBrush(bg);
  QColor borderCol(pal.contrastTextFor(bg.name()));
  borderCol.setAlpha(90);
  p.setPen(QPen(borderCol, 0.9));
  p.drawRoundedRect(QRectF(1.0, 1.0, kPx - 2.0, kPx - 2.0), 4.0, 4.0);

  QFont f = core::ThemeManager::uiFont();
  f.setPixelSize(8);
  f.setWeight(QFont::Bold);
  p.setFont(f);
  p.setPen(QColor(pal.contrastTextFor(bg.name())));
  p.drawText(QRectF(1.0, 1.0, kPx - 2.0, kPx - 2.0), Qt::AlignCenter, tag);

  return QIcon(pm);
}

QIcon makeProjectWizardTemplateIcon(core::ProjectTemplateId id,
                                    const core::managers::ThemeManager::ThemePalette& pal) {
  QString tag;
  QColor bg(pal.accentHex);
  const bool dark = pal.isDark;

  switch (id) {
    case core::ProjectTemplateId::MpiCpp:
    case core::ProjectTemplateId::MpiC:
    case core::ProjectTemplateId::MpiFortran:
      tag = QStringLiteral("HP");
      bg = QColor(pal.accentHex);
      break;
    case core::ProjectTemplateId::MpiOpenMpCpp:
    case core::ProjectTemplateId::MpiOpenMpC:
    case core::ProjectTemplateId::MpiOpenMpFortran:
      tag = QStringLiteral("HY");
      bg = dark ? QColor(0x8B, 0x5C, 0xF6) : QColor(0x6D, 0x28, 0xD9);
      break;
    case core::ProjectTemplateId::OpenMpCpp:
    case core::ProjectTemplateId::OpenMpC:
    case core::ProjectTemplateId::OpenMpFortran:
      tag = QStringLiteral("MP");
      bg = dark ? QColor(0x0D, 0x94, 0x88) : QColor(0x0F, 0x76, 0x6E);
      break;
    case core::ProjectTemplateId::PthreadsCpp:
    case core::ProjectTemplateId::PthreadsC:
      tag = QStringLiteral("PT");
      bg = dark ? QColor(0x25, 0x63, 0xEB) : QColor(0x1D, 0x4E, 0xD8);
      break;
    case core::ProjectTemplateId::Cpp23:
    case core::ProjectTemplateId::CApp:
      tag = QStringLiteral("C+");
      bg = QColor(pal.accentHex);
      break;
    case core::ProjectTemplateId::FortranFpm:
      tag = QStringLiteral("F9");
      bg = QColor(pal.infoHex);
      break;
    case core::ProjectTemplateId::RustCargo:
      tag = QStringLiteral("RS");
      bg = dark ? QColor(0xEA, 0x58, 0x0C) : QColor(0xC2, 0x41, 0x0C);
      break;
    case core::ProjectTemplateId::OdinApp:
      tag = QStringLiteral("OD");
      bg = dark ? QColor(0x02, 0x84, 0xC7) : QColor(0x03, 0x69, 0xA1);
      break;
    case core::ProjectTemplateId::ZigApp:
      tag = QStringLiteral("ZG");
      bg = QColor(pal.warningHex);
      break;
    case core::ProjectTemplateId::AsmX86_64:
    case core::ProjectTemplateId::AsmArm64:
      tag = QStringLiteral("AS");
      bg = QColor(pal.successHex);
      break;
    case core::ProjectTemplateId::ImportExisting:
      tag = QStringLiteral("IN");
      bg = QColor(pal.mutedTextHex);
      break;
    case core::ProjectTemplateId::ExistingBinarySlurm:
      tag = QStringLiteral("SL");
      bg = QColor(pal.mutedTextHex);
      break;
    case core::ProjectTemplateId::Custom:
    default:
      tag = QStringLiteral("CT");
      bg = dark ? QColor(0xA8, 0x55, 0xF7) : QColor(0x7E, 0x22, 0xCE);
      break;
  }

  return makeProjectWizardBadgeIcon(tag, bg, pal);
}

}  // namespace gridlock::ui::dialogs
