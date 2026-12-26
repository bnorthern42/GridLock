/**
 * @file ReferencesResultsWidget.cpp
 * @brief Implementation of `ReferencesResultsWidget`.
 */

#include "ReferencesResultsWidget.hpp"

#include "../../core/editor/BufferEngine.hpp"
#include "../../core/lsp/LspClientRegistry.hpp"
#include "../../core/lsp/WorkspaceEditApplier.hpp"
#include "../../core/managers/ThemeManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMap>
#include <QTextStream>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <string>

namespace gridlock::ui {

namespace {

constexpr int kRoleIsReference = Qt::UserRole + 1;
constexpr int kRoleFilePath = Qt::UserRole + 2;
constexpr int kRoleLineOneBased = Qt::UserRole + 3;
constexpr int kRoleColZeroBased = Qt::UserRole + 4;
constexpr int kRoleEndColZeroBased = Qt::UserRole + 5;
constexpr int kMaxSnippetChars = 200;

QString sanitizeSnippet(QString raw) {
  raw.replace(QLatin1Char('\r'), QString());
  raw.replace(QLatin1Char('\n'), QLatin1Char(' '));
  raw.replace(QLatin1Char('\t'), QStringLiteral("    "));
  raw = raw.trimmed();
  if (raw.size() > kMaxSnippetChars) {
    raw = raw.left(kMaxSnippetChars - 3).trimmed() + QStringLiteral("...");
  }
  return raw;
}

}  // namespace

ReferencesResultsWidget::ReferencesResultsWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("ReferencesResultsWidget"));
  setAccessibleName(tr("References"));
  setAccessibleDescription(tr("LSP symbol references grouped by file"));

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 4, 6, 4);
  root->setSpacing(4);

  auto* headerRow = new QHBoxLayout();
  headerRow->setContentsMargins(0, 0, 0, 0);
  headerRow->setSpacing(6);

  m_headerLabel = new QLabel(tr("References"), this);
  m_headerLabel->setObjectName(QStringLiteral("referencesHeaderLabel"));
  m_headerLabel->setAccessibleName(tr("References Summary"));
  m_headerLabel->setAccessibleDescription(m_headerLabel->text());
  m_headerLabel->setTextFormat(Qt::PlainText);
  m_headerLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_headerLabel->setMinimumWidth(0);
  headerRow->addWidget(m_headerLabel, 1);

  m_clearBtn = new QToolButton(this);
  m_clearBtn->setObjectName(QStringLiteral("referencesClearButton"));
  m_clearBtn->setText(tr("Clear"));
  m_clearBtn->setAccessibleName(tr("Clear References"));
  m_clearBtn->setToolTip(tr("Clear reference search results"));
  m_clearBtn->setAutoRaise(true);
  m_clearBtn->setCursor(Qt::PointingHandCursor);
  connect(m_clearBtn, &QToolButton::clicked, this, &ReferencesResultsWidget::clearResults);
  headerRow->addWidget(m_clearBtn, 0);

  root->addLayout(headerRow);

  m_tree = new QTreeWidget(this);
  m_tree->setObjectName(QStringLiteral("referencesResultsView"));
  m_tree->setAccessibleName(tr("References Results"));
  m_tree->setAccessibleDescription(
      tr("Symbol references grouped by file. Press Enter or double-click an entry to jump."));
  m_tree->setColumnCount(1);
  m_tree->setHeaderHidden(true);
  m_tree->setRootIsDecorated(true);
  m_tree->setUniformRowHeights(true);
  m_tree->setAlternatingRowColors(true);
  m_tree->setExpandsOnDoubleClick(false);
  m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
  m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_tree->setIndentation(16);
  m_tree->header()->setStretchLastSection(true);

  connect(m_tree, &QTreeWidget::itemActivated, this,
          [this](QTreeWidgetItem* item, int) { activateItem(item); });

  root->addWidget(m_tree, 1);

  bindRegistrySignals();
  reloadStyle();

  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged, this,
          [this](const QString&) {
            core::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged, this,
          [this](bool) {
            core::ThemeManager::syncOrDeferTheme(this, [this]() { reloadStyle(); });
          });
}

ReferencesResultsWidget::~ReferencesResultsWidget() {
  cancelPendingRequest();
  disconnect(m_registryConn);
}

void ReferencesResultsWidget::setLspRegistry(core::LspClientRegistry* registry) {
  if (m_lspRegistryOverride == registry) return;
  cancelPendingRequest();
  m_lspRegistryOverride = registry;
  bindRegistrySignals();
}

core::LspClientRegistry* ReferencesResultsWidget::effectiveLspRegistry() const {
  return m_lspRegistryOverride ? m_lspRegistryOverride.data()
                               : &core::LspClientRegistry::instance();
}

