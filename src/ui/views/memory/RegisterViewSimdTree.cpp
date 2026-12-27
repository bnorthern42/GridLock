/**
 * @file RegisterViewSimdTree.cpp
 * @brief Collapsible grouped register tree, expandable SIMD vector lanes (`f32`/`f64`/`i32`/`i64`/`hex`),
 *        per-lane step diffing, interactive AVX-512 opmask (`k0`-`k7`) toggles, decoded status
 *        bitfields (`RFLAGS`/`MXCSR`/`NZCV`/`FPCR`/`fcsr`), typed `x/FMT` memory jumps, and
 *        hardware address watchpoint shortcuts for `RegisterView`.
 */

#include "RegisterView.hpp"
#include "RegisterViewFlowLayout.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QMetaObject>
#include <QPainter>
#include <QSplitter>
#include <QTabWidget>
#include <QVBoxLayout>

#include <memory>
#include <utility>

namespace gridlock::ui {

namespace {

using namespace core::hpc;

constexpr int kRoleRegName = Qt::UserRole;
constexpr int kRoleEffectiveAddr = Qt::UserRole + 1;
constexpr int kRoleHasAddr = Qt::UserRole + 2;
constexpr int kRoleMaskReg = Qt::UserRole + 3;
constexpr int kRoleMaskBit = Qt::UserRole + 4;
constexpr int kRoleGroupKind = Qt::UserRole + 5;

class EmptyHintRegisterTree final : public QTreeWidget {
 public:
  explicit EmptyHintRegisterTree(QWidget* parent = nullptr) : QTreeWidget(parent) {}

 protected:
  void paintEvent(QPaintEvent* event) override {
    QTreeWidget::paintEvent(event);
    if (topLevelItemCount() > 0 || !viewport()) return;
    QPainter p(viewport());
    const auto pal = core::ThemeManager::activePalette();
    p.setPen(QColor(pal.mutedTextHex));
    p.setFont(core::ThemeManager::uiFont());
    p.drawText(viewport()->rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap,
               tr("No registers loaded.\nPause a debug session to inspect CPU and SIMD registers."));
  }
};

}  // namespace

void RegisterView::buildSimdTreeToolbarAndTabs(QWidget* layoutHost) {
  auto* mainLayout = qobject_cast<QVBoxLayout*>(layoutHost->layout());
  if (!mainLayout) return;

  auto* bar = new QWidget(this);
  bar->setObjectName(QStringLiteral("registerSimdToolbar"));
  QSizePolicy barSp(QSizePolicy::Expanding, QSizePolicy::Preferred);
  barSp.setHeightForWidth(true);
  bar->setSizePolicy(barSp);
  auto* hb = new detail::CompactFlowLayout(bar, 2, 4, 2);
  hb->setContentsMargins(3, 1, 3, 1);

  m_archBadgeLabel = new QLabel(QStringLiteral("ARCH: -"), bar);
  m_archBadgeLabel->setObjectName(QStringLiteral("registerArchBadge"));
  hb->addWidget(m_archBadgeLabel);

  auto* simdPair = new QWidget(bar);
  simdPair->setObjectName(QStringLiteral("registerSimdFormatGroup"));
  auto* simdPairLay = new QHBoxLayout(simdPair);
  simdPairLay->setContentsMargins(0, 0, 0, 0);
  simdPairLay->setSpacing(4);
  simdPairLay->addWidget(new QLabel(tr("SIMD:"), simdPair));
  m_laneFormatCombo = new QComboBox(simdPair);
  m_laneFormatCombo->setObjectName(QStringLiteral("simdLaneFormatCombo"));
  m_laneFormatCombo->setAccessibleName(tr("SIMD lane format"));
  m_laneFormatCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  m_laneFormatCombo->addItem(QStringLiteral("f32"), static_cast<int>(SimdLaneFormat::Float32));
  m_laneFormatCombo->addItem(QStringLiteral("f64"), static_cast<int>(SimdLaneFormat::Float64));
  m_laneFormatCombo->addItem(QStringLiteral("i8"), static_cast<int>(SimdLaneFormat::Int8));
  m_laneFormatCombo->addItem(QStringLiteral("i16"), static_cast<int>(SimdLaneFormat::Int16));
  m_laneFormatCombo->addItem(QStringLiteral("i32"), static_cast<int>(SimdLaneFormat::Int32));
  m_laneFormatCombo->addItem(QStringLiteral("i64"), static_cast<int>(SimdLaneFormat::Int64));
  m_laneFormatCombo->addItem(QStringLiteral("hex"), static_cast<int>(SimdLaneFormat::Hex));
  connect(m_laneFormatCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    if (!m_laneFormatCombo) return;
    setSimdLaneFormat(static_cast<SimdLaneFormat>(m_laneFormatCombo->currentData().toInt()));
  });
  simdPairLay->addWidget(m_laneFormatCombo);
  hb->addWidget(simdPair);

