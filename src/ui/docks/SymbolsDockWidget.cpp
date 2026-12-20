/**
 * @file SymbolsDockWidget.cpp
 * @brief Right-side Symbols and Strings inspection panel with live filtering and sorting.
 */

#include "SymbolsDockWidget.hpp"

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPainter>
#include <QPalette>
#include <QTableWidgetItem>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

class NumericSortTableItem final : public QTableWidgetItem {
 public:
  using QTableWidgetItem::QTableWidgetItem;
  bool operator<(const QTableWidgetItem& other) const override {
    const QVariant a = data(Qt::UserRole);
    const QVariant b = other.data(Qt::UserRole);
    if (a.isValid() && b.isValid() && a.canConvert<qulonglong>() && b.canConvert<qulonglong>()) {
      return a.toULongLong() < b.toULongLong();
    }
    return QTableWidgetItem::operator<(other);
  }
};

class EmptyHintTableWidget final : public QTableWidget {
 public:
  explicit EmptyHintTableWidget(QString emptyHint, QWidget* parent = nullptr)
      : QTableWidget(0, 3, parent), m_emptyHint(std::move(emptyHint)) {}

 protected:
  void paintEvent(QPaintEvent* event) override {
    QTableWidget::paintEvent(event);
    if (rowCount() > 0 || !viewport()) return;
    QPainter p(viewport());
    const auto pal = gridlock::core::ThemeManager::activePalette();
    p.setPen(QColor(pal.mutedTextHex));
    p.setFont(gridlock::core::ThemeManager::uiFont());
    p.drawText(viewport()->rect().adjusted(12, 12, -12, -12),
               Qt::AlignCenter | Qt::TextWordWrap, m_emptyHint);
  }

 private:
  QString m_emptyHint;
};

}  // namespace