void ReferencesResultsWidget::bindRegistrySignals() {
  disconnect(m_registryConn);
  if (auto* reg = effectiveLspRegistry()) {
    m_registryConn = connect(reg, &core::LspClientRegistry::referencesReady, this,
                             &ReferencesResultsWidget::handleReferencesReady);
  }
}

void ReferencesResultsWidget::cancelPendingRequest() {
  if (m_pendingRequestId > 0) {
    if (auto* reg = effectiveLspRegistry()) {
      if (auto* client = reg->clientForFile(m_pendingFilePath)) {
        client->cancelRequestForFile(m_pendingFilePath, m_pendingRequestId);
      }
    }
  }
  m_pendingRequestId = 0;
  m_pendingFilePath.clear();
}

void ReferencesResultsWidget::clearResults() {
  cancelPendingRequest();
  m_activeSymbolName.clear();
  m_totalMatches = 0;
  m_fileGroups = 0;
  if (m_tree) m_tree->clear();
  setHeaderAndAccessibility(tr("References"));
}

QString ReferencesResultsWidget::headerText() const {
  return m_headerLabel ? m_headerLabel->text() : QString();
}

void ReferencesResultsWidget::setHeaderAndAccessibility(const QString& text) {
  if (!m_headerLabel) return;
  m_headerLabel->setText(text);
  m_headerLabel->setAccessibleDescription(text);
}

void ReferencesResultsWidget::showInfoRow(const QString& message) {
  if (!m_tree) return;
  m_tree->clear();
  auto* infoItem = new QTreeWidgetItem(m_tree);
  infoItem->setText(0, message);
  infoItem->setFlags(Qt::ItemIsEnabled);
  infoItem->setData(0, kRoleIsReference, false);
}

int ReferencesResultsWidget::findReferences(const QString& filePath,
                                            const QString& sourceText,
                                            int zeroBasedLine,
                                            int utf16Col,
                                            const QString& symbolName,
                                            bool includeDeclaration) {
  cancelPendingRequest();
  m_totalMatches = 0;
  m_fileGroups = 0;
  m_activeSymbolName = symbolName.trimmed();
  const QString displaySymbol =
      m_activeSymbolName.isEmpty() ? tr("symbol") : m_activeSymbolName;

  if (filePath.trimmed().isEmpty()) {
    const QString msg = tr("Find References requires an open file on disk.");
    setHeaderAndAccessibility(msg);
    showInfoRow(msg);
    emit statusMessageRequested(msg, 4500);
    return 0;
  }

  core::ILspClient* client = effectiveLspRegistry()->clientForFile(filePath);
  if (!client || !client->supportsReferencesForFile(filePath)) {
    const QString fileLabel = QFileInfo(filePath).fileName();
    const QString msg =
        tr("Find References is not available for '%1' (no supporting language server).")
            .arg(fileLabel);
    setHeaderAndAccessibility(msg);
    showInfoRow(msg);
    emit statusMessageRequested(msg, 5000);
    return 0;
  }

  const int reqId = client->requestReferencesAsync(
      filePath, sourceText, (std::max)(0, zeroBasedLine), (std::max)(0, utf16Col),
      includeDeclaration);
  if (reqId <= 0) {
    const QString serverLabel = client->serverIdForFile(filePath);
    const QString msg =
        tr("Find References could not query '%1' (language server offline or workspace untrusted).")
            .arg(serverLabel.isEmpty() ? client->serverId() : serverLabel);
    setHeaderAndAccessibility(msg);
    showInfoRow(msg);
    emit statusMessageRequested(msg, 5000);
    return 0;
  }

  m_pendingRequestId = reqId;
  m_pendingFilePath = filePath;
  const QString loadingMsg = tr("Finding references for '%1'...").arg(displaySymbol);
  setHeaderAndAccessibility(loadingMsg);
  showInfoRow(loadingMsg);
  return reqId;
}

void ReferencesResultsWidget::handleReferencesReady(
    int requestId,
    const QString& /*filePath*/,
    const QVector<gridlock::core::LspLocation>& locations,
    const QString& errorMessage) {
  if (requestId <= 0 || requestId != m_pendingRequestId) {
    return;
  }
  m_pendingRequestId = 0;
  m_pendingFilePath.clear();

  if (!errorMessage.trimmed().isEmpty()) {
    m_totalMatches = 0;
    m_fileGroups = 0;
    const QString msg = tr("References error: %1").arg(errorMessage.trimmed());
    setHeaderAndAccessibility(msg);
    showInfoRow(msg);
    emit statusMessageRequested(msg, 5000);
    return;
  }

  populateLocations(m_activeSymbolName, locations);
}