  m_opmaskCombo = new QComboBox(bar);
  m_opmaskCombo->setObjectName(QStringLiteral("avx512OpmaskCombo"));
  m_opmaskCombo->setAccessibleName(tr("AVX-512 opmask register"));
  m_opmaskCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  m_opmaskCombo->addItem(tr("Mask: Off"), QString());
  m_opmaskCombo->setVisible(false);
  connect(m_opmaskCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    if (!m_opmaskCombo) return;
    setActiveOpmaskRegister(m_opmaskCombo->currentData().toString());
  });
  hb->addWidget(m_opmaskCombo);
  mainLayout->addWidget(bar);

  // Compact hardware FP exception trap controls (FE_INVALID / FE_DIVBYZERO / FE_OVERFLOW / FE_UNDERFLOW).
  auto* fpTrapBar = new QWidget(this);
  fpTrapBar->setObjectName(QStringLiteral("registerFpTrapBar"));
  QSizePolicy fpSp(QSizePolicy::Expanding, QSizePolicy::Preferred);
  fpSp.setHeightForWidth(true);
  fpTrapBar->setSizePolicy(fpSp);
  auto* fhb = new detail::CompactFlowLayout(fpTrapBar, 2, 4, 2);
  fhb->setContentsMargins(3, 1, 3, 1);
  auto* fpLabel = new QLabel(tr("FP Traps:"), fpTrapBar);
  fpLabel->setToolTip(tr("Hardware SIGFPE trap controls (direct MXCSR/FCTRL/FPCR register masks)"));
  fhb->addWidget(fpLabel);

  auto makeTrapCheck = [&](const QString& text, const QString& objName, const QString& accessible, const QString& tip) {
    auto* cb = new QCheckBox(text, fpTrapBar);
    cb->setObjectName(objName);
    cb->setAccessibleName(accessible);
    cb->setToolTip(tip);
    connect(cb, &QCheckBox::toggled, this, [this](bool) {
      emit fpTrapMaskChanged(m_focusedRank, fpTrapMask());
    });
    fhb->addWidget(cb);
    return cb;
  };
  m_trapInvalidCheck = makeTrapCheck(tr("INV"), QStringLiteral("fpTrapInvalidCheck"),
                                     tr("Trap floating-point invalid operations"),
                                     tr("Trap FE_INVALID (0/0, Inf-Inf, sqrt(-1), sNaN)"));
  m_trapDivZeroCheck = makeTrapCheck(tr("DIV0"), QStringLiteral("fpTrapDivZeroCheck"),
                                     tr("Trap floating-point divide by zero"),
                                     tr("Trap FE_DIVBYZERO (finite / 0.0)"));
  m_trapOverflowCheck = makeTrapCheck(tr("OVF"), QStringLiteral("fpTrapOverflowCheck"),
                                      tr("Trap floating-point overflow"),
                                      tr("Trap FE_OVERFLOW (exponent overflow to Inf)"));
  m_trapUnderflowCheck = makeTrapCheck(tr("UNF"), QStringLiteral("fpTrapUnderflowCheck"),
                                       tr("Trap floating-point underflow"),
                                       tr("Trap FE_UNDERFLOW (subnormal / flush to 0)"));
  mainLayout->addWidget(fpTrapBar);

  // Live MXCSR (FTZ/DAZ) / FPCR (FZ) subnormal flushing audit banner.
  m_ftzDazBanner = new QLabel(this);
  m_ftzDazBanner->setObjectName(QStringLiteral("fpFtzDazBanner"));
  m_ftzDazBanner->setWordWrap(true);
  m_ftzDazBanner->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Maximum);
  m_ftzDazBanner->setVisible(false);
  mainLayout->addWidget(m_ftzDazBanner);

  m_tree = new EmptyHintRegisterTree(this);
  m_tree->setObjectName(QStringLiteral("registerTreeWidget"));
  m_tree->setAccessibleName(tr("Grouped and SIMD registers tree"));
  m_tree->setColumnCount(2);
  m_tree->setHeaderLabels({tr("REGISTER / LANE"), tr("VALUE / DECODED")});
  m_tree->setAlternatingRowColors(true);
  m_tree->setUniformRowHeights(true);
  m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_tree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_tree->setTextElideMode(Qt::ElideNone);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  m_tree->header()->setStretchLastSection(false);
  m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_tree->header(), &QHeaderView::sectionResized, this, [this](int idx, int, int) {
    if (!m_adjustingColumns && idx == 0) m_userResizedTreeCol0 = true;
  });
  connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem*) { updateResponsiveColumnWidths(); });
  connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem*) { updateResponsiveColumnWidths(); });

  auto toggleMaskIfApplicable = [this](QTreeWidgetItem* item) {
    if (!item) return false;
    const QString maskReg = item->data(0, kRoleMaskReg).toString();
    const int maskBit = item->data(0, kRoleMaskBit).toInt();
    if (!maskReg.isEmpty() && maskBit >= 0) {
      (void)toggleOpmaskBit(maskReg, maskBit);
      return true;
    }
    return false;
  };
  connect(m_tree, &QTreeWidget::itemClicked, this, [toggleMaskIfApplicable](QTreeWidgetItem* item, int) {
    (void)toggleMaskIfApplicable(item);
  });
  connect(m_tree, &QTreeWidget::itemActivated, this, [this, toggleMaskIfApplicable](QTreeWidgetItem* item, int) {
    if (!item) return;
    if (toggleMaskIfApplicable(item)) return;
    if (item->data(0, kRoleHasAddr).toBool()) {
      const uint64_t addr = item->data(0, kRoleEffectiveAddr).toULongLong();
      if (addr != 0ULL) emit addressActivated(addr);
      return;
    }
    const QString reg = item->data(0, kRoleRegName).toString();
    if (!reg.isEmpty()) (void)activateRegister(reg);
  });

  connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if (!item) return;
    const QString reg = item->data(0, kRoleRegName).toString();
    const bool hasAddr = item->data(0, kRoleHasAddr).toBool();
    const uint64_t addr = item->data(0, kRoleEffectiveAddr).toULongLong();
    if (reg.isEmpty() && !hasAddr) return;
    std::unique_ptr<QMenu> menu(createRegisterContextMenu(reg, addr, hasAddr, this));
    if (menu && !menu->isEmpty()) {
      menu->exec(m_tree->viewport()->mapToGlobal(pos));
    }
  });

  m_viewTabs = new QTabWidget(this);
  m_viewTabs->setObjectName(QStringLiteral("registerViewTabs"));
  m_viewTabs->setUsesScrollButtons(true);
  m_viewTabs->setElideMode(Qt::ElideNone);
  m_viewTabs->addTab(m_tree, tr("Grouped & SIMD"));
  m_viewTabs->addTab(m_table, tr("Flat Table"));
  connect(m_viewTabs, &QTabWidget::currentChanged, this, [this](int) { updateResponsiveColumnWidths(); });

  m_contentSplitter = new QSplitter(Qt::Vertical, this);
  m_contentSplitter->setObjectName(QStringLiteral("registerViewVerticalSplitter"));
  m_contentSplitter->setChildrenCollapsible(false);
  m_contentSplitter->setHandleWidth(3);
  if (m_abiSection) {
    m_contentSplitter->addWidget(m_abiSection);
    m_contentSplitter->setStretchFactor(0, 0);
  }
  m_contentSplitter->addWidget(m_viewTabs);
  m_contentSplitter->setStretchFactor(m_contentSplitter->indexOf(m_viewTabs), 1);
  mainLayout->addWidget(m_contentSplitter, 1);
}

