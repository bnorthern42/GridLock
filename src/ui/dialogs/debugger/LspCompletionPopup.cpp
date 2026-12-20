/**
 * @file LspCompletionPopup.cpp
 * @brief Floating LSP completion popup with an attached JetBrains/VSCode/`blink.cmp`-style
 *        side-by-side snippet expansion & `completionItem/resolve` documentation drawer.
 */

#include "ConditionalBreakpointDialog.hpp"

#include "../../views/editor/SnippetSyntaxHighlighter.hpp"
#include "../../../core/editor/SnippetEngine.hpp"
#include "../../../core/editor/SnippetRegistry.hpp"
#include "../../../core/lsp/FortlsLspClient.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QtAwesome.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QFont>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>

namespace gridlock::ui {

namespace {

QString formatExpandedSnippetPreview(const QString& rawBody) {
  const auto parsed = core::editor::SnippetEngine::parse(rawBody.toStdString());
  QString text = QString::fromStdString(parsed.expandedText);

  QStringList stopLabels;
  for (const auto& ts : parsed.tabStops) {
    if (ts.index > 0 && !ts.spans.empty()) {
      const auto sp = ts.spans.front();
      const std::string defVal =
          (sp.end >= sp.start && sp.end <= parsed.expandedText.size())
              ? parsed.expandedText.substr(sp.start, sp.end - sp.start)
              : std::string{};
      stopLabels.append(defVal.empty()
                            ? QStringLiteral("$%1").arg(ts.index)
                            : QStringLiteral("$%1=%2")
                                  .arg(ts.index)
                                  .arg(QString::fromStdString(defVal)));
    }
  }
  if (!stopLabels.isEmpty()) {
    text += QStringLiteral("\n// Tab-stops: ") + stopLabels.join(QStringLiteral(" -> "));
  }
  return text;
}

constexpr Qt::WindowFlags kCompletionPopupWindowFlags =
    (Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
     Qt::NoDropShadowWindowHint) &
    ~Qt::WindowStaysOnTopHint;

struct ScopedBoolGuard final {
  bool& flag;
  bool previous;
  explicit ScopedBoolGuard(bool& target) noexcept : flag(target), previous(target) {
    flag = true;
  }
  ~ScopedBoolGuard() { flag = previous; }
};

}  // namespace

class LspCompletionPreviewDrawer final : public QFrame {
 public:
  explicit LspCompletionPreviewDrawer(QWidget* parent = nullptr) : QFrame(parent) {
    setObjectName(QStringLiteral("lspCompletionPreviewDrawer"));
    setWindowFlags(kCompletionPopupWindowFlags);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setFocusPolicy(Qt::NoFocus);
    setFixedWidth(360);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(6);

    m_titleLabel = new QLabel(this);
    QFont tf = m_titleLabel->font();
    tf.setBold(true);
    m_titleLabel->setFont(tf);
    m_titleLabel->setWordWrap(true);
    root->addWidget(m_titleLabel);

    m_metaLabel = new QLabel(this);
    m_metaLabel->setWordWrap(true);
    root->addWidget(m_metaLabel);

    m_divider = new QFrame(this);
    m_divider->setFixedHeight(1);
    root->addWidget(m_divider);

    m_descLabel = new QLabel(this);
    m_descLabel->setWordWrap(true);
    root->addWidget(m_descLabel);

    m_bodyView = new QTextEdit(this);
    m_bodyView->setReadOnly(true);
    m_bodyView->setFocusPolicy(Qt::NoFocus);
    if (m_bodyView->viewport()) m_bodyView->viewport()->setFocusPolicy(Qt::NoFocus);
    m_bodyView->setFrameShape(QFrame::NoFrame);
    m_bodyView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_syntaxHighlighter = new SnippetSyntaxHighlighter(m_bodyView->document());
    root->addWidget(m_bodyView, 1);

    reloadChrome();
  }

