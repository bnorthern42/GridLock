/**
 * @file HpcConsoleFormatting.cpp
 * @brief Multi-distro CLI output parsers, Table/List/Raw rendering, and styling for HpcConsoleWidget.
 *
 * Implements native output parsers for `pacman`, `dnf4`/`dnf5`, `rpm`, `apt`/`dpkg`,
 * `zypper`, and `spack`/`eb`, colorized 6-column table and HTML card list rendering,
 * view-mode switching, and dark/light QSS combo-box styling.
 */

#include "HpcConsoleWidget.hpp"

#include <algorithm>

#include <QBrush>
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QHeaderView>
#include <QIcon>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTableWidgetItem>

#include "../../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

QIcon makeStatusBadgeIcon(const QColor& color, bool outlineOnly) {
    QPixmap pix(28, 28);
    pix.setDevicePixelRatio(2.0);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    if (outlineOnly) {
        p.setPen(QPen(color, 1.8));
        p.setBrush(Qt::NoBrush);
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
    }
    p.drawEllipse(QRectF(2.0, 2.0, 10.0, 10.0));
    return QIcon(pix);
}

QIcon makeAllPackagesBadgeIcon(const gridlock::core::ThemeManager::ThemePalette& pal) {
    QPixmap pix(28, 28);
    pix.setDevicePixelRatio(2.0);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor accent(pal.accentHex);
    QColor fill = accent;
    fill.setAlpha(pal.isDark ? 72 : 42);
    p.setPen(QPen(accent, 1.4));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(1.5, 1.5, 11.0, 11.0), 3.0, 3.0);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(QRectF(4.5, 4.5, 5.0, 5.0));
    return QIcon(pix);
}

QIcon makeBackendIcon(const gridlock::core::ThemeManager::ThemePalette& pal) {
    QPixmap pix(28, 28);
    pix.setDevicePixelRatio(2.0);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor stroke(pal.warningHex);
    QColor fill(pal.surfaceHex);
    fill.setAlpha(pal.isDark ? 160 : 190);
    p.setPen(QPen(stroke, 1.3));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(1.5, 1.5, 11.0, 11.0), 2.5, 2.5);
    p.setPen(Qt::NoPen);
    p.setBrush(stroke);
    p.drawRect(QRectF(4.0, 6.0, 6.0, 2.0));
    return QIcon(pix);
}

}  // namespace