void RegisterView::setSimdLaneFormat(SimdLaneFormat format) {
  if (m_laneFormat == format) return;
  m_laneFormat = format;
  if (m_laneFormatCombo) {
    const int idx = m_laneFormatCombo->findData(static_cast<int>(format));
    if (idx >= 0 && m_laneFormatCombo->currentIndex() != idx) {
      m_laneFormatCombo->blockSignals(true);
      m_laneFormatCombo->setCurrentIndex(idx);
      m_laneFormatCombo->blockSignals(false);
    }
  }
  if (!m_lastOrderedRegs.isEmpty()) rebuildRegisterTree(m_lastOrderedRegs);
}

void RegisterView::setActiveOpmaskRegister(const QString& maskRegName) {
  const QString clean = maskRegName.trimmed().toLower();
  if (m_activeOpmaskReg == clean) return;
  m_activeOpmaskReg = clean;
  if (m_opmaskCombo) {
    const int idx = m_opmaskCombo->findData(clean);
    if (idx >= 0 && m_opmaskCombo->currentIndex() != idx) {
      m_opmaskCombo->blockSignals(true);
      m_opmaskCombo->setCurrentIndex(idx);
      m_opmaskCombo->blockSignals(false);
    }
  }
  if (!m_lastOrderedRegs.isEmpty()) rebuildRegisterTree(m_lastOrderedRegs);
}

bool RegisterView::toggleOpmaskBit(const QString& maskRegName, int bitIndex) {
  const QString key = maskRegName.trimmed().toLower();
  if (!RegisterCatalog::isMaskRegister(key) || bitIndex < 0 || bitIndex >= 64) return false;
  const uint64_t cur = m_opmaskValues.value(key, 0ULL);
  const uint64_t next = RegisterCatalog::toggleMaskBit(cur, bitIndex);
  m_opmaskValues.insert(key, next);
  m_activeOpmaskReg = key;
  const QString hexVal = QStringLiteral("0x%1").arg(next, 0, 16);
  for (auto& pair : m_lastOrderedRegs) {
    if (pair.first.trimmed().compare(key, Qt::CaseInsensitive) == 0) {
      pair.second = hexVal;
    }
  }
  m_currentRegisters.insert(key, hexVal);
  m_modifiedRegisters.insert(key);
  rebuildRegisterTree(m_lastOrderedRegs);
  emit registerEditRequested(m_focusedRank, key, hexVal);
  return true;
}