  void reloadChrome() {
    const auto pal = core::managers::ThemeManager::activePalette();
    m_titleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.textHex));
    m_metaLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.accentHex));
    m_descLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.mutedTextHex));
    m_divider->setStyleSheet(
        QStringLiteral("background-color: %1; border: none;").arg(pal.borderHex));
    m_bodyView->setFont(core::managers::ThemeManager::codeFont());
    m_bodyView->setStyleSheet(
        QStringLiteral("QTextEdit { background: %1; color: %2; border-radius: 5px; padding: 5px; }")
            .arg(pal.headerHex, pal.textHex));
    if (m_syntaxHighlighter) m_syntaxHighlighter->refreshColors();
    update();
  }

  void setSnippetContent(const core::ClangdLspClient::LspCompletionItem& item) {
    QString name = item.snippetName;
    QString lang = item.snippetLanguage;
    QString ver = item.snippetVersion;
    QString origin = item.snippetPackOrigin;
    QString desc = item.documentation.isEmpty() ? item.detailType : item.documentation;

    if (name.isEmpty() || lang.isEmpty() || origin.isEmpty()) {
      for (const auto& sn : core::editor::SnippetRegistry::allResolvedSnippets()) {
        if (sn.prefix == item.label) {
          if (name.isEmpty()) name = sn.label;
          if (lang.isEmpty()) lang = sn.language;
          if (ver.isEmpty()) ver = sn.version;
          if (desc.isEmpty()) desc = sn.description;
          if (origin.isEmpty()) {
            origin = (sn.origin == core::editor::SnippetOrigin::Workspace)
                         ? QStringLiteral("Workspace")
                     : (sn.origin == core::editor::SnippetOrigin::ImportedPack)
                         ? QStringLiteral("snippets-%1.toml").arg(sn.packSlug)
                         : QStringLiteral("Global");
          }
          break;
        }
      }
    }
    if (name.isEmpty()) name = item.label;
    if (ver.isEmpty()) ver = QStringLiteral("1.0.0");
    if (lang.isEmpty()) lang = QStringLiteral("CODE");
    if (origin.isEmpty()) origin = QStringLiteral("Global");

    m_titleLabel->setText(QStringLiteral("%1  [%2]").arg(name, item.label));
    m_metaLabel->setText(QStringLiteral("Snippet • %1 • v%2 • %3")
                             .arg(lang.toUpper(), ver, origin));
    m_descLabel->setText(desc);
    m_descLabel->setVisible(!desc.trimmed().isEmpty());
    const QString body = item.insertText.isEmpty() ? item.label : item.insertText;
    if (m_syntaxHighlighter) m_syntaxHighlighter->setLanguage(lang);
    m_bodyView->setPlainText(formatExpandedSnippetPreview(body));
  }

  void setSymbolContent(const core::ClangdLspClient::LspCompletionItem& item, bool resolving) {
    m_titleLabel->setText(item.label);
    m_metaLabel->setText(QStringLiteral("%1  •  %2")
                             .arg(item.kindLabel.isEmpty() ? QStringLiteral("Symbol") : item.kindLabel,
                                  item.detailType.isEmpty() ? QStringLiteral("auto") : item.detailType));
    m_descLabel->setVisible(false);

    const QString doc =
        !item.documentation.trimmed().isEmpty()
            ? item.documentation.trimmed()
            : (resolving ? QObject::tr("Resolving documentation...")
                         : QStringLiteral("Signature: %1 %2").arg(item.detailType, item.label));
    if (m_syntaxHighlighter) m_syntaxHighlighter->setLanguage(QStringLiteral("cpp"));
    m_bodyView->setPlainText(doc);
  }

  [[nodiscard]] QString titleText() const { return m_titleLabel->text(); }
  [[nodiscard]] QString metaText() const { return m_metaLabel->text(); }
  [[nodiscard]] QString bodyText() const { return m_bodyView->toPlainText(); }

 protected:
  void paintEvent(QPaintEvent*) override {
    const auto pal = core::managers::ThemeManager::activePalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);
    p.fillPath(path, QColor(pal.canvasHex));
    p.setPen(QPen(QColor(pal.accentHex), 1.0));
    p.drawPath(path);
  }

 private:
  QLabel* m_titleLabel = nullptr;
  QLabel* m_metaLabel = nullptr;
  QFrame* m_divider = nullptr;
  QLabel* m_descLabel = nullptr;
  QTextEdit* m_bodyView = nullptr;
  SnippetSyntaxHighlighter* m_syntaxHighlighter = nullptr;
};