/** @brief Parses native CLI output from a supported package manager into PackageRecord items. */
QVector<PackageRecord> HpcConsoleWidget::parsePackageManagerOutput(
    const QString& backend, const QString& rawOutput) const {
    QVector<PackageRecord> records;
    const QString pm = backend.trimmed().toLower();
    const QString defaultArch = QSysInfo::currentCpuArchitecture().isEmpty()
                                    ? QStringLiteral("x86_64")
                                    : QSysInfo::currentCpuArchitecture();
    const QStringList lines = rawOutput.split(QLatin1Char('\n'));

    // 1. Arch Linux / CachyOS pacman -Ss / pacman -Qs two-line format ("repo/name version [installed]").
    if (pm == QLatin1String("pacman")) {
        static const QRegularExpression pacHeaderRx(
            QStringLiteral("^([a-zA-Z0-9_+-]+)/([a-zA-Z0-9_.+-]+)\\s+([^\\s]+)(.*)$"));
        for (int i = 0; i < lines.size(); ++i) {
            const QRegularExpressionMatch m = pacHeaderRx.match(lines[i]);
            if (m.hasMatch()) {
                PackageRecord rec;
                rec.repository = m.captured(1).trimmed();
                rec.name = m.captured(2).trimmed();
                rec.version = m.captured(3).trimmed();
                rec.arch = defaultArch;
                const QString tail = m.captured(4);
                const bool isLocalRepo = rec.repository.compare(QStringLiteral("local"), Qt::CaseInsensitive) == 0;
                rec.status = (isLocalRepo || tail.contains(QStringLiteral("[installed"), Qt::CaseInsensitive))
                                 ? QStringLiteral("Installed")
                                 : QStringLiteral("Available");
                if (i + 1 < lines.size() && (lines[i + 1].startsWith(QLatin1Char(' ')) ||
                                             lines[i + 1].startsWith(QLatin1Char('\t')))) {
                    rec.description = lines[++i].trimmed();
                }
                records.append(rec);
            }
        }
        return records;
    }

    // 2. Fedora / RHEL DNF4, DNF5, and RPM pipe-delimited query formats.
    if (pm == QLatin1String("dnf") || pm == QLatin1String("rpm")) {
        static const QRegularExpression dnf4Rx(
            QStringLiteral("^\\s*([a-zA-Z0-9_.+-]+)\\.(x86_64|noarch|i686|aarch64|src)\\s*:\\s*(.+)$"));
        static const QRegularExpression dnf5Rx(
            QStringLiteral("^\\s*([a-zA-Z0-9_.+-]+)\\.(x86_64|noarch|i686|aarch64|src)(?:\\s*\\t\\s*|\\s{2,})(.+)$"));
        for (const QString& rawLine : lines) {
            const QString trimmed = rawLine.trimmed();
            if (trimmed.isEmpty() || trimmed.startsWith(QLatin1String("===")) ||
                trimmed.startsWith(QLatin1String("Last metadata")) ||
                trimmed.startsWith(QLatin1String("Matched fields")) ||
                trimmed.startsWith(QLatin1String("Updating and loading")) ||
                trimmed.startsWith(QLatin1String("Repositories loaded"))) {
                continue;
            }
            if (trimmed.contains(QLatin1Char('|'))) {
                const QStringList parts = trimmed.split(QLatin1Char('|'));
                if (parts.size() >= 6) {
                    records.append({parts[0].trimmed(), parts[1].trimmed(), parts[2].trimmed(),
                                    parts[3].trimmed(), parts[4].trimmed(), parts[5].trimmed()});
                    continue;
                }
            }
            QRegularExpressionMatch m = dnf4Rx.match(rawLine);
            if (!m.hasMatch()) m = dnf5Rx.match(rawLine);
            if (m.hasMatch()) {
                records.append({m.captured(1).trimmed(), QStringLiteral("repo"), m.captured(2).trimmed(),
                                QStringLiteral("dnf"), QStringLiteral("Available"), m.captured(3).trimmed()});
            }
        }
        return records;
    }

    // 3. Debian / Ubuntu apt-cache search and dpkg -l / dpkg-query formats.
    if (pm == QLatin1String("apt") || pm == QLatin1String("apt-cache") || pm == QLatin1String("dpkg")) {
        static const QRegularExpression dpkgRx(QStringLiteral("^ii\\s+([^\\s]+)\\s+([^\\s]+)\\s+([^\\s]+)\\s+(.+)$"));
        static const QRegularExpression aptRx(QStringLiteral("^([a-zA-Z0-9_.+-]+)\\s+-\\s+(.+)$"));
        for (const QString& rawLine : lines) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty()) continue;
            if (line.contains(QLatin1Char('|'))) {
                const QStringList parts = line.split(QLatin1Char('|'));
                if (parts.size() >= 6) {
                    records.append({parts[0].trimmed(), parts[1].trimmed(), parts[2].trimmed(),
                                    parts[3].trimmed(), parts[4].trimmed(), parts[5].trimmed()});
                    continue;
                }
            }
            const QRegularExpressionMatch dm = dpkgRx.match(line);
            if (dm.hasMatch()) {
                records.append({dm.captured(1).trimmed(), dm.captured(2).trimmed(), dm.captured(3).trimmed(),
                                QStringLiteral("dpkg"), QStringLiteral("Installed"), dm.captured(4).trimmed()});
                continue;
            }
            const QRegularExpressionMatch am = aptRx.match(line);
            if (am.hasMatch()) {
                records.append({am.captured(1).trimmed(), QStringLiteral("apt"), defaultArch,
                                QStringLiteral("apt"), QStringLiteral("Available"), am.captured(2).trimmed()});
            }
        }
        return records;
    }

    // 4. openSUSE / SLES zypper se -s pipe-delimited table format.
    if (pm == QLatin1String("zypper")) {
        for (const QString& rawLine : lines) {
            if (!rawLine.contains(QLatin1Char('|'))) continue;
            const QStringList cols = rawLine.split(QLatin1Char('|'));
            if (cols.size() < 6) continue;
            const QString sCol = cols[0].trimmed();
            const QString nameCol = cols[1].trimmed();
            if (nameCol.compare(QStringLiteral("Name"), Qt::CaseInsensitive) == 0 ||
                nameCol.startsWith(QLatin1Char('-'))) {
                continue;
            }
            const QString pkgType = cols[2].trimmed();
            const QString status = (sCol == QLatin1String("Installed") || sCol.contains(QLatin1Char('i'), Qt::CaseInsensitive))
                                       ? QStringLiteral("Installed")
                                       : QStringLiteral("Available");
            const QString desc = (pkgType == QLatin1String("package") || pkgType.isEmpty())
                                     ? QStringLiteral("%1 (%2)").arg(nameCol, pkgType.isEmpty() ? QStringLiteral("rpm") : pkgType)
                                     : cols[5].trimmed();
            records.append({nameCol, cols[3].trimmed(), cols[4].trimmed(), cols[5].trimmed(), status, desc});
        }
        return records;
    }

    // 5. Spack / EasyBuild specification lines (`pkg@version%compiler arch=...`).
    static const QRegularExpression spackRx(
        QStringLiteral("^([a-zA-Z0-9_.+-]+)(?:@([a-zA-Z0-9_.+-]+))?(?:%[a-zA-Z0-9_.+-]+)?(?:\\s+arch=([a-zA-Z0-9_+-]+))?\\s*$"));
    for (const QString& rawLine : lines) {
        if (rawLine.startsWith(QLatin1Char(' ')) || rawLine.startsWith(QLatin1Char('\t'))) {
            continue;
        }
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('=')) ||
            line.startsWith(QLatin1String("--")) || line.startsWith(QLatin1Char('['))) {
            continue;
        }
        const QRegularExpressionMatch sm = spackRx.match(line);
        if (sm.hasMatch()) {
            const QString repo = pm.isEmpty() ? QStringLiteral("spack") : pm;
            records.append({sm.captured(1).trimmed(),
                            sm.captured(2).isEmpty() ? QStringLiteral("latest") : sm.captured(2).trimmed(),
                            sm.captured(3).isEmpty() ? defaultArch : sm.captured(3).trimmed(),
                            repo,
                            line.contains(QLatin1Char('@')) ? QStringLiteral("Installed") : QStringLiteral("Available"),
                            QStringLiteral("HPC software module (%1)").arg(repo)});
        }
    }
    return records;
}