SymbolsDockWidget::SymbolsDockWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("SymbolsDockWidget"));
  auto* mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);

  auto* modeBar = new QWidget(this);
  modeBar->setObjectName(QStringLiteral("symbolsModeBar"));
  auto* modeLayout = new QHBoxLayout(modeBar);
  modeLayout->setContentsMargins(4, 3, 4, 3);
  modeLayout->setSpacing(3);

  m_symbolsBtn = new QPushButton(tr("Symbols"), modeBar);
  m_symbolsBtn->setObjectName(QStringLiteral("symbolsDockSymbolsBtn"));
  m_symbolsBtn->setToolTip(tr("Binary Symbols (.symtab / .dynsym)"));
  m_symbolsBtn->setCheckable(true);
  m_symbolsBtn->setChecked(true);

  m_stringsBtn = new QPushButton(tr("Strings"), modeBar);
  m_stringsBtn->setObjectName(QStringLiteral("symbolsDockStringsBtn"));
  m_stringsBtn->setToolTip(tr("Binary Strings (.rodata / .dynstr)"));
  m_stringsBtn->setCheckable(true);
  m_stringsBtn->setChecked(false);

  modeLayout->addWidget(m_symbolsBtn, 1);
  modeLayout->addWidget(m_stringsBtn, 1);
  mainLayout->addWidget(modeBar);

  auto* filterBar = new QWidget(this);
  filterBar->setObjectName(QStringLiteral("symbolsFilterBar"));
  auto* filterLayout = new QHBoxLayout(filterBar);
  filterLayout->setContentsMargins(4, 3, 4, 3);
  filterLayout->setSpacing(2);
  m_filterEdit = new QLineEdit(filterBar);
  m_filterEdit->setObjectName(QStringLiteral("symbolsFilterEdit"));
  m_filterEdit->setPlaceholderText(tr("Filter symbols by name or address..."));
  m_filterEdit->setClearButtonEnabled(true);
  filterLayout->addWidget(m_filterEdit);
  mainLayout->addWidget(filterBar);

  m_stack = new QStackedWidget(this);

  m_symbolsTable = new EmptyHintTableWidget(
      tr("No symbols loaded.\nOpen or build a binary target to inspect symbols."), m_stack);
  configureSortableTable(m_symbolsTable, QStringLiteral("symbolsTable"),
                         {QStringLiteral("SYMBOL"), QStringLiteral("ADDRESS"), QStringLiteral("SIZE")},
                         {130, 88, 56});
  m_stack->addWidget(m_symbolsTable);

  m_stringsTable = new EmptyHintTableWidget(
      tr("No strings loaded.\nOpen or build a binary target to inspect strings."), m_stack);
  configureSortableTable(m_stringsTable, QStringLiteral("stringsTable"),
                         {QStringLiteral("ADDRESS"), QStringLiteral("SECTION"), QStringLiteral("STRING")},
                         {88, 68, 120});
  m_stack->addWidget(m_stringsTable);

  mainLayout->addWidget(m_stack, 1);

  connect(m_symbolsBtn, &QPushButton::clicked, this, [this]() { setStringsMode(false); });
  connect(m_stringsBtn, &QPushButton::clicked, this, [this]() { setStringsMode(true); });
  connect(m_filterEdit, &QLineEdit::textChanged, this, &SymbolsDockWidget::applyFilter);

  connect(m_symbolsTable, &QTableWidget::cellActivated, this, [this](int row, int) {
    if (auto* symItem = m_symbolsTable->item(row, 0)) {
      const uint64_t addr = symItem->data(Qt::UserRole).toULongLong();
      emit symbolAddressSelected(addr, symItem->text());
      emit symbolEntryActivated(addr, symItem->text(), false);
    }
  });
  connect(m_stringsTable, &QTableWidget::cellActivated, this, [this](int row, int) {
    auto* addrItem = m_stringsTable->item(row, 0);
    auto* strItem = m_stringsTable->item(row, 2);
    if (addrItem && strItem) {
      const uint64_t addr = addrItem->data(Qt::UserRole).toULongLong();
      emit symbolAddressSelected(addr, strItem->text());
      emit symbolEntryActivated(addr, strItem->text(), true);
    }
  });

  reloadStyle();
  connect(&gridlock::core::managers::ThemeManager::instance(),
          &gridlock::core::managers::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void SymbolsDockWidget::setSymbols(const std::vector<SymbolEntry>& symbols) {
  m_symbols = symbols;
  populateSymbolsTable(isSymbolsMode() && m_filterEdit ? m_filterEdit->text() : QString());
}

void SymbolsDockWidget::setStrings(const std::vector<StringEntry>& strings) {
  m_strings = strings;
  populateStringsTable(isStringsMode() && m_filterEdit ? m_filterEdit->text() : QString());
}

void SymbolsDockWidget::seedDefaultSymbols() {
  m_symbols = {
      {QStringLiteral("_start"), 0x00401000ULL, 32},
      {QStringLiteral("MPI_Init@plt"), 0x00401050ULL, 16},
      {QStringLiteral("MPI_Finalize@plt"), 0x00401060ULL, 16},
      {QStringLiteral("sym.main"), 0x00401120ULL, 58},
      {QStringLiteral("sym.init_deeply_nested"), 0x00401142ULL, 38},
      {QStringLiteral("sym.rank_coordinator"), 0x00401168ULL, 64},
  };
  populateSymbolsTable(isSymbolsMode() && m_filterEdit ? m_filterEdit->text() : QString());
}

void SymbolsDockWidget::seedDefaultStrings() {
  m_strings = {
      {0x00402000ULL, QStringLiteral(".rodata"), QStringLiteral("MPI_COMM_WORLD")},
      {0x00402010ULL, QStringLiteral(".rodata"), QStringLiteral("DeeplyNested rank=%d id=%d")},
      {0x00402030ULL, QStringLiteral(".rodata"), QStringLiteral("gridlock_rank_sync_barrier")},
      {0x00402050ULL, QStringLiteral(".dynstr"), QStringLiteral("libmpi.so.40")},
      {0x00402060ULL, QStringLiteral(".dynstr"), QStringLiteral("GLIBC_2.38")},
  };
  populateStringsTable(isStringsMode() && m_filterEdit ? m_filterEdit->text() : QString());
}

void SymbolsDockWidget::setStringsMode(bool enabled) {
  if (m_stack) m_stack->setCurrentIndex(enabled ? 1 : 0);
  if (m_symbolsBtn) m_symbolsBtn->setChecked(!enabled);
  if (m_stringsBtn) m_stringsBtn->setChecked(enabled);
  if (m_filterEdit) {
    m_filterEdit->setPlaceholderText(
        enabled ? tr("Filter strings, sections, or addresses...")
                : tr("Filter symbols by name or address..."));
  }
  applyFilter(m_filterEdit ? m_filterEdit->text() : QString());
}

bool SymbolsDockWidget::isSymbolsMode() const { return m_stack && m_stack->currentIndex() == 0; }

bool SymbolsDockWidget::isStringsMode() const { return m_stack && m_stack->currentIndex() == 1; }

int SymbolsDockWidget::symbolCount() const {
  return m_symbolsTable ? m_symbolsTable->rowCount() : static_cast<int>(m_symbols.size());
}

int SymbolsDockWidget::stringCount() const {
  return m_stringsTable ? m_stringsTable->rowCount() : static_cast<int>(m_strings.size());
}

bool SymbolsDockWidget::activateSymbol(const QString& symbolName) {
  const QString query = symbolName.trimmed();
  if (query.isEmpty()) return false;
  for (const auto& entry : m_symbols) {
    if (entry.name.compare(query, Qt::CaseInsensitive) == 0 ||
        (query.compare(QStringLiteral("main"), Qt::CaseInsensitive) == 0 &&
         entry.name == QStringLiteral("sym.main"))) {
      if (m_symbolsTable) {
        for (int r = 0; r < m_symbolsTable->rowCount(); ++r) {
          if (auto* item = m_symbolsTable->item(r, 0);
              item && item->text().compare(entry.name, Qt::CaseInsensitive) == 0) {
            m_symbolsTable->selectRow(r);
            break;
          }
        }
      }
      emit symbolAddressSelected(entry.address, entry.name);
      emit symbolEntryActivated(entry.address, entry.name, false);
      return true;
    }
  }
  return false;
}

bool SymbolsDockWidget::activateString(const QString& queryText) {
  const QString query = queryText.trimmed();
  if (query.isEmpty()) return false;
  for (const auto& entry : m_strings) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (entry.value.contains(query, Qt::CaseInsensitive) ||
        addrStr.compare(query, Qt::CaseInsensitive) == 0) {
      if (m_stringsTable) {
        for (int r = 0; r < m_stringsTable->rowCount(); ++r) {
          if (auto* item = m_stringsTable->item(r, 2); item && item->text() == entry.value) {
            m_stringsTable->selectRow(r);
            break;
          }
        }
      }
      emit symbolAddressSelected(entry.address, entry.value);
      emit symbolEntryActivated(entry.address, entry.value, true);
      return true;
    }
  }
  return false;
}