LspCompletionPopup::LspCompletionPopup(QWidget* parent)
    : QTreeWidget(parent),
      m_previewDrawer(new LspCompletionPreviewDrawer(parent ? parent->window() : nullptr)),
      m_resolveTimer(new QTimer(this)) {
  setObjectName(QStringLiteral("lspCompletionPopup"));
  setWindowFlags(kCompletionPopupWindowFlags);
  setAttribute(Qt::WA_ShowWithoutActivating, true);
  setAttribute(Qt::WA_StyledBackground, true);
  setFocusPolicy(Qt::NoFocus);
  if (qApp) qApp->installEventFilter(this);
  if (parent) {
    parent->installEventFilter(this);
    if (QWidget* topWin = parent->window(); topWin && topWin != parent) {
      topWin->installEventFilter(this);
    }
  }
  setAutoFillBackground(true);
  if (viewport()) {
    viewport()->setAutoFillBackground(true);
    viewport()->setFocusPolicy(Qt::NoFocus);
  }
  setMouseTracking(true);
  setColumnCount(3);
  setHeaderHidden(true);
  setRootIsDecorated(false);
  setUniformRowHeights(true);
  setTextElideMode(Qt::ElideRight);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setEditTriggers(QAbstractItemView::NoEditTriggers);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  if (header()) {
    header()->setStretchLastSection(false);
    header()->setMinimumSectionSize(0);
    header()->setSectionResizeMode(0, QHeaderView::Fixed);
    header()->setSectionResizeMode(1, QHeaderView::Stretch);
    header()->setSectionResizeMode(2, QHeaderView::Fixed);
  }
  setColumnWidth(0, 38);
  setColumnWidth(2, 0);

  m_previewDrawerEnabled = core::ConfigManager::instance().showCompletionPreviewDrawer();

  m_drawerToggleBtn = new QToolButton(this);
  m_drawerToggleBtn->setObjectName(QStringLiteral("lspPreviewDrawerToggleBtn"));
  m_drawerToggleBtn->setFocusPolicy(Qt::NoFocus);
  m_drawerToggleBtn->setCursor(Qt::PointingHandCursor);
  m_drawerToggleBtn->setFixedSize(20, 20);
  m_drawerToggleBtn->setToolTip(tr("Toggle Detail & Snippet Preview Drawer (Ctrl+Space / Ctrl+Q)"));
  m_drawerToggleBtn->setAccessibleName(tr("Toggle Completion Preview Drawer"));
  connect(m_drawerToggleBtn, &QToolButton::clicked, this,
          &LspCompletionPopup::togglePreviewDrawer);

  m_resolveTimer->setSingleShot(true);
  m_resolveTimer->setInterval(80);
  connect(m_resolveTimer, &QTimer::timeout, this,
          &LspCompletionPopup::requestDeferredResolveForCurrent);

  connect(&core::ClangdLspClient::instance(), &core::ClangdLspClient::completionItemResolved,
          this, [this](int reqId, const QString& doc, const QString& det) {
            if (reqId == m_pendingResolveReqId && m_pendingResolveIndex >= 0) {
              applyResolvedDocumentation(m_pendingResolveIndex, doc, det);
            }
          });
  connect(&core::FortlsLspClient::instance(), &core::FortlsLspClient::completionItemResolved,
          this, [this](int reqId, const QString& doc, const QString& det) {
            if (reqId == m_pendingResolveReqId && m_pendingResolveIndex >= 0) {
              applyResolvedDocumentation(m_pendingResolveIndex, doc, det);
            }
          });

  reloadStyle();
  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this,
          [this](const QString&) { reloadStyle(); });

  connect(this, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
            if (!current) return;
            bool ok = false;
            const int idx = current->data(1, Qt::UserRole + 1).toInt(&ok);
            if (ok) updatePreviewForIndex(idx);
          });
  connect(this, &QTreeWidget::itemEntered, this, [this](QTreeWidgetItem* hovered, int) {
    if (!hovered) return;
    bool ok = false;
    const int idx = hovered->data(1, Qt::UserRole + 1).toInt(&ok);
    if (ok) updatePreviewForIndex(idx);
  });

  connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
    if (item) {
      const QString ins = item->data(1, Qt::UserRole).toString();
      bool ok = false;
      const int idx = item->data(1, Qt::UserRole + 1).toInt(&ok);
      emit itemChosen(ins);
      if (ok && idx >= 0 && idx < m_items.size()) {
        emit completionAccepted(m_items.at(idx));
      }
      hide();
    }
  });
}

LspCompletionPopup::~LspCompletionPopup() {
  if (m_previewDrawer) {
    m_previewDrawer->hide();
    delete m_previewDrawer;
    m_previewDrawer = nullptr;
  }
}

QWidget* LspCompletionPopup::previewDrawerWidget() const noexcept {
  return m_previewDrawer;
}

QString LspCompletionPopup::previewDrawerTitleText() const {
  return m_previewDrawer ? m_previewDrawer->titleText() : QString();
}

QString LspCompletionPopup::previewDrawerMetaText() const {
  return m_previewDrawer ? m_previewDrawer->metaText() : QString();
}

QString LspCompletionPopup::previewDrawerBodyText() const {
  return m_previewDrawer ? m_previewDrawer->bodyText() : QString();
}

void LspCompletionPopup::setPreviewDrawerEnabled(bool enabled, bool persist) {
  m_previewDrawerEnabled = enabled;
  if (persist) core::ConfigManager::instance().setShowCompletionPreviewDrawer(enabled);
  if (!enabled && m_previewDrawer) {
    m_previewDrawer->hide();
  } else if (enabled && isVisible() && m_activePreviewIndex >= 0 && canShowPopup()) {
    ScopedBoolGuard guard(m_inShowTransition);
    updatePreviewForIndex(m_activePreviewIndex);
    bindTransientParent(m_previewDrawer);
    syncPreviewDrawerGeometry();
    m_previewDrawer->show();
  }
  reloadStyle();
}

void LspCompletionPopup::togglePreviewDrawer() {
  setPreviewDrawerEnabled(!m_previewDrawerEnabled, true);
}