void HpcConsoleWidget::displayPackageRecords(const QVector<PackageRecord>& records, const QString& rawOutput) {
    m_allRecords = records;
    if (!rawOutput.isEmpty()) m_lastRawOutput = rawOutput;
    if (m_outputArea) m_outputArea->setPlainText(m_lastRawOutput);
    refreshFilteredViews();
}

/** @brief Re-renders m_packageTable and m_listBrowser applying active status and search filters. */
void HpcConsoleWidget::refreshFilteredViews() {
    if (!m_packageTable || !m_listBrowser) return;
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
    const int statusMode = m_statusFilterCombo ? m_statusFilterCombo->currentIndex() : 0;

    QVector<PackageRecord> filtered;
    for (const auto& rec : m_allRecords) {
        if (statusMode == 1 && rec.status.compare(QStringLiteral("Installed"), Qt::CaseInsensitive) != 0) continue;
        if (statusMode == 2 && rec.status.compare(QStringLiteral("Available"), Qt::CaseInsensitive) != 0) continue;
        if (!query.isEmpty() && !rec.name.contains(query, Qt::CaseInsensitive) &&
            !rec.description.contains(query, Qt::CaseInsensitive) &&
            !rec.repository.contains(query, Qt::CaseInsensitive)) {
            continue;
        }
        filtered.append(rec);
    }

    m_packageTable->setSortingEnabled(false);
    m_packageTable->setRowCount(filtered.size());
    m_visibleCount = filtered.size();
    QFont boldFont = m_packageTable->font();
    boldFont.setBold(true);

    auto makeCell = [&](const QString& text, const QString& hexColor, bool bold = false) {
        auto* item = new QTableWidgetItem(text);
        item->setForeground(QBrush(QColor(hexColor)));
        if (bold) item->setFont(boldFont);
        return item;
    };

    const auto pal = gridlock::core::ThemeManager::activePalette();
    for (int r = 0; r < filtered.size(); ++r) {
        const PackageRecord& rec = filtered[r];
        const bool isInstalled = rec.status.compare(QStringLiteral("Installed"), Qt::CaseInsensitive) == 0;
        m_packageTable->setItem(r, 0, makeCell(isInstalled ? QStringLiteral("● INSTALLED") : QStringLiteral("○ AVAILABLE"),
                                               isInstalled ? pal.successHex : pal.infoHex, true));
        m_packageTable->setItem(r, 1, makeCell(rec.name, pal.warningHex, true));
        m_packageTable->setItem(r, 2, makeCell(rec.version, pal.infoHex));
        m_packageTable->setItem(r, 3, makeCell(rec.arch, pal.accentHex));
        m_packageTable->setItem(r, 4, makeCell(rec.repository, pal.successHex));
        m_packageTable->setItem(r, 5, makeCell(rec.description, pal.textHex));
    }

    const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
    const QString codePt = QString::number(gridlock::core::ThemeManager::codeFont().pointSizeF(), 'g', 4);
    QString html = QStringLiteral("<html><body style='font-family:%1; font-size:%2pt; background-color:%3; color:%4;'>")
                       .arg(codeStack, codePt, pal.canvasHex, pal.textHex);
    for (const auto& rec : filtered) {
        const bool isInstalled = rec.status.compare(QStringLiteral("Installed"), Qt::CaseInsensitive) == 0;
        html += QStringLiteral(
                    "<div style='padding:5px 8px; border-bottom:1px solid %8;'>"
                    "<div><span style='color:%9;'>[%1]</span> <b style='color:%10;'>%2</b> "
                    "<span style='color:%11;'>%3</span> <span style='color:%12;'>(%4)</span> "
                    "<span style='color:%5; font-weight:700;'>[%6]</span></div>"
                    "<div style='color:%13; padding-left:14px; margin-top:2px;'>%7</div></div>")
                    .arg(rec.repository.toHtmlEscaped(), rec.name.toHtmlEscaped(),
                         rec.version.toHtmlEscaped(), rec.arch.toHtmlEscaped(),
                         isInstalled ? pal.successHex : pal.infoHex,
                         isInstalled ? QStringLiteral("INSTALLED") : QStringLiteral("AVAILABLE"),
                         rec.description.toHtmlEscaped(),
                         pal.borderHex, pal.accentHex, pal.warningHex, pal.infoHex,
                         pal.mutedTextHex, pal.textHex);
    }
    html += QStringLiteral("</body></html>");
    m_listBrowser->setHtml(html);

    if (m_countLabel && !m_searchInProgress) m_countLabel->setText(tr("%1 packages").arg(m_visibleCount));
}