void RegisterView::updateFromMiPayloads(const QString& namesMiPayload,
                                        const QString& valuesMiPayload,
                                        const QString& changedMiPayload) {
  const QVector<QString> names = RegisterCatalog::parseMiRegisterNames(namesMiPayload);
  const auto values = RegisterCatalog::parseMiRegisterValues(valuesMiPayload, names);
  const QSet<QString> miChanged = RegisterCatalog::parseMiChangedRegisters(changedMiPayload, names);
  applyRegisterMap(values, miChanged);
}

void RegisterView::setTargetElfMachine(uint16_t eMachine) {
  setPreferredArchitecture(RegisterCatalog::architectureFromElfMachine(eMachine));
}

void RegisterView::setPreferredArchitecture(CpuArch arch) {
  m_preferredArch = arch;
  const CpuArch activeArch = effectiveArchitecture();
  if (m_archBadgeLabel) {
    m_archBadgeLabel->setText(activeArch == CpuArch::Unknown
                                  ? QStringLiteral("ARCH: —")
                                  : QStringLiteral("ARCH: %1").arg(RegisterCatalog::architectureLabel(activeArch)));
  }
  if (!m_lastOrderedRegs.isEmpty()) {
    rebuildRegisterTree(m_lastOrderedRegs);
  }
}

uint64_t RegisterView::stackPointerValue(bool* okOut) const {
  if (okOut) *okOut = false;
  QStringList candidates;
  switch (effectiveArchitecture()) {
    case CpuArch::X86_64:
      candidates = {QStringLiteral("rsp"), QStringLiteral("esp"), QStringLiteral("sp")};
      break;
    case CpuArch::X86_32:
      candidates = {QStringLiteral("esp"), QStringLiteral("rsp"), QStringLiteral("sp")};
      break;
    case CpuArch::Arm32:
      candidates = {QStringLiteral("sp"), QStringLiteral("r13"), QStringLiteral("rsp"), QStringLiteral("esp")};
      break;
    case CpuArch::AArch64:
    case CpuArch::RiscV64:
      candidates = {QStringLiteral("sp"), QStringLiteral("rsp"), QStringLiteral("esp")};
      break;
    case CpuArch::Unknown:
      candidates = {QStringLiteral("rsp"), QStringLiteral("sp"), QStringLiteral("esp"), QStringLiteral("r13")};
      break;
  }
  for (const QString& key : candidates) {
    const auto it = m_currentRegisters.constFind(key);
    if (it == m_currentRegisters.constEnd()) continue;
    uint64_t val = 0ULL;
    if (RegisterCatalog::parseScalarValue(it.value(), &val) && val != 0ULL) {
      if (okOut) *okOut = true;
      return val;
    }
  }
  return 0ULL;
}

void RegisterView::expandPrimaryCpuGroups() {
  if (m_viewTabs && m_tree) {
    m_viewTabs->setCurrentWidget(m_tree);
  }
  if (!m_tree) return;
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem* gi = m_tree->topLevelItem(i);
    if (!gi) continue;
    const auto grp = static_cast<RegisterGroup>(gi->data(0, kRoleGroupKind).toInt());
    if (grp == RegisterGroup::GeneralPurpose || grp == RegisterGroup::PointerAndFrame ||
        grp == RegisterGroup::StatusAndControl) {
      gi->setExpanded(true);
    }
  }
}

bool RegisterView::isGroupExpanded(RegisterGroup group) const {
  if (!m_tree) return false;
  const int target = static_cast<int>(group);
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem* gi = m_tree->topLevelItem(i);
    if (gi && gi->data(0, kRoleGroupKind).toInt() == target) {
      return gi->isExpanded();
    }
  }
  return false;
}