void LspCompletionPopup::reloadStyle() {
  const auto pal = core::managers::ThemeManager::paletteForTheme(
      core::managers::ThemeManager::instance().activeThemeId());
  const QColor accent(pal.accentHex);
  const QColor hoverBg(pal.headerHex);
  const QString selBgCss = QStringLiteral("rgba(%1, %2, %3, 0.22)")
                               .arg(accent.red())
                               .arg(accent.green())
                               .arg(accent.blue());
  QPalette p = palette();
  for (auto cg : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
    p.setColor(cg, QPalette::Window, QColor(pal.canvasHex));
    p.setColor(cg, QPalette::Base, QColor(pal.canvasHex));
    p.setColor(cg, QPalette::Text, QColor(pal.textHex));
  }
  setPalette(p);
  if (viewport()) viewport()->setPalette(p);

  setStyleSheet(QStringLiteral(
      "QTreeWidget#lspCompletionPopup { background-color: %1; border: 1px solid %2; border-radius: 6px; "
      "padding: 4px 28px 4px 2px; outline: none; show-decoration-selected: 1; }\n"
      "QTreeWidget#lspCompletionPopup > QWidget { background-color: %1; }\n"
      "QTreeWidget#lspCompletionPopup::item { padding: 3px 6px; color: %3; border: none; }\n"
      "QTreeWidget#lspCompletionPopup::item:selected, "
      "QTreeWidget#lspCompletionPopup::item:selected:active, "
      "QTreeWidget#lspCompletionPopup::item:selected:!active { background-color: %4; color: %3; border: none; }\n"
      "QTreeWidget#lspCompletionPopup::item:hover:!selected { background-color: %5; }\n")
      .arg(pal.canvasHex, pal.accentHex, pal.textHex, selBgCss, hoverBg.name()));
  const QColor detailFg(pal.mutedTextHex);
  const QColor canvasBg(pal.canvasHex);
  auto badgeColorFor = [&](const core::ClangdLspClient::LspCompletionItem& it) -> QColor {
    QColor c(pal.infoHex);
    if (it.kindLabel == QStringLiteral("Field")) {
      c = QColor(pal.warningHex);
    } else if (it.kindLabel == QStringLiteral("Method") || it.kindLabel == QStringLiteral("Function")) {
      c = QColor(pal.accentHex);
    } else if (it.kindLabel == QStringLiteral("Struct") || it.kindLabel == QStringLiteral("Class")) {
      c = QColor(pal.successHex);
    } else if (it.kindLabel == QStringLiteral("Keyword")) {
      c = QColor(pal.errorHex);
    } else if (it.kindLabel == QStringLiteral("Macro") || it.kindLabel == QStringLiteral("Constant")) {
      c = QColor(pal.warningHex);
    } else if (it.isSnippet || it.kindLabel == QStringLiteral("Snippet")) {
      c = QColor(pal.successHex);
    }
    if (core::managers::ThemeManager::ThemePalette::wcagContrastRatio(c, canvasBg) < 4.5) {
      c = QColor(pal.contrastTextFor(pal.canvasHex));
    }
    return c;
  };
  for (int i = 0; i < topLevelItemCount(); ++i) {
    if (auto* item = topLevelItem(i)) {
      item->setForeground(2, detailFg);
      if (i < m_items.size()) {
        const auto& it = m_items.at(i);
        const QColor badgeCol = badgeColorFor(it);
        item->setForeground(0, badgeCol);
        if (it.isSnippet || it.kindLabel == QStringLiteral("Snippet")) {
          item->setIcon(0, core::managers::ThemeManager::faIcon(fa::fa_puzzle_piece, badgeCol));
        }
      }
    }
  }
  if (m_drawerToggleBtn) {
    const QColor btnCol(m_previewDrawerEnabled ? pal.accentHex : pal.mutedTextHex);
    m_drawerToggleBtn->setIcon(core::managers::ThemeManager::faIcon(fa::fa_solid, fa::fa_circle_info, btnCol));
    m_drawerToggleBtn->setIconSize(QSize(13, 13));
    m_drawerToggleBtn->setStyleSheet(
        QStringLiteral("QToolButton { background-color: %1; border: 1px solid %2; border-radius: 4px; padding: 1px; }")
            .arg(pal.headerHex, pal.borderHex));
  }
  if (m_previewDrawer) m_previewDrawer->reloadChrome();
  updateColumnWidths();
}