std::optional<HpcConsoleWidget::PackageViewMode> HpcConsoleWidget::viewModeFromString(QStringView mode) noexcept {
    const QStringView norm = mode.trimmed();
    if (norm.compare(u"Table", Qt::CaseInsensitive) == 0) return PackageViewMode::Table;
    if (norm.compare(u"List", Qt::CaseInsensitive) == 0) return PackageViewMode::List;
    if (norm.compare(u"Raw", Qt::CaseInsensitive) == 0) return PackageViewMode::Raw;
    return std::nullopt;
}

QString HpcConsoleWidget::viewModeToString(PackageViewMode mode) {
    switch (mode) {
        case PackageViewMode::Table: return QStringLiteral("Table");
        case PackageViewMode::List:  return QStringLiteral("List");
        case PackageViewMode::Raw:   return QStringLiteral("Raw");
    }
    return QStringLiteral("Table");
}

void HpcConsoleWidget::setViewMode(PackageViewMode mode) {
    m_viewMode = mode;
    if (m_viewStack) {
        switch (mode) {
            case PackageViewMode::Table: m_viewStack->setCurrentIndex(0); break;
            case PackageViewMode::List:  m_viewStack->setCurrentIndex(1); break;
            case PackageViewMode::Raw:   m_viewStack->setCurrentIndex(2); break;
        }
    }
    if (m_tableModeBtn) m_tableModeBtn->setChecked(m_viewMode == PackageViewMode::Table);
    if (m_listModeBtn) m_listModeBtn->setChecked(m_viewMode == PackageViewMode::List);
    if (m_rawModeBtn) m_rawModeBtn->setChecked(m_viewMode == PackageViewMode::Raw);
}

void HpcConsoleWidget::setViewMode(const QString& mode) {
    setViewMode(viewModeFromString(mode).value_or(PackageViewMode::Table));
}

int HpcConsoleWidget::packageTableRowCount() const {
    return m_packageTable ? m_packageTable->rowCount() : 0;
}

int HpcConsoleWidget::visiblePackageCount() const {
    return m_packageTable ? m_packageTable->rowCount() : m_visibleCount;
}