void RegisterView::rebuildRegisterTree(const QList<std::pair<QString, QString>>& orderedRegs) {
  if (!m_tree) return;

  QVector<QString> discoveredNames;
  discoveredNames.reserve(orderedRegs.size());
  for (const auto& p : orderedRegs) discoveredNames.append(p.first);
  m_detectedArch = RegisterCatalog::detectArchitecture(discoveredNames);
  const CpuArch activeArch = effectiveArchitecture();
  if (m_archBadgeLabel) {
    m_archBadgeLabel->setText(
        QStringLiteral("ARCH: %1").arg(RegisterCatalog::architectureLabel(activeArch)));
  }

  // Refresh AVX-512 opmask cache (k0-k7) and selector.
  QStringList maskRegs;
  for (const auto& p : orderedRegs) {
    const QString key = p.first.trimmed().toLower();
    if (RegisterCatalog::isMaskRegister(key)) {
      uint64_t mv = 0ULL;
      if (RegisterCatalog::parseScalarValue(p.second, &mv)) {
        m_opmaskValues.insert(key, mv);
      }
      maskRegs.append(key);
    }
  }
  if (m_opmaskCombo) {
    m_opmaskCombo->blockSignals(true);
    m_opmaskCombo->clear();
    m_opmaskCombo->addItem(tr("Mask: Off"), QString());
    for (const QString& mk : maskRegs) {
      const uint64_t mv = m_opmaskValues.value(mk, 0ULL);
      m_opmaskCombo->addItem(QStringLiteral("%1 (0x%2)").arg(mk).arg(mv, 0, 16), mk);
    }
    const int selIdx = m_opmaskCombo->findData(m_activeOpmaskReg);
    m_opmaskCombo->setCurrentIndex(selIdx >= 0 ? selIdx : 0);
    m_opmaskCombo->setVisible(!maskRegs.isEmpty());
    m_opmaskCombo->blockSignals(false);
  }

  std::optional<uint64_t> activeMaskVal = std::nullopt;
  if (!m_activeOpmaskReg.isEmpty() && m_opmaskValues.contains(m_activeOpmaskReg)) {
    activeMaskVal = m_opmaskValues.value(m_activeOpmaskReg);
  }

  const auto pal = core::ThemeManager::activePalette();
  const QColor canvasBg(pal.canvasHex);
  auto legible = [&](const QString& hex, const QColor& bg) -> QColor {
    const QColor c(hex);
    if (c.isValid() && core::ThemeManager::ThemePalette::wcagContrastRatio(c, bg) >= 4.5) {
      return c;
    }
    return QColor(pal.contrastTextFor(bg.name()));
  };
  const QColor diffBg(pal.errorBgHex);
  const QColor diffFg = legible(pal.errorHex, diffBg);
  const QColor mutedFg = legible(pal.mutedTextHex, canvasBg);
  const QColor activeBitFg = legible(pal.successHex, canvasBg);

  m_widestTreeCol0Text = QStringLiteral("[15] (f32)");
  m_widestTreeCol1Text = QStringLiteral("0x0000000000000000");
  auto noteWidest = [&](const QString& col0, const QString& col1) {
    if (col0.size() > m_widestTreeCol0Text.size()) m_widestTreeCol0Text = col0;
    if (col1.size() > m_widestTreeCol1Text.size()) m_widestTreeCol1Text = col1;
  };

  m_tree->setUpdatesEnabled(false);
  m_tree->clear();

  QHash<int, QTreeWidgetItem*> groupItems;
  auto groupItemFor = [&](RegisterGroup grp) -> QTreeWidgetItem* {
    const int k = static_cast<int>(grp);
    if (auto* existing = groupItems.value(k, nullptr)) return existing;
    auto* gi = new QTreeWidgetItem(m_tree);
    QString title = RegisterCatalog::groupTitle(grp);
    if (grp == RegisterGroup::GeneralPurpose && activeArch != CpuArch::Unknown) {
      title = QStringLiteral("%1 (%2)").arg(title, RegisterCatalog::architectureLabel(activeArch));
    }
    gi->setText(0, title);
    gi->setData(0, kRoleGroupKind, k);
    QFont gf = gi->font(0);
    gf.setBold(true);
    gi->setFont(0, gf);
    gi->setExpanded(grp == RegisterGroup::GeneralPurpose || grp == RegisterGroup::PointerAndFrame ||
                    grp == RegisterGroup::SimdVector || grp == RegisterGroup::StatusAndControl ||
                    grp == RegisterGroup::MaskRegisters);
    groupItems.insert(k, gi);
    return gi;
  };

  for (const auto& pair : orderedRegs) {
    const QString key = pair.first.trimmed().toLower();
    const QString val = pair.second.trimmed();
    const RegisterGroup grp = RegisterCatalog::classifyRegisterGroup(key, activeArch);
    QTreeWidgetItem* parentGrp = groupItemFor(grp);

    auto* item = new QTreeWidgetItem(parentGrp);
    item->setText(0, key);
    item->setText(1, val);
    noteWidest(key, val);
    item->setData(0, kRoleRegName, key);

    uint64_t scalarAddr = 0ULL;
    const bool hasScalar = RegisterCatalog::parseScalarValue(val, &scalarAddr);
    const bool isPtrAddr = hasScalar && scalarAddr >= 0x1000ULL;
    item->setData(0, kRoleHasAddr, isPtrAddr);
    item->setData(0, kRoleEffectiveAddr, QVariant::fromValue<qulonglong>(scalarAddr));

    if (m_modifiedRegisters.contains(key)) {
      QFont boldF = m_tree->font();
      boldF.setBold(true);
      item->setFont(0, boldF);
      item->setFont(1, boldF);
      item->setText(1, val + QStringLiteral("  [Delta]"));
      noteWidest(key, item->text(1));
      item->setForeground(0, QBrush(diffFg));
      item->setForeground(1, QBrush(diffFg));
      item->setBackground(0, QBrush(diffBg));
      item->setBackground(1, QBrush(diffBg));
    }

    // Expandable SIMD vector lanes with per-lane step diffing & AVX-512 mask highlighting.
    if (RegisterCatalog::isVectorRegister(key, activeArch)) {
      const QByteArray bytes =
          RegisterCatalog::parseRegisterBytes(val, RegisterCatalog::expectedVectorByteWidth(key));
      const QString vecKey = QStringLiteral("%1:%2").arg(m_focusedRank).arg(key);
      QVector<QString> prevLanes;
      if (const auto prevIt = m_previousVectorBytes.constFind(vecKey);
          prevIt != m_previousVectorBytes.constEnd()) {
        const auto decodedPrev = RegisterCatalog::decodeSimdLanes(prevIt.value(), m_laneFormat, {}, std::nullopt);
        prevLanes.reserve(decodedPrev.size());
        for (const auto& pl : decodedPrev) prevLanes.append(pl.formatted);
      }
      const bool applyMask = activeMaskVal.has_value() && key.startsWith(QLatin1String("zmm"));
      const auto lanes = RegisterCatalog::decodeSimdLanes(
          bytes, m_laneFormat, prevLanes, applyMask ? activeMaskVal : std::nullopt);

      for (const auto& lv : lanes) {
        auto* li = new QTreeWidgetItem(item);
        const QString laneLabel =
            QStringLiteral("[%1] (%2)").arg(lv.laneIndex).arg(RegisterCatalog::laneFormatLabel(m_laneFormat));
        li->setText(0, laneLabel);
        const bool isExplicitFault =
            !m_faultingSimdReg.isEmpty() &&
            key.compare(m_faultingSimdReg, Qt::CaseInsensitive) == 0 &&
            lv.laneIndex == m_faultingSimdLane;
        const QString laneTypeStr =
            (m_laneFormat == SimdLaneFormat::Float64) ? QStringLiteral("double")
            : (m_laneFormat == SimdLaneFormat::Float32) ? QStringLiteral("float")
                                                        : QString();
        const auto laneDiag =
            laneTypeStr.isEmpty()
                ? std::nullopt
                : core::analyzers::FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
                      QStringLiteral("%1[%2]").arg(key).arg(lv.laneIndex), laneTypeStr, lv.formatted);

        QString laneText = applyMask ? QStringLiteral("%1  [%2]")
                                           .arg(lv.formatted, lv.maskedActive ? QStringLiteral("ACTIVE")
                                                                              : QStringLiteral("MASKED"))
                                     : lv.formatted;
        if (isExplicitFault) {
          laneText += QStringLiteral("  [FAULT LANE%1]")
                          .arg(m_faultingSimdReason.isEmpty()
                                   ? QString()
                                   : QStringLiteral(": ") + m_faultingSimdReason);
        } else if (laneDiag.has_value()) {
          laneText += QStringLiteral("  ") + laneDiag->badge;
        }
        li->setText(1, laneText);
        noteWidest(laneLabel, laneText);
        if (laneDiag.has_value()) {
          li->setToolTip(1, laneDiag->message);
        }
        li->setData(0, kRoleRegName, key);
        const bool laneHasPtr = (lv.byteWidth == 8 && lv.rawBits >= 0x1000ULL);
        li->setData(0, kRoleHasAddr, laneHasPtr);
        li->setData(0, kRoleEffectiveAddr, QVariant::fromValue<qulonglong>(lv.rawBits));
        if (isExplicitFault ||
            (laneDiag.has_value() && laneDiag->severity == core::analyzers::FpDiagSeverity::Critical)) {
          QFont boldLane = m_tree->font();
          boldLane.setBold(true);
          li->setFont(0, boldLane);
          li->setFont(1, boldLane);
          li->setForeground(0, QBrush(diffFg));
          li->setForeground(1, QBrush(diffFg));
          li->setBackground(0, QBrush(diffBg));
          li->setBackground(1, QBrush(diffBg));
        } else if (laneDiag.has_value()) {
          const QColor warnFg(core::ThemeManager::activePalette().warningHex);
          li->setForeground(0, QBrush(warnFg));
          li->setForeground(1, QBrush(warnFg));
        } else if (lv.changed) {
          li->setForeground(0, QBrush(diffFg));
          li->setForeground(1, QBrush(diffFg));
          li->setBackground(0, QBrush(diffBg));
          li->setBackground(1, QBrush(diffBg));
        } else if (applyMask && !lv.maskedActive) {
          li->setForeground(0, QBrush(mutedFg));
          li->setForeground(1, QBrush(mutedFg));
        } else if (applyMask && lv.maskedActive) {
          li->setForeground(0, QBrush(activeBitFg));
        }
      }
    } else if (RegisterCatalog::isMaskRegister(key)) {
      const uint64_t maskBits = m_opmaskValues.value(key, scalarAddr);
      for (int bit = 0; bit < 16; ++bit) {
        const bool on = RegisterCatalog::isMaskBitActive(maskBits, bit);
        auto* bi = new QTreeWidgetItem(item);
        bi->setText(0, QStringLiteral("bit %1").arg(bit));
        bi->setText(1, on ? QStringLiteral("1 (ACTIVE — click to toggle)")
                          : QStringLiteral("0 (MASKED — click to toggle)"));
        bi->setData(0, kRoleMaskReg, key);
        bi->setData(0, kRoleMaskBit, bit);
        bi->setForeground(1, QBrush(on ? activeBitFg : mutedFg));
      }
    } else if (RegisterCatalog::isStatusBitfieldRegister(key) && hasScalar) {
      const auto bits = RegisterCatalog::decodeStatusRegister(key, scalarAddr, activeArch);
      for (const auto& bf : bits) {
        auto* bi = new QTreeWidgetItem(item);
        bi->setText(0, QStringLiteral("%1 %2").arg(bf.name, bf.bitRange));
        bi->setText(1, QStringLiteral("%1 — %2").arg(bf.valueText, bf.description));
        bi->setForeground(0, QBrush(bf.active ? activeBitFg : mutedFg));
        bi->setForeground(1, QBrush(bf.active ? activeBitFg : mutedFg));
      }
      if (key == QLatin1String("mxcsr") || key == QLatin1String("fpcr")) {
        const CpuArch statusArch =
            (key == QLatin1String("fpcr")) ? CpuArch::AArch64 : CpuArch::X86_64;
        recordFtzDazSample(m_focusedRank, QStringLiteral("Rank %1").arg(m_focusedRank),
                           scalarAddr, statusArch);
      }
    }
  }

  m_tree->setUpdatesEnabled(true);
  filterRegisterTree(m_searchEdit ? m_searchEdit->text() : QString());
  updateResponsiveColumnWidths();
}