void LspCompletionPopup::setItems(const QVector<core::ClangdLspClient::LspCompletionItem>& items) {
  clear();
  m_items = items;
  m_maxDetailWidth = 0;
  m_activePreviewIndex = -1;
  m_pendingResolveReqId = 0;
  m_pendingResolveIndex = -1;
  m_resolveTimer->stop();
  if (items.isEmpty()) {
    hide();
    return;
  }
  const auto pal = core::managers::ThemeManager::paletteForTheme(
      core::managers::ThemeManager::instance().activeThemeId());
  QFont labelFont = font();
  labelFont.setBold(true);
  const QFontMetrics labelFm(labelFont);
  const QFontMetrics detailFm(font());
  const int rowH = (std::max)(26, fontMetrics().height() + 8);
  int maxLabelW = 0;

  const QColor canvasBg(pal.canvasHex);
  auto legibleBadge = [&](const QString& hex) -> QColor {
    const QColor c(hex);
    if (c.isValid() &&
        core::managers::ThemeManager::ThemePalette::wcagContrastRatio(c, canvasBg) >= 4.5) {
      return c;
    }
    return QColor(pal.contrastTextFor(pal.canvasHex));
  };
  const QColor detailFg(pal.mutedTextHex);

  for (const auto& it : items) {
    auto* treeItem = new QTreeWidgetItem(this);
    QString badge = QStringLiteral("[v]");
    QColor badgeColor = legibleBadge(pal.infoHex);
    if (it.kindLabel == QStringLiteral("Field")) {
      badge = QStringLiteral("[f]");
      badgeColor = legibleBadge(pal.warningHex);
    } else if (it.kindLabel == QStringLiteral("Method") || it.kindLabel == QStringLiteral("Function")) {
      badge = QStringLiteral("[m]");
      badgeColor = legibleBadge(pal.accentHex);
    } else if (it.kindLabel == QStringLiteral("Struct") || it.kindLabel == QStringLiteral("Class")) {
      badge = QStringLiteral("[s]");
      badgeColor = legibleBadge(pal.successHex);
    } else if (it.kindLabel == QStringLiteral("Keyword")) {
      badge = QStringLiteral("[k]");
      badgeColor = legibleBadge(pal.errorHex);
    } else if (it.kindLabel == QStringLiteral("Macro") || it.kindLabel == QStringLiteral("Constant")) {
      badge = QStringLiteral("[#]");
      badgeColor = legibleBadge(pal.warningHex);
    } else if (it.isSnippet || it.kindLabel == QStringLiteral("Snippet")) {
      badge = QString();
      badgeColor = legibleBadge(pal.successHex);
      treeItem->setIcon(0, core::managers::ThemeManager::faIcon(fa::fa_puzzle_piece, badgeColor));
    }
    treeItem->setText(0, badge);
    treeItem->setForeground(0, badgeColor);
    treeItem->setTextAlignment(0, Qt::AlignCenter);

    treeItem->setText(1, it.label);
    treeItem->setData(1, Qt::UserRole, it.insertText.isEmpty() ? it.label : it.insertText);
    treeItem->setData(1, Qt::UserRole + 1, static_cast<int>(topLevelItemCount() - 1));
    treeItem->setFont(1, labelFont);
    treeItem->setTextAlignment(1, Qt::AlignLeft | Qt::AlignVCenter);
    maxLabelW = (std::max)(maxLabelW, labelFm.horizontalAdvance(it.label));

    treeItem->setText(2, it.detailType);
    treeItem->setForeground(2, detailFg);
    treeItem->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    if (!it.detailType.isEmpty()) {
      m_maxDetailWidth = (std::max)(m_maxDetailWidth, detailFm.horizontalAdvance(it.detailType));
    }
    treeItem->setSizeHint(0, QSize(0, rowH));
    addTopLevelItem(treeItem);
  }

  setCurrentItem(topLevelItem(0));
  updatePreviewForIndex(0);
  const int badgeW = (std::max)(46, fontMetrics().horizontalAdvance(QStringLiteral("[m]")) + 26);
  const int cappedDetailW = (m_maxDetailWidth > 0) ? (std::min)(m_maxDetailWidth + 24, 210) : 0;
  m_preferredWidth = std::clamp(badgeW + maxLabelW + cappedDetailW + 84, 420, 620);
  const int rowCount = (std::max)(1, (std::min)(8, topLevelItemCount()));
  resize(m_preferredWidth, rowCount * rowH + 14);
  updateColumnWidths();
}

void LspCompletionPopup::updatePreviewForIndex(int index) {
  if (index < 0 || index >= m_items.size() || !m_previewDrawer) return;
  m_activePreviewIndex = index;
  m_resolveTimer->stop();

  const auto& item = m_items[index];
  if (item.isSnippet || item.kindLabel == QStringLiteral("Snippet")) {
    m_previewDrawer->setSnippetContent(item);
  } else {
    const bool needsResolve =
        item.documentation.trimmed().isEmpty() && !item.rawLspItem.isEmpty();
    m_previewDrawer->setSymbolContent(item, needsResolve);
    if (needsResolve && m_previewDrawerEnabled) {
      m_resolveTimer->start();
    }
  }
  if (isVisible() && m_previewDrawerEnabled && canShowPopup()) {
    ScopedBoolGuard guard(m_inShowTransition);
    bindTransientParent(m_previewDrawer);
    syncPreviewDrawerGeometry();
    m_previewDrawer->show();
  }
}

void LspCompletionPopup::requestDeferredResolveForCurrent() {
  if (m_activePreviewIndex < 0 || m_activePreviewIndex >= m_items.size()) return;
  const auto& item = m_items[m_activePreviewIndex];
  if (!item.documentation.trimmed().isEmpty() || item.rawLspItem.isEmpty()) return;

  m_pendingResolveIndex = m_activePreviewIndex;
  m_pendingResolveReqId =
      m_isFortranContext
          ? core::FortlsLspClient::instance().resolveCompletionItemAsync(item.rawLspItem)
          : core::ClangdLspClient::instance().resolveCompletionItemAsync(item.rawLspItem);
  if (m_pendingResolveReqId <= 0 && m_previewDrawer) {
    m_previewDrawer->setSymbolContent(item, false);
  }
}