void SymbolsDockWidget::applyFilter(const QString& text) {
  if (isStringsMode()) {
    populateStringsTable(text);
  } else {
    populateSymbolsTable(text);
  }
}

void SymbolsDockWidget::populateSymbolsTable(const QString& filterText) {
  if (!m_symbolsTable) return;
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  QPalette symPal = m_symbolsTable->palette();
  symPal.setColor(QPalette::Base, QColor(pal.canvasHex));
  symPal.setColor(QPalette::Text, QColor(pal.textHex));
  m_symbolsTable->setPalette(symPal);

  const bool wasSorting = m_symbolsTable->isSortingEnabled();
  m_symbolsTable->setSortingEnabled(false);
  const QString query = filterText.trimmed();
  m_symbolsTable->setRowCount(0);

  for (const auto& entry : m_symbols) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (!query.isEmpty() && fuzzyMatchScore(query, entry.name) < 0 &&
        fuzzyMatchScore(query, addrStr) < 0) {
      continue;
    }

    const QColor canvasBg(pal.canvasHex);
    auto legible = [&](const QString& hex) -> QColor {
      const QColor c(hex);
      if (c.isValid() &&
          gridlock::core::managers::ThemeManager::ThemePalette::wcagContrastRatio(c, canvasBg) >= 4.5) {
        return c;
      }
      return QColor(pal.contrastTextFor(pal.canvasHex));
    };

    const int row = m_symbolsTable->rowCount();
    m_symbolsTable->insertRow(row);

    auto* nameItem = new QTableWidgetItem(entry.name);
    nameItem->setForeground(legible(pal.warningHex));
    nameItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* addrItem = new NumericSortTableItem(addrStr);
    addrItem->setForeground(legible(pal.infoHex));
    addrItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* sizeItem = new NumericSortTableItem(QString::number(entry.size));
    sizeItem->setForeground(legible(pal.successHex));
    sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    sizeItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.size));

    m_symbolsTable->setItem(row, 0, nameItem);
    m_symbolsTable->setItem(row, 1, addrItem);
    m_symbolsTable->setItem(row, 2, sizeItem);
  }

  m_symbolsTable->setSortingEnabled(wasSorting);
  if (m_symbolsTable->rowCount() > 0) {
    m_symbolsTable->selectRow(3 < m_symbolsTable->rowCount() ? 3 : 0);
  }
}