void RegisterView::filterRegisterTree(const QString& filterText) {
  if (!m_tree) return;
  const QString q = filterText.trimmed();
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem* grp = m_tree->topLevelItem(i);
    if (!grp) continue;
    int visibleChildren = 0;
    for (int c = 0; c < grp->childCount(); ++c) {
      QTreeWidgetItem* regItem = grp->child(c);
      if (!regItem) continue;
      bool match = q.isEmpty() || regItem->text(0).contains(q, Qt::CaseInsensitive) ||
                   regItem->text(1).contains(q, Qt::CaseInsensitive);
      if (!match) {
        for (int k = 0; k < regItem->childCount(); ++k) {
          QTreeWidgetItem* sub = regItem->child(k);
          if (sub && (sub->text(0).contains(q, Qt::CaseInsensitive) ||
                      sub->text(1).contains(q, Qt::CaseInsensitive))) {
            match = true;
            break;
          }
        }
      }
      regItem->setHidden(!match);
      if (match) ++visibleChildren;
    }
    grp->setHidden(!q.isEmpty() && visibleChildren == 0);
  }
}

QMenu* RegisterView::createRegisterContextMenu(const QString& regName,
                                               uint64_t effectiveAddr,
                                               bool hasAddr,
                                               QWidget* menuParent) {
  auto* menu = new QMenu(menuParent ? menuParent : this);
  const QString key = regName.trimmed().toLower();
  const QString rawVal = m_currentRegisters.value(key);

  if (hasAddr && effectiveAddr != 0ULL) {
    auto* memMenu = menu->addMenu(tr("Open in Memory View (x/FMT)"));
    struct FmtEntry {
      const char* fmt;
      const char* label;
    };
    static constexpr FmtEntry kFmts[] = {
        {"x/16gx", "x/16gx — Hex 64-bit"},
        {"x/16wx", "x/16wx — Hex 32-bit"},
        {"x/16fx", "x/16fx — Float32"},
        {"x/8gf", "x/8gf — Float64"},
        {"x/32bx", "x/32bx — Raw Bytes"},
        {"x/16i", "x/16i — Instructions (Disassembly)"},
    };
    for (const auto& fe : kFmts) {
      const QString fmtStr = QString::fromLatin1(fe.fmt);
      memMenu->addAction(QString::fromLatin1(fe.label), this, [this, effectiveAddr, fmtStr]() {
        emit openTypedMemoryAtAddressRequested(effectiveAddr, fmtStr);
        if (fmtStr == QLatin1String("x/16i")) {
          emit addressActivated(effectiveAddr);
        } else {
          emit openMemoryAtAddressRequested(effectiveAddr);
        }
      });
    }

    auto* wpMenu = menu->addMenu(tr("Set Hardware Watchpoint at Address"));
    wpMenu->addAction(tr("Write Watchpoint (-break-watch)"), this, [this, effectiveAddr]() {
      emit setAddressWatchpointRequested(m_focusedRank, effectiveAddr, QStringLiteral("write"));
    });
    wpMenu->addAction(tr("Read Watchpoint (-break-watch -r)"), this, [this, effectiveAddr]() {
      emit setAddressWatchpointRequested(m_focusedRank, effectiveAddr, QStringLiteral("read"));
    });
    wpMenu->addAction(tr("Read/Write Watchpoint (-break-watch -a)"), this, [this, effectiveAddr]() {
      emit setAddressWatchpointRequested(m_focusedRank, effectiveAddr, QStringLiteral("readwrite"));
    });
    menu->addSeparator();
  }

  if (!key.isEmpty()) {
    menu->addAction(tr("Inspect Full Value..."), this, [this, key, rawVal]() {
      inspectFullValue(QStringLiteral("$%1 (Rank %2)").arg(key).arg(m_focusedRank), rawVal);
    });
    menu->addAction(tr("Cast Address as Type..."), this, [this, key]() {
      promptCastRegisterAsType(key);
    });
    menu->addAction(tr("Open Register in Programmer's Calculator"), this, [this, rawVal]() {
      emit sendToCalculatorRequested(rawVal);
      if (QWidget* win = window()) {
        QMetaObject::invokeMethod(win, "openProgrammerCalculatorWithText", Q_ARG(QString, rawVal));
      }
    });
  }
  return menu;
}