void HpcConsoleWidget::rebuildToolbarIcons() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    if (m_backendCombo) {
        const QIcon backendIco = makeBackendIcon(pal);
        for (int i = 0; i < m_backendCombo->count(); ++i) {
            m_backendCombo->setItemIcon(i, backendIco);
        }
    }
    if (m_statusFilterCombo) {
        if (m_statusFilterCombo->count() > 0) {
            m_statusFilterCombo->setItemIcon(0, makeAllPackagesBadgeIcon(pal));
        }
        if (m_statusFilterCombo->count() > 1) {
            m_statusFilterCombo->setItemIcon(1, makeStatusBadgeIcon(QColor(pal.successHex), false));
        }
        if (m_statusFilterCombo->count() > 2) {
            m_statusFilterCombo->setItemIcon(2, makeStatusBadgeIcon(QColor(pal.infoHex), true));
        }
    }
}

/** @brief Applies modern dark/light themed QSS to package filter combo boxes, icons, buttons, and views. */
void HpcConsoleWidget::reloadStyle() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QFont uiF = gridlock::core::ThemeManager::uiFont();
    const QFont codeF = gridlock::core::ThemeManager::codeFont();
    const int ctrlH = (std::max)(24, QFontMetrics(uiF).height() + 6);
    const int rowH = (std::max)(22, QFontMetrics(uiF).height() + 6);
    const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
    const QString uiPt = QString::number(uiF.pointSizeF(), 'g', 4);

    const QColor surfCol(pal.isDark ? pal.surfaceHex : pal.canvasHex);
    const QColor accCol(pal.accentHex);
    const qreal softAlpha = pal.isDark ? 0.22 : 0.14;
    const QString softSelHex = QColor::fromRgbF(
                                   surfCol.redF() * (1.0 - softAlpha) + accCol.redF() * softAlpha,
                                   surfCol.greenF() * (1.0 - softAlpha) + accCol.greenF() * softAlpha,
                                   surfCol.blueF() * (1.0 - softAlpha) + accCol.blueF() * softAlpha)
                                   .name();
    const QString comboQss = QStringLiteral(
        "QComboBox#packageStatusFilterCombo, QComboBox#packageBackendCombo { background: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 1px 22px 1px 8px; text-align: left; font-family: %8; font-size: %9pt; font-weight: 600; min-height: %10px; }"
        "QComboBox#packageStatusFilterCombo:hover, QComboBox#packageBackendCombo:hover, QComboBox#packageStatusFilterCombo:focus, QComboBox#packageBackendCombo:focus { background: %4; border: 1px solid %5; color: %2; }"
        "QComboBox#packageStatusFilterCombo::drop-down, QComboBox#packageBackendCombo::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 18px; border-left: 1px solid %3; border-top-right-radius: 4px; border-bottom-right-radius: 4px; background: %6; }"
        "QComboBox#packageStatusFilterCombo::drop-down:hover, QComboBox#packageBackendCombo::drop-down:hover { background: %4; }"
        "QComboBox#packageStatusFilterCombo QAbstractItemView, QComboBox#packageBackendCombo QAbstractItemView { background-color: %6; border: 1px solid %3; border-radius: 6px; padding: 4px; padding-left: 4px; selection-background-color: %7; selection-color: %2; color: %2; font-family: %8; font-size: %9pt; outline: none; }"
        "QComboBox#packageStatusFilterCombo QAbstractItemView::item, QComboBox#packageBackendCombo QAbstractItemView::item { text-align: left; min-height: %10px; padding: 4px 10px; margin: 1px 2px; border: none; border-left: 2px solid transparent; border-radius: 4px; color: %2; }"
        "QComboBox#packageStatusFilterCombo QAbstractItemView::item:hover, QComboBox#packageBackendCombo QAbstractItemView::item:hover { background-color: %4; color: %2; border-left: 2px solid transparent; }"
        "QComboBox#packageStatusFilterCombo QAbstractItemView::item:selected, QComboBox#packageBackendCombo QAbstractItemView::item:selected { background-color: %7; color: %2; border: none; border-left: 2px solid %5; border-radius: 4px; font-weight: 600; }")
                                 .arg(pal.inputHex, pal.textHex, pal.borderHex, pal.hoverHex, pal.accentHex,
                                      pal.isDark ? pal.headerHex : pal.canvasHex, softSelHex,
                                      uiStack, uiPt, QString::number(ctrlH));
    if (m_statusFilterCombo) m_statusFilterCombo->setStyleSheet(comboQss);
    if (m_backendCombo) m_backendCombo->setStyleSheet(comboQss);

    const QString modeBtnQss = QStringLiteral(
        "QPushButton#packageModeBtn { background: %1; color: %2; border: 1px solid %3; "
        "border-radius: 2px; padding: 1px 8px; font-family: %9; font-size: %10pt; font-weight: 400; min-height: %11px; }"
        "QPushButton#packageModeBtn:hover { background: %4; color: %5; border-color: %6; }"
        "QPushButton#packageModeBtn:pressed { background: %3; color: %5; border-color: %6; }"
        "QPushButton#packageModeBtn:focus { border: 1.5px solid %6; outline: none; }"
        "QPushButton#packageModeBtn:checked { background: %7; color: %8; border: 1px solid %6; font-weight: 600; }"
        "QPushButton#packageModeBtn:disabled { background: %12; color: %13; border-color: %3; }")
                                   .arg(pal.headerHex, pal.mutedTextHex, pal.borderHex, pal.hoverHex,
                                        pal.textHex, pal.accentHex, pal.selectionBgHex, pal.selectionTextHex,
                                        uiStack)
                                   .arg(uiPt, QString::number(ctrlH), pal.disabledBgHex, pal.disabledTextHex);
    for (QPushButton* btn : {m_tableModeBtn, m_listModeBtn, m_rawModeBtn}) {
        if (!btn) continue;
        if (btn->objectName().isEmpty()) btn->setObjectName(QStringLiteral("packageModeBtn"));
        QString btnQss = modeBtnQss;
        btnQss.replace(QStringLiteral("packageModeBtn"), btn->objectName());
        btn->setStyleSheet(btnQss);
    }
    if (m_searchSubmitBtn) {
        const QString submitBtnQss = QStringLiteral(
            "QPushButton#packageSearchSubmitBtn { background: %1; color: %2; border: 1px solid %3; "
            "border-radius: 3px; padding: 1px 10px; font-family: %8; font-size: %9pt; font-weight: 600; min-height: %10px; }"
            "QPushButton#packageSearchSubmitBtn:hover { background: %4; color: %5; border-color: %3; }"
            "QPushButton#packageSearchSubmitBtn:pressed { background: %6; color: %7; border-color: %3; }"
            "QPushButton#packageSearchSubmitBtn:focus { border: 1.5px solid %3; outline: none; }"
            "QPushButton#packageSearchSubmitBtn:disabled { background: %11; color: %12; border-color: %13; }")
                                         .arg(pal.selectionBgHex, pal.selectionTextHex, pal.accentHex,
                                              pal.accentHex, pal.accentTextHex, pal.hoverHex, pal.textHex,
                                              uiStack, uiPt)
                                         .arg(QString::number(ctrlH), pal.disabledBgHex, pal.disabledTextHex, pal.borderHex);
        m_searchSubmitBtn->setStyleSheet(submitBtnQss);
    }
    for (QWidget* w : {static_cast<QWidget*>(m_searchEdit), static_cast<QWidget*>(m_refreshBtn),
                       static_cast<QWidget*>(m_clearBtn), static_cast<QWidget*>(m_backendCombo),
                       static_cast<QWidget*>(m_statusFilterCombo)}) {
        if (w) w->setMinimumHeight(ctrlH);
    }
    if (m_packageTable) {
        m_packageTable->verticalHeader()->setDefaultSectionSize(rowH);
        m_packageTable->setStyleSheet(QStringLiteral(
            "QTableWidget#packageManagerTable { background-color: %1; alternate-background-color: %2; color: %3; "
            "gridline-color: %4; border: none; }"
            "QTableWidget#packageManagerTable::item:selected { background-color: %5; color: %6; }"
            "QTableWidget#packageManagerTable QHeaderView::section { background-color: %7; color: %8; border: none; "
            "border-bottom: 1px solid %4; padding: 2px 6px; font-family: %9; font-size: %10pt; font-weight: 600; }")
                                          .arg(pal.canvasHex, pal.altRowHex, pal.textHex, pal.borderHex,
                                               pal.selectionBgHex, pal.selectionTextHex, pal.headerHex,
                                               pal.mutedTextHex, uiStack, uiPt));
    }
    if (m_listBrowser) {
        m_listBrowser->setStyleSheet(QStringLiteral(
            "QTextBrowser#packageManagerListBrowser { background-color: %1; color: %2; border: none; }")
                                         .arg(pal.canvasHex, pal.textHex));
    }
    if (m_outputArea) {
        m_outputArea->setFont(codeF);
    }
    rebuildToolbarIcons();
    refreshFilteredViews();
}

}  // namespace gridlock::ui