void LspCompletionPopup::applyResolvedDocumentation(int itemIndex,
                                                    const QString& documentation,
                                                    const QString& detail) {
  if (itemIndex < 0 || itemIndex >= m_items.size()) return;
  if (!documentation.trimmed().isEmpty()) {
    m_items[itemIndex].documentation = documentation.trimmed();
  }
  if (!detail.trimmed().isEmpty()) {
    m_items[itemIndex].detailType = detail.trimmed();
    if (auto* ti = topLevelItem(itemIndex)) ti->setText(2, m_items[itemIndex].detailType);
  }
  if (itemIndex == m_activePreviewIndex && m_previewDrawer) {
    m_previewDrawer->setSymbolContent(m_items[itemIndex], false);
  }
}

void LspCompletionPopup::bindTransientParent(QWidget* popupWidget) const {
  if (!popupWidget) return;
  QWidget* p = parentWidget();
  QWidget* hostWin = p ? p->window() : nullptr;
  if (!hostWin || !hostWin->isVisible() || !hostWin->windowHandle()) return;
  if (!popupWidget->windowHandle()) (void)popupWidget->winId();
  if (QWindow* wh = popupWidget->windowHandle();
      wh && wh != hostWin->windowHandle() && wh->transientParent() != hostWin->windowHandle()) {
    wh->setTransientParent(hostWin->windowHandle());
  }
}