QString ReferencesResultsWidget::resolveSnippetLine(
    const QString& absPath,
    int oneBasedLine,
    QHash<QString, QStringList>& fileLinesCache) {
  if (absPath.isEmpty() || oneBasedLine <= 0) return {};

  // Prefer live in-memory open buffer so unsaved edits match LSP positions accurately.
  if (core::editor::BufferEngine* openBuf =
          core::WorkspaceEditApplier::registeredOpenBuffer(absPath)) {
    const size_t totalLines = openBuf->line_count();
    if (static_cast<size_t>(oneBasedLine) <= totalLines) {
      const std::string lineUtf8 =
          openBuf->line_text(static_cast<size_t>(oneBasedLine - 1));
      return sanitizeSnippet(QString::fromUtf8(lineUtf8.data(),
                                               static_cast<qsizetype>(lineUtf8.size())));
    }
  }

  auto it = fileLinesCache.find(absPath);
  if (it == fileLinesCache.end()) {
    QStringList lines;
    QFile f(absPath);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      QTextStream ts(&f);
      while (!ts.atEnd()) {
        lines.append(ts.readLine());
      }
    }
    it = fileLinesCache.insert(absPath, std::move(lines));
  }

  const QStringList& cached = it.value();
  if (oneBasedLine <= cached.size()) {
    return sanitizeSnippet(cached.at(oneBasedLine - 1));
  }
  return {};
}

void ReferencesResultsWidget::populateLocations(
    const QString& symbolName,
    const QVector<core::LspLocation>& locations) {
  if (!m_tree) return;
  m_activeSymbolName = symbolName.trimmed();
  const QString displaySymbol =
      m_activeSymbolName.isEmpty() ? tr("symbol") : m_activeSymbolName;

  m_tree->clear();
  m_totalMatches = 0;
  m_fileGroups = 0;

  if (locations.isEmpty()) {
    const QString emptyMsg = tr("No references found for '%1'").arg(displaySymbol);
    setHeaderAndAccessibility(emptyMsg);
    showInfoRow(emptyMsg);
    emit statusMessageRequested(emptyMsg, 4000);
    return;
  }

  // Group by normalized absolute path, preserving deterministic path order.
  QMap<QString, QVector<core::LspLocation>> grouped;
  for (const core::LspLocation& loc : locations) {
    const QString normPath = core::lsp_code_action::normalizeUriOrPath(loc.filePath);
    if (normPath.isEmpty() || loc.line <= 0) continue;
    core::LspLocation cleaned = loc;
    cleaned.filePath = normPath;
    cleaned.column = (std::max)(0, cleaned.column);
    cleaned.endColumn = (std::max)(cleaned.column, cleaned.endColumn);
    grouped[normPath].append(cleaned);
  }

  if (grouped.isEmpty()) {
    const QString emptyMsg = tr("No references found for '%1'").arg(displaySymbol);
    setHeaderAndAccessibility(emptyMsg);
    showInfoRow(emptyMsg);
    emit statusMessageRequested(emptyMsg, 4000);
    return;
  }

  QFont groupFont = core::ThemeManager::uiFont();
  groupFont.setBold(true);
  const QFont codeFont = core::ThemeManager::codeFont();
  QHash<QString, QStringList> fileLinesCache;
  QTreeWidgetItem* firstMatchItem = nullptr;

  for (auto it = grouped.begin(); it != grouped.end(); ++it) {
    const QString& absPath = it.key();
    QVector<core::LspLocation>& fileLocs = it.value();
    std::sort(fileLocs.begin(), fileLocs.end(),
              [](const core::LspLocation& a, const core::LspLocation& b) {
                if (a.line != b.line) return a.line < b.line;
                return a.column < b.column;
              });

    // Deduplicate identical (line, column) locations returned by some servers.
    fileLocs.erase(std::unique(fileLocs.begin(), fileLocs.end(),
                               [](const core::LspLocation& a, const core::LspLocation& b) {
                                 return a.line == b.line && a.column == b.column;
                               }),
                   fileLocs.end());

    const QString fileName = QFileInfo(absPath).fileName();
    auto* fileItem = new QTreeWidgetItem(m_tree);
    fileItem->setText(0, QStringLiteral("%1 (%2)").arg(fileName).arg(fileLocs.size()));
    fileItem->setToolTip(0, absPath);
    fileItem->setFont(0, groupFont);
    fileItem->setData(0, kRoleIsReference, false);
    fileItem->setData(0, kRoleFilePath, absPath);
    ++m_fileGroups;

    for (const core::LspLocation& loc : fileLocs) {
      const QString snippet = resolveSnippetLine(absPath, loc.line, fileLinesCache);
      const int colOneBased = loc.column + 1;
      const QString rowText =
          snippet.isEmpty()
              ? QStringLiteral("%1:%2:%3").arg(fileName).arg(loc.line).arg(colOneBased)
              : QStringLiteral("%1:%2:%3  %4")
                    .arg(fileName)
                    .arg(loc.line)
                    .arg(colOneBased)
                    .arg(snippet);

      auto* matchItem = new QTreeWidgetItem(fileItem);
      matchItem->setText(0, rowText);
      matchItem->setToolTip(
          0, snippet.isEmpty()
                 ? QStringLiteral("%1:%2:%3").arg(absPath).arg(loc.line).arg(colOneBased)
                 : QStringLiteral("%1:%2:%3\n%4")
                       .arg(absPath)
                       .arg(loc.line)
                       .arg(colOneBased)
                       .arg(snippet));
      matchItem->setFont(0, codeFont);
      matchItem->setData(0, kRoleIsReference, true);
      matchItem->setData(0, kRoleFilePath, absPath);
      matchItem->setData(0, kRoleLineOneBased, loc.line);
      matchItem->setData(0, kRoleColZeroBased, loc.column);
      matchItem->setData(0, kRoleEndColZeroBased, loc.endColumn);
      if (!firstMatchItem) firstMatchItem = matchItem;
      ++m_totalMatches;
    }

    fileItem->setExpanded(true);
  }

  const QString summary = tr("References for '%1': %2 match%3 in %4 file%5")
                              .arg(displaySymbol)
                              .arg(m_totalMatches)
                              .arg(m_totalMatches == 1 ? QString() : QStringLiteral("es"))
                              .arg(m_fileGroups)
                              .arg(m_fileGroups == 1 ? QString() : QStringLiteral("s"));
  setHeaderAndAccessibility(summary);
  if (firstMatchItem) {
    m_tree->setCurrentItem(firstMatchItem);
  }
}