uint32_t RegisterView::fpTrapMask() const noexcept {
  uint32_t mask = core::analyzers::kFpTrapNone;
  if (m_trapInvalidCheck && m_trapInvalidCheck->isChecked()) {
    mask |= core::analyzers::kFpTrapInvalid;
  }
  if (m_trapDivZeroCheck && m_trapDivZeroCheck->isChecked()) {
    mask |= core::analyzers::kFpTrapDivByZero;
  }
  if (m_trapOverflowCheck && m_trapOverflowCheck->isChecked()) {
    mask |= core::analyzers::kFpTrapOverflow;
  }
  if (m_trapUnderflowCheck && m_trapUnderflowCheck->isChecked()) {
    mask |= core::analyzers::kFpTrapUnderflow;
  }
  return mask;
}

void RegisterView::setFpTrapMask(uint32_t trapMask, bool emitSignal) {
  auto setSilent = [](QCheckBox* cb, bool checked) {
    if (!cb) return;
    const bool prev = cb->blockSignals(true);
    cb->setChecked(checked);
    cb->blockSignals(prev);
  };
  setSilent(m_trapInvalidCheck, (trapMask & core::analyzers::kFpTrapInvalid) != 0U);
  setSilent(m_trapDivZeroCheck, (trapMask & core::analyzers::kFpTrapDivByZero) != 0U);
  setSilent(m_trapOverflowCheck, (trapMask & core::analyzers::kFpTrapOverflow) != 0U);
  setSilent(m_trapUnderflowCheck, (trapMask & core::analyzers::kFpTrapUnderflow) != 0U);
  if (emitSignal) {
    emit fpTrapMaskChanged(m_focusedRank, fpTrapMask());
  }
}