void SymbolsDockWidget::populateStringsTable(const QString& filterText) {
  if (!m_stringsTable) return;
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  QPalette strPal = m_stringsTable->palette();
  strPal.setColor(QPalette::Base, QColor(pal.canvasHex));
  strPal.setColor(QPalette::Text, QColor(pal.textHex));
  m_stringsTable->setPalette(strPal);

  const bool wasSorting = m_stringsTable->isSortingEnabled();
  m_stringsTable->setSortingEnabled(false);
  const QString query = filterText.trimmed();
  m_stringsTable->setRowCount(0);

  const QColor canvasBg(pal.canvasHex);
  auto legible = [&](const QString& hex) -> QColor {
    const QColor c(hex);
    if (c.isValid() &&
        gridlock::core::managers::ThemeManager::ThemePalette::wcagContrastRatio(c, canvasBg) >= 4.5) {
      return c;
    }
    return QColor(pal.contrastTextFor(pal.canvasHex));
  };
  const QColor addrFg = legible(pal.infoHex);
  const QColor secFg = legible(pal.accentHex);
  const QColor valFg = legible(pal.warningHex);

  for (const auto& entry : m_strings) {
    const QString addrStr = QStringLiteral("0x%1").arg(entry.address, 8, 16, QChar('0'));
    if (!query.isEmpty() && fuzzyMatchScore(query, entry.value) < 0 &&
        fuzzyMatchScore(query, entry.section) < 0 &&
        fuzzyMatchScore(query, addrStr) < 0) {
      continue;
    }

    const int row = m_stringsTable->rowCount();
    m_stringsTable->insertRow(row);

    auto* addrItem = new NumericSortTableItem(addrStr);
    addrItem->setForeground(addrFg);
    addrItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* secItem = new QTableWidgetItem(entry.section);
    secItem->setForeground(secFg);
    secItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    auto* valItem = new QTableWidgetItem(entry.value);
    valItem->setForeground(valFg);
    valItem->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(entry.address));

    m_stringsTable->setItem(row, 0, addrItem);
    m_stringsTable->setItem(row, 1, secItem);
    m_stringsTable->setItem(row, 2, valItem);
  }

  m_stringsTable->setSortingEnabled(wasSorting);
  if (m_stringsTable->rowCount() > 0) m_stringsTable->selectRow(0);
}

void SymbolsDockWidget::configureSortableTable(QTableWidget* table, const QString& objName,
                                               const QStringList& headers, const QList<int>& widths) {
  if (!table) return;
  table->setObjectName(objName);
  table->setColumnCount(headers.size());
  table->setHorizontalHeaderLabels(headers);
  table->verticalHeader()->setVisible(false);
  table->setSelectionBehavior(QAbstractItemView::SelectRows);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSortingEnabled(true);
  if (QHeaderView* hdr = table->horizontalHeader()) {
    hdr->setVisible(true);
    hdr->setMinimumSectionSize(42);
    hdr->setSectionsMovable(false);
    hdr->setStretchLastSection(true);
    for (int i = 0; i < headers.size(); ++i) {
      hdr->setSectionResizeMode(i, QHeaderView::Interactive);
      if (i < widths.size()) table->setColumnWidth(i, widths.at(i));
    }
  }
}

int SymbolsDockWidget::fuzzyMatchScore(const QString& query, const QString& candidate) {
  const QString q = query.trimmed().toLower();
  if (q.isEmpty()) return 0;
  const QString c = candidate.toLower();
  const int sub = c.indexOf(q);
  if (sub >= 0) return 1000 - sub;
  int qi = 0;
  int score = 0;
  int streak = 0;
  for (int ci = 0; ci < c.size() && qi < q.size(); ++ci) {
    if (c.at(ci) == q.at(qi)) {
      ++qi;
      ++streak;
      score += 10 + streak * 4;
    } else {
      streak = 0;
    }
  }
  return (qi == q.size()) ? score : -1;
}