void ReferencesResultsWidget::activateItem(QTreeWidgetItem* item) {
  if (!item) return;
  if (!item->data(0, kRoleIsReference).toBool()) {
    if (item->childCount() > 0) {
      item->setExpanded(!item->isExpanded());
    }
    return;
  }
  const QString absPath = item->data(0, kRoleFilePath).toString();
  const int lineOneBased = item->data(0, kRoleLineOneBased).toInt();
  const int colZeroBased = item->data(0, kRoleColZeroBased).toInt();
  const int endColZeroBased = item->data(0, kRoleEndColZeroBased).toInt();
  if (!absPath.isEmpty() && lineOneBased > 0) {
    emit referenceActivated(absPath, lineOneBased, (std::max)(0, colZeroBased),
                            (std::max)(0, endColZeroBased));
  }
}

void ReferencesResultsWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiFont = core::ThemeManager::uiFont();
  setFont(uiFont);

  setStyleSheet(QStringLiteral(
                    "#ReferencesResultsWidget { background: %1; color: %2; }\n"
                    "#referencesHeaderLabel { color: %3; font-weight: 600; background: transparent; }\n"
                    "QToolButton#referencesClearButton {"
                    "  color: %3; background: transparent; border: 1px solid %4; border-radius: 4px;"
                    "  padding: 2px 8px;"
                    "}\n"
                    "QToolButton#referencesClearButton:hover {"
                    "  color: %2; background: %5; border-color: %6;"
                    "}\n"
                    "QTreeWidget#referencesResultsView {"
                    "  background: %1; alternate-background-color: %7; color: %2;"
                    "  border: 1px solid %4; border-radius: 4px;"
                    "  selection-background-color: %8; selection-color: %9;"
                    "}\n"
                    "QTreeWidget#referencesResultsView::item { padding: 3px 6px; color: %2; }\n"
                    "QTreeWidget#referencesResultsView::item:hover { background: %5; color: %2; }\n"
                    "QTreeWidget#referencesResultsView::item:selected,"
                    "QTreeWidget#referencesResultsView::item:selected:active,"
                    "QTreeWidget#referencesResultsView::item:selected:!active {"
                    "  background: %8; color: %9;"
                    "}\n")
                    .arg(pal.canvasHex, pal.textHex, pal.mutedTextHex, pal.borderHex,
                         pal.hoverHex, pal.accentHex, pal.altRowHex,
                         pal.selectionBgHex, pal.selectionTextHex));

  if (m_headerLabel) m_headerLabel->setFont(uiFont);
  if (m_clearBtn) m_clearBtn->setFont(uiFont);
  if (m_tree) {
    const QFont codeFont = core::ThemeManager::codeFont();
    QFont groupFont = uiFont;
    groupFont.setBold(true);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
      QTreeWidgetItem* top = m_tree->topLevelItem(i);
      if (!top) continue;
      if (top->childCount() > 0) {
        top->setFont(0, groupFont);
        for (int j = 0; j < top->childCount(); ++j) {
          if (QTreeWidgetItem* child = top->child(j)) child->setFont(0, codeFont);
        }
      } else {
        top->setFont(0, uiFont);
      }
    }
  }
}

}  // namespace gridlock::ui