void RegisterView::recordFtzDazSample(int rankId,
                                      const QString& contextLabel,
                                      uint64_t statusRegValue,
                                      CpuArch arch) {
  const QString key =
      contextLabel.isEmpty() ? QStringLiteral("Rank %1").arg(rankId) : contextLabel;
  core::analyzers::FtzDazContextSample sample;
  sample.rankId = rankId;
  sample.contextLabel = key;
  sample.status =
      core::analyzers::FloatingPointDiagnostics::decodeFtzDazStatus(statusRegValue, arch);
  m_ftzDazSamples.insert(key, sample);
  refreshFtzDazAuditBanner();
}

void RegisterView::clearFtzDazSamples() {
  m_ftzDazSamples.clear();
  m_lastFtzDazReport = {};
  m_faultingSimdReg.clear();
  m_faultingSimdLane = -1;
  m_faultingSimdReason.clear();
  if (m_ftzDazBanner) {
    m_ftzDazBanner->clear();
    m_ftzDazBanner->setVisible(false);
  }
}

void RegisterView::refreshFtzDazAuditBanner() {
  if (!m_ftzDazBanner) return;
  QVector<core::analyzers::FtzDazContextSample> samples;
  samples.reserve(m_ftzDazSamples.size());
  for (const auto& s : std::as_const(m_ftzDazSamples)) {
    samples.append(s);
  }
  m_lastFtzDazReport =
      core::analyzers::FloatingPointDiagnostics::auditFtzDazAcrossContexts(samples);
  if (m_lastFtzDazReport.sampleCount == 0) {
    m_ftzDazBanner->setVisible(false);
    return;
  }

  const auto pal = core::ThemeManager::activePalette();
  QString bgHex = pal.surfaceHex;
  QString fgHex = pal.mutedTextHex;
  QString borderHex = pal.borderHex;
  if (m_lastFtzDazReport.inconsistentAcrossContexts) {
    bgHex = pal.errorBgHex;
    fgHex = pal.errorHex;
    borderHex = pal.errorHex;
  } else if (m_lastFtzDazReport.silentFlushActive) {
    bgHex = pal.warningBgHex;
    fgHex = pal.warningHex;
    borderHex = pal.warningHex;
  }
  m_ftzDazBanner->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border: 1px solid %3; "
                     "border-radius: 3px; padding: 1px 5px; font-weight: 600; }")
          .arg(bgHex, fgHex, borderHex));
  m_ftzDazBanner->setText(m_lastFtzDazReport.summary);
  m_ftzDazBanner->setToolTip(m_lastFtzDazReport.warnings.join(QLatin1Char('\n')));
  m_ftzDazBanner->setVisible(true);
  updateResponsiveLayout();
}

void RegisterView::highlightFaultingSimdLane(const QString& regName,
                                             int laneIndex,
                                             const QString& reason) {
  m_faultingSimdReg = regName.trimmed().toLower();
  m_faultingSimdLane = laneIndex;
  m_faultingSimdReason = reason;
  if (!m_lastOrderedRegs.isEmpty()) {
    rebuildRegisterTree(m_lastOrderedRegs);
  }
}

}  // namespace gridlock::ui
