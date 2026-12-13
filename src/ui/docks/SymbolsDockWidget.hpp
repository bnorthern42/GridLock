#pragma once

/**
 * @file SymbolsDockWidget.hpp
 * @brief Right-side inspection widget hosting sortable ELF Symbols and Strings tables.
 */

#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QWidget>
#include <cstdint>
#include <vector>

#include "../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {

/**
 * @class SymbolsDockWidget
 * @brief Dockable inspection panel providing live-filtered Symbols and Strings tables.
 */
class SymbolsDockWidget : public QWidget {
  Q_OBJECT

 public:
  /**
   * @brief Constructs a new SymbolsDockWidget defaulting to Symbols mode.
   * @param parent Optional parent widget.
   */
  explicit SymbolsDockWidget(QWidget* parent = nullptr);

  /** @brief Replaces the symbols table model with real or preview ELF symbol records. */
  void setSymbols(const std::vector<SymbolEntry>& symbols);

  /** @brief Replaces the strings table model with extracted binary string records. */
  void setStrings(const std::vector<StringEntry>& strings);

  /** @brief Seeds representative symbols for preview/tutorial fixture mode. */
  void seedDefaultSymbols();

  /** @brief Seeds representative strings for preview/tutorial fixture mode. */
  void seedDefaultStrings();

  /** @brief Switches between Symbols (false) and Strings (true) inspection mode. */
  void setStringsMode(bool enabled);

  /** @brief Returns true when the Symbols table page is currently active. */
  bool isSymbolsMode() const;

  /** @brief Returns true when the Strings table page is currently active. */
  bool isStringsMode() const;

  /** @brief Returns the number of visible symbol rows (or backing entries). */
  int symbolCount() const;

  /** @brief Returns the number of visible string rows (or backing entries). */
  int stringCount() const;

  /** @brief Selects a symbol by name and emits symbolAddressSelected. */
  bool activateSymbol(const QString& symbolName);

  /** @brief Selects a string by substring or hex address and emits symbolAddressSelected. */
  bool activateString(const QString& queryText);

  /** @brief Returns the underlying Symbols table widget. */
  QTableWidget* symbolsTable() const noexcept { return m_symbolsTable; }

  /** @brief Returns the underlying Strings table widget. */
  QTableWidget* stringsTable() const noexcept { return m_stringsTable; }

  /** @brief Reapplies active ThemeManager colors, fonts, and HiDPI-scaled heights. */
  Q_INVOKABLE void reloadStyle();

 signals:
  /**
   * @brief Emitted when a user activates a symbol or string entry.
   * @param address Virtual address associated with the selected entry.
   * @param label Symbol name or string snippet.
   */
  void symbolAddressSelected(uint64_t address, const QString& label);

  /**
   * @brief Emitted when a symbol or string entry is activated, distinguishing string/data entries from code symbols.
   * @param address Virtual address associated with the selected entry.
   * @param label Symbol name or string snippet.
   * @param isStringEntry True when activated from the Strings table rather than the Symbols table.
   */
  void symbolEntryActivated(uint64_t address, const QString& label, bool isStringEntry);

 private:
  void applyFilter(const QString& text);
  void populateSymbolsTable(const QString& filterText = QString());
  void populateStringsTable(const QString& filterText = QString());
  static void configureSortableTable(QTableWidget* table, const QString& objName,
                                     const QStringList& headers, const QList<int>& widths);
  static int fuzzyMatchScore(const QString& query, const QString& candidate);

  QPushButton* m_symbolsBtn = nullptr;
  QPushButton* m_stringsBtn = nullptr;
  QLineEdit* m_filterEdit = nullptr;
  QStackedWidget* m_stack = nullptr;
  QTableWidget* m_symbolsTable = nullptr;
  QTableWidget* m_stringsTable = nullptr;
  std::vector<SymbolEntry> m_symbols;
  std::vector<StringEntry> m_strings;
};

}  // namespace gridlock::ui