void LspCompletionPopup::syncPreviewDrawerGeometry() {
  if (!m_previewDrawer) return;
  if (canShowPopup()) bindTransientParent(m_previewDrawer);
  const QRect popupRect =
      (m_hasExplicitPosition && m_lastClampedRect.isValid()) ? m_lastClampedRect : frameGeometry();
  const QScreen* scr = QGuiApplication::screenAt(popupRect.topLeft());
  if (!scr) scr = screen() ? screen() : QGuiApplication::primaryScreen();
  QRect avail =
      (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry() : QRect(0, 0, 1440, 900);
  if (parentWidget() && parentWidget()->window() &&
      QGuiApplication::platformName() == QLatin1String("offscreen")) {
    avail = avail.united(parentWidget()->window()->frameGeometry());
  }

  const int drawerW = (std::min)(m_previewDrawer->width(), (std::max)(260, avail.width() - 12));
  const int drawerH = (std::max)(popupRect.height(), 170);
  int x = popupRect.right() + 5;
  int y = (m_flippedAboveCursor && drawerH > popupRect.height())
              ? (std::max)(avail.top() + 6, popupRect.bottom() + 1 - drawerH)
              : popupRect.top();
  if (x + drawerW <= avail.right() - 6) {
    // Fits cleanly to the right of LspCompletionPopup.
  } else if (popupRect.left() - drawerW - 5 >= avail.left() + 6) {
    // Fits cleanly to the left of LspCompletionPopup.
    x = popupRect.left() - drawerW - 5;
  } else {
    // Narrow screen: dock vertically below or above popupRect so the two windows never overlap.
    x = std::clamp(popupRect.left(), avail.left() + 6,
                   (std::max)(avail.left() + 6, avail.right() - drawerW - 6));
    if (popupRect.bottom() + 5 + drawerH <= avail.bottom() - 6) {
      y = popupRect.bottom() + 5;
    } else if (popupRect.top() - drawerH - 5 >= avail.top() + 6) {
      y = popupRect.top() - drawerH - 5;
    } else {
      y = popupRect.bottom() + 5;
    }
    m_previewDrawer->setGeometry(x, y, drawerW, drawerH);
    if (m_previewDrawer->windowHandle()) m_previewDrawer->windowHandle()->setPosition(x, y);
    return;
  }
  if (y + drawerH > avail.bottom() - 6) {
    y = (std::max)(avail.top() + 6, avail.bottom() - drawerH - 6);
  }
  m_previewDrawer->setGeometry(x, y, drawerW, drawerH);
  if (m_previewDrawer->windowHandle()) m_previewDrawer->windowHandle()->setPosition(x, y);
}

void LspCompletionPopup::updateColumnWidths() {
  if (!header()) return;
  const int availW = (std::max)(
      220, (viewport() && viewport()->width() > 0) ? viewport()->width() : (std::max)(220, width() - 4));
  const int badgeW = (std::max)(46, fontMetrics().horizontalAdvance(QStringLiteral("[m]")) + 26);
  const int maxDetailAllowed = (std::max)(72, (availW * 35) / 100);
  const int detailW =
      (m_maxDetailWidth > 0) ? (std::min)(m_maxDetailWidth + 24, maxDetailAllowed) : 0;
  setColumnWidth(0, badgeW);
  setColumnWidth(2, (std::min)(detailW + 16, maxDetailAllowed));
  if (m_drawerToggleBtn) {
    m_drawerToggleBtn->move(width() - m_drawerToggleBtn->width() - 6, 4);
    m_drawerToggleBtn->raise();
  }
}

void LspCompletionPopup::paintEvent(QPaintEvent* event) {
  if (viewport()) {
    const auto pal = core::managers::ThemeManager::activePalette();
    QPainter bg(viewport());
    bg.fillRect(viewport()->rect(), QColor(pal.canvasHex));
  }
  QTreeWidget::paintEvent(event);
}

void LspCompletionPopup::resizeEvent(QResizeEvent* event) {
  QTreeWidget::resizeEvent(event);
  updateColumnWidths();
  if (isVisible() && m_previewDrawerEnabled && m_previewDrawer) syncPreviewDrawerGeometry();
}

void LspCompletionPopup::moveEvent(QMoveEvent* event) {
  QTreeWidget::moveEvent(event);
  if (isVisible() && m_previewDrawerEnabled && m_previewDrawer) syncPreviewDrawerGeometry();
}

bool LspCompletionPopup::canShowPopup() const {
  if (QWidget* p = parentWidget()) {
    if (!p->isVisible()) return false;
    if (QWidget* w = p->window()) {
      if (!w->isVisible() || w->isMinimized()) return false;
    }
  }
  return true;
}

bool LspCompletionPopup::eventFilter(QObject* watched, QEvent* event) {
  if (isVisible() && event) {
    switch (event->type()) {
      case QEvent::ApplicationDeactivate:
        if (!m_inShowTransition) hide();
        break;
      case QEvent::WindowDeactivate:
        if (!m_inShowTransition && parentWidget() && watched == parentWidget()->window()) {
          QWindow* fw = QGuiApplication::focusWindow();
          const bool onPopupSurface =
              fw && ((windowHandle() && fw == windowHandle()) ||
                     (m_previewDrawer && m_previewDrawer->windowHandle() &&
                      fw == m_previewDrawer->windowHandle()));
          if (!onPopupSurface) hide();
        }
        break;
      case QEvent::WindowStateChange:
        if (parentWidget() && watched == parentWidget()->window() &&
            parentWidget()->window()->isMinimized()) {
          hide();
        }
        break;
      case QEvent::Hide:
      case QEvent::Close:
        if (parentWidget() && (watched == parentWidget() || watched == parentWidget()->window())) {
          hide();
        }
        break;
      case QEvent::MouseButtonPress: {
        auto* me = static_cast<QMouseEvent*>(event);
        const QPoint gp = me->globalPosition().toPoint();
        auto* ww = qobject_cast<QWidget*>(watched);
        const bool inSelf =
            frameGeometry().contains(gp) || (ww && (ww == this || isAncestorOf(ww)));
        const bool inDrawer =
            m_previewDrawer && m_previewDrawer->isVisible() &&
            (m_previewDrawer->frameGeometry().contains(gp) ||
             (ww && (ww == m_previewDrawer || m_previewDrawer->isAncestorOf(ww))));
        if (!inSelf && !inDrawer) hide();
        break;
      }
      case QEvent::FocusOut:
        if (!m_inShowTransition && parentWidget()) {
          auto* ww = qobject_cast<QWidget*>(watched);
          QWidget* proxy = parentWidget()->focusProxy();
          const bool fromHostInput =
              ww && (ww == parentWidget() ||
                     (proxy ? (ww == proxy || proxy->isAncestorOf(ww))
                            : parentWidget()->isAncestorOf(ww)));
          if (fromHostInput) {
            QWidget* fw = QApplication::focusWidget();
            const bool inPopup =
                fw && (fw == this || isAncestorOf(fw) ||
                       (m_previewDrawer &&
                        (fw == m_previewDrawer || m_previewDrawer->isAncestorOf(fw))));
            const bool stillInHostInput =
                fw && (fw == parentWidget() ||
                       (proxy ? (fw == proxy || proxy->isAncestorOf(fw)) : (fw == ww)));
            if (!inPopup && !stillInHostInput) hide();
          }
        }
        break;
      default:
        break;
    }
  }
  return QTreeWidget::eventFilter(watched, event);
}

void LspCompletionPopup::setVisible(bool visible) {
  if (visible && !canShowPopup()) {
    if (m_previewDrawer && m_previewDrawer->isVisible()) m_previewDrawer->hide();
    return;
  }
  if (visible) {
    ScopedBoolGuard guard(m_inShowTransition);
    bindTransientParent(this);
    if (m_hasExplicitPosition && m_lastClampedRect.isValid()) setGeometry(m_lastClampedRect);
    QTreeWidget::setVisible(true);
    if (m_hasExplicitPosition && m_lastClampedRect.isValid()) {
      if (pos() != m_lastClampedRect.topLeft()) move(m_lastClampedRect.topLeft());
      if (windowHandle()) windowHandle()->setPosition(m_lastClampedRect.topLeft());
    }
    return;
  }
  QTreeWidget::setVisible(false);
}

void LspCompletionPopup::showEvent(QShowEvent* event) {
  ScopedBoolGuard guard(m_inShowTransition);
  QTreeWidget::showEvent(event);
  if (m_hasExplicitPosition && m_lastClampedRect.isValid()) {
    if (pos() != m_lastClampedRect.topLeft()) move(m_lastClampedRect.topLeft());
    if (windowHandle()) windowHandle()->setPosition(m_lastClampedRect.topLeft());
  }
  updateColumnWidths();
  if (m_previewDrawerEnabled && m_previewDrawer && !m_items.isEmpty() && canShowPopup()) {
    bindTransientParent(m_previewDrawer);
    syncPreviewDrawerGeometry();
    m_previewDrawer->show();
  }
}

void LspCompletionPopup::hideEvent(QHideEvent* event) {
  m_resolveTimer->stop();
  if (m_previewDrawer) m_previewDrawer->hide();
  QTreeWidget::hideEvent(event);
}

QRect LspCompletionPopup::clampGeometryToScreen(const QPoint& globalTopLeft, int preferredWidth,
                                                const QRect& availGeometry, int anchorHeight) const {
  const QRect avail = availGeometry.isValid() ? availGeometry : QRect(0, 0, 1366, 768);
  const int rowH = (std::max)(26, fontMetrics().height() + 8);
  const int rowCount = (std::max)(1, (std::min)(8, topLevelItemCount()));
  const int requestedW = (preferredWidth > 0) ? preferredWidth : m_preferredWidth;
  const int popupW = (std::min)((std::max)(240, requestedW), (std::max)(200, avail.width() - 16));
  const int popupH = (std::min)(rowCount * rowH + 14, (std::max)(120, avail.height() - 16));
  const int maxLeft = (std::max)(avail.left() + 8, avail.left() + avail.width() - popupW - 8);
  const int x = std::clamp(globalTopLeft.x(), avail.left() + 8, maxLeft);
  int y = globalTopLeft.y();
  if (y + popupH > avail.top() + avail.height() - 8) {
    const int flippedY = globalTopLeft.y() - (std::max)(0, anchorHeight) - popupH - 4;
    if (flippedY >= avail.top() + 8) {
      y = flippedY;
    } else {
      y = (std::max)(avail.top() + 8, avail.top() + avail.height() - popupH - 8);
    }
  } else if (y < avail.top() + 8) {
    y = avail.top() + 8;
  }
  return QRect(x, y, popupW, popupH);
}

void LspCompletionPopup::positionBelow(const QPoint& globalTopLeft, int preferredWidth,
                                       int anchorHeight) {
  const QScreen* scr = QGuiApplication::screenAt(globalTopLeft);
  if (!scr) scr = screen() ? screen() : QGuiApplication::primaryScreen();
  QRect avail = (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry()
                                                            : QRect(0, 0, 1366, 768);
  if (parentWidget() && parentWidget()->window() &&
      QGuiApplication::platformName() == QLatin1String("offscreen")) {
    avail = avail.united(parentWidget()->window()->frameGeometry());
  }
  const int targetW =
      (preferredWidth > 0) ? (std::max)(preferredWidth, m_preferredWidth) : m_preferredWidth;
  const QRect clamped = clampGeometryToScreen(globalTopLeft, targetW, avail, anchorHeight);
  m_flippedAboveCursor = (clamped.top() < globalTopLeft.y() - 4);
  m_lastClampedRect = clamped;
  m_hasExplicitPosition = true;
  if (canShowPopup()) bindTransientParent(this);
  setGeometry(clamped);
  if (windowHandle()) windowHandle()->setPosition(clamped.topLeft());
  updateColumnWidths();
  if (isVisible() && m_previewDrawerEnabled) syncPreviewDrawerGeometry();
}

bool LspCompletionPopup::selectCurrent() {
  auto* cur = currentItem();
  if (cur) {
    const QString ins = cur->data(1, Qt::UserRole).toString();
    bool ok = false;
    const int idx = cur->data(1, Qt::UserRole + 1).toInt(&ok);
    emit itemChosen(ins);
    if (ok && idx >= 0 && idx < m_items.size()) {
      emit completionAccepted(m_items.at(idx));
    }
    hide();
    return true;
  }
  return false;
}

void LspCompletionPopup::selectNext() {
  const int curIdx = indexOfTopLevelItem(currentItem());
  if (curIdx < topLevelItemCount() - 1) {
    setCurrentItem(topLevelItem(curIdx + 1));
  }
}

void LspCompletionPopup::selectPrevious() {
  const int curIdx = indexOfTopLevelItem(currentItem());
  if (curIdx > 0) {
    setCurrentItem(topLevelItem(curIdx - 1));
  }
}

void LspCompletionPopup::keyPressEvent(QKeyEvent* event) {
  if (!event) return;
  if ((event->modifiers() & Qt::ControlModifier) &&
      (event->key() == Qt::Key_Space || event->key() == Qt::Key_Q)) {
    togglePreviewDrawer();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Tab) {
    selectCurrent();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    hide();
    event->accept();
    return;
  }
  QTreeWidget::keyPressEvent(event);
}

}  // namespace gridlock::ui