void SymbolsDockWidget::reloadStyle() {
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const auto pal = tm.paletteForTheme(tm.activeThemeId());
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const qreal uiPt = gridlock::core::ThemeManager::uiFont().pointSizeF();
  const qreal codePt = gridlock::core::ThemeManager::codeFont().pointSizeF();
  const QString uiPtStr = QString::number(uiPt, 'g', 4);
  const QString codePtStr = QString::number(codePt, 'g', 4);
  const int ctrlH = (std::max)(24, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 8);
  const int rowH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::codeFont()).height() + 6);

  const QString btnStyle = QStringLiteral(
      "QWidget#symbolsModeBar > QPushButton { background-color: %1; color: %2; border: 1px solid %3; "
      "border-radius: 3px; padding: 2px 6px; font-family: %6; font-size: %7pt; font-weight: 600; min-height: %8px; }"
      "QWidget#symbolsModeBar > QPushButton:hover { background-color: %9; border: 1px solid %4; color: %2; }"
      "QWidget#symbolsModeBar > QPushButton:checked { background-color: %4; color: %5; border: 1px solid %4; }"
      "QWidget#symbolsModeBar > QPushButton:focus { border: 1.5px solid %4; outline: none; }"
      "QWidget#symbolsModeBar > QPushButton:disabled { background-color: %10; color: %11; border: 1px solid %3; }")
      .arg(pal.headerHex, pal.textHex, pal.borderHex, pal.accentHex, pal.accentTextHex,
           uiStack, uiPtStr)
      .arg(ctrlH - 4)
      .arg(pal.hoverHex, pal.disabledBgHex, pal.disabledTextHex);

  if (auto* modeBar = findChild<QWidget*>(QStringLiteral("symbolsModeBar"))) {
    modeBar->setStyleSheet(
        QStringLiteral("QWidget#symbolsModeBar { background-color: %1; border-bottom: 1px solid %2; } ")
            .arg(pal.headerHex, pal.borderHex) +
        btnStyle);
  }
  for (QPushButton* btn : {m_symbolsBtn, m_stringsBtn}) {
    if (btn) btn->setStyleSheet(QString());
  }

  if (m_filterEdit) {
    m_filterEdit->setStyleSheet(QStringLiteral(
        "QLineEdit#symbolsFilterEdit { background-color: %1; color: %2; border: 1px solid %3; "
        "border-radius: 3px; padding: 1px 6px; min-height: %7px; font-family: %5; font-size: %6pt; }"
        "QLineEdit:focus { border: 1.5px solid %4; }")
        .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.accentHex, uiStack, uiPtStr)
        .arg(ctrlH - 4));
    if (m_filterEdit->parentWidget()) {
      m_filterEdit->parentWidget()->setStyleSheet(
          QStringLiteral("background-color: %1; border-bottom: 1px solid %2;")
              .arg(pal.headerHex, pal.borderHex));
    }
  }

  const QString tableStyle = QStringLiteral(
      "QTableWidget { background-color: %1; alternate-background-color: %9; color: %2; "
      "gridline-color: %3; border: none; font-family: %5; font-size: %6pt; }"
      "QHeaderView::section { font-family: %7; background-color: %4; color: %2; "
      "border: 1px solid %3; padding: 2px 4px; font-size: %8pt; font-weight: 600; }")
      .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, codeStack, codePtStr,
           uiStack, uiPtStr, pal.altRowHex);

  if (m_symbolsTable) {
    m_symbolsTable->setAlternatingRowColors(true);
    m_symbolsTable->verticalHeader()->setDefaultSectionSize(rowH);
    m_symbolsTable->setStyleSheet(tableStyle);
    populateSymbolsTable(isSymbolsMode() && m_filterEdit ? m_filterEdit->text() : QString());
  }
  if (m_stringsTable) {
    m_stringsTable->setAlternatingRowColors(true);
    m_stringsTable->verticalHeader()->setDefaultSectionSize(rowH);
    m_stringsTable->setStyleSheet(tableStyle);
    populateStringsTable(isStringsMode() && m_filterEdit ? m_filterEdit->text() : QString());
  }
}

}  // namespace gridlock::ui
