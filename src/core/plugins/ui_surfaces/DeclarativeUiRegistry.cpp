/**
 * @file DeclarativeUiRegistry.cpp
 * @brief Implementation of `gridlock_ui_api_t` declarative panels, popups, status segments, and prompts.
 */

#include "DeclarativeUiRegistry.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

namespace gridlock::core::plugins {

namespace {

struct RgbStop {
  float t;
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

template <size_t N>
std::array<uint32_t, 256> buildColormapLut(const std::array<RgbStop, N>& stops) {
  std::array<uint32_t, 256> lut{};
  for (size_t i = 0; i < 256u; ++i) {
    const float t = static_cast<float>(i) / 255.0f;
    size_t s = 0u;
    while (s + 2u < N && t > stops[s + 1u].t) ++s;
    const RgbStop& a = stops[s];
    const RgbStop& b = stops[s + 1u];
    const float u = std::clamp((t - a.t) / std::max(1e-6f, b.t - a.t), 0.0f, 1.0f);
    const auto r = static_cast<uint8_t>(std::lround(a.r + (b.r - a.r) * u));
    const auto g = static_cast<uint8_t>(std::lround(a.g + (b.g - a.g) * u));
    const auto bl = static_cast<uint8_t>(std::lround(a.b + (b.b - a.b) * u));
    lut[i] = static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) |
             (static_cast<uint32_t>(bl) << 16) | (0xFFu << 24);
  }
  return lut;
}

const std::array<uint32_t, 256>& colormapLutFor(gridlock_colormap_t cmap) {
  static const auto kViridis = buildColormapLut<6>({{
      {0.00f, 68, 1, 84}, {0.20f, 59, 82, 139}, {0.40f, 33, 145, 140},
      {0.60f, 94, 201, 98}, {0.80f, 189, 223, 38}, {1.00f, 253, 231, 37},
  }});
  static const auto kPlasma = buildColormapLut<6>({{
      {0.00f, 13, 8, 135}, {0.20f, 106, 0, 168}, {0.40f, 177, 42, 144},
      {0.60f, 225, 100, 98}, {0.80f, 252, 166, 54}, {1.00f, 240, 249, 33},
  }});
  static const auto kCoolwarm = buildColormapLut<5>({{
      {0.00f, 59, 76, 192}, {0.25f, 124, 159, 249}, {0.50f, 221, 221, 221},
      {0.75f, 244, 154, 123}, {1.00f, 180, 4, 38},
  }});
  static const auto kGrayscale = buildColormapLut<2>({{
      {0.00f, 16, 18, 22}, {1.00f, 242, 244, 248},
  }});
  switch (cmap) {
    case GRIDLOCK_CMAP_PLASMA: return kPlasma;
    case GRIDLOCK_CMAP_COOLWARM: return kCoolwarm;
    case GRIDLOCK_CMAP_GRAYSCALE: return kGrayscale;
    case GRIDLOCK_CMAP_VIRIDIS:
    default: return kViridis;
  }
}

DeclarativeUiRegistry* uiRegFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->uiRegistry();
}

}  // namespace

DeclarativeUiRegistry::DeclarativeUiRegistry(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_ui_api_t));
  m_vtable.create_panel = &DeclarativeUiRegistry::cbCreatePanel;
  m_vtable.close_panel = &DeclarativeUiRegistry::cbClosePanel;
  m_vtable.update_panel_rows = &DeclarativeUiRegistry::cbUpdatePanelRows;
  m_vtable.open_popup = &DeclarativeUiRegistry::cbOpenPopup;
  m_vtable.close_popup = &DeclarativeUiRegistry::cbClosePopup;
  m_vtable.set_status_segment = &DeclarativeUiRegistry::cbSetStatusSegment;
  m_vtable.remove_status_segment = &DeclarativeUiRegistry::cbRemoveStatusSegment;
  m_vtable.prompt_input = &DeclarativeUiRegistry::cbPromptInput;
  m_vtable.show_toast = &DeclarativeUiRegistry::cbShowToast;
  m_vtable.navigate_to_location = &DeclarativeUiRegistry::cbNavigateToLocation;
  m_vtable.get_theme_info = &DeclarativeUiRegistry::cbGetThemeInfo;
  m_vtable.emit_structured_event = &DeclarativeUiRegistry::cbEmitStructuredEvent;
  m_vtable.canvas_submit_commands = &DeclarativeUiRegistry::cbCanvasSubmitCommands;
  m_vtable.canvas_blit_scalar_grid = &DeclarativeUiRegistry::cbCanvasBlitScalarGrid;
  m_vtable.canvas_blit_rgba = &DeclarativeUiRegistry::cbCanvasBlitRgba;
  m_vtable.canvas_set_click_handler = &DeclarativeUiRegistry::cbCanvasSetClickHandler;
  m_vtable.canvas_set_key_handler = &DeclarativeUiRegistry::cbCanvasSetKeyHandler;
}

void DeclarativeUiRegistry::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  QVector<std::pair<uint64_t, QString>> removedPanels;
  QVector<uint64_t> removedPopups;
  QStringList removedSegments;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_panels.begin(); it != m_panels.end();) {
      if ((numericPluginId != 0u && it->second.info.ownerPluginId == numericPluginId) ||
          (!pluginId.isEmpty() && it->second.info.pluginIdStr == pluginId)) {
        removedPanels.append({it->first, it->second.info.panelKey});
        m_panelKeyToId.remove(it->second.info.panelKey);
        it = m_panels.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = m_popups.begin(); it != m_popups.end();) {
      if ((numericPluginId != 0u && it->second.ownerPluginId == numericPluginId) ||
          (!pluginId.isEmpty() && it->second.pluginIdStr == pluginId)) {
        removedPopups.append(it->first);
        it = m_popups.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = m_statusSegments.begin(); it != m_statusSegments.end();) {
      if ((numericPluginId != 0u && it.value().ownerPluginId == numericPluginId) ||
          (!pluginId.isEmpty() && it.value().pluginIdStr == pluginId)) {
        removedSegments.append(it.key());
        it = m_statusSegments.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = m_pendingPrompts.begin(); it != m_pendingPrompts.end();) {
      if (numericPluginId != 0u && it->second.ownerPluginId == numericPluginId) {
        it = m_pendingPrompts.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (const auto& [pid, pkey] : removedPanels) {
    emit panelClosed(pid, pkey);
    emit panelDestroyed(pid);
  }
  for (const uint64_t popId : removedPopups) emit popupClosed(popId);
  for (const QString& segId : removedSegments) emit statusSegmentRemoved(segId);
}

void DeclarativeUiRegistry::clearAll() {
  QVector<std::pair<uint64_t, QString>> removedPanels;
  QVector<uint64_t> removedPopups;
  QStringList removedSegments;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [id, p] : m_panels) removedPanels.append({id, p.info.panelKey});
    for (const auto& [id, pop] : m_popups) { (void)pop; removedPopups.append(id); }
    removedSegments = m_statusSegments.keys();
    m_panels.clear();
    m_panelKeyToId.clear();
    m_popups.clear();
    m_statusSegments.clear();
    m_pendingPrompts.clear();
  }
  for (const auto& [pid, pkey] : removedPanels) {
    emit panelClosed(pid, pkey);
    emit panelDestroyed(pid);
  }
  for (const uint64_t popId : removedPopups) emit popupClosed(popId);
  for (const QString& segId : removedSegments) emit statusSegmentRemoved(segId);
}

PluginPanelModel* DeclarativeUiRegistry::panelModel(uint64_t panelId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_panels.find(panelId);
  return (it != m_panels.end()) ? it->second.model.get() : nullptr;
}

std::optional<DeclarativePanelInfo> DeclarativeUiRegistry::panelInfo(uint64_t panelId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_panels.find(panelId);
  if (it == m_panels.end()) return std::nullopt;
  return it->second.info;
}

QVector<uint64_t> DeclarativeUiRegistry::panelIds() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<uint64_t> out;
  for (const auto& [id, _] : m_panels) out.append(id);
  std::sort(out.begin(), out.end());
  return out;
}

std::optional<DeclarativePopupSpec> DeclarativeUiRegistry::popupSpec(uint64_t popupId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_popups.find(popupId);
  if (it == m_popups.end()) return std::nullopt;
  return it->second;
}

QVector<uint64_t> DeclarativeUiRegistry::popupIds() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<uint64_t> out;
  for (const auto& [id, _] : m_popups) out.append(id);
  std::sort(out.begin(), out.end());
  return out;
}

std::optional<DeclarativeStatusSegment> DeclarativeUiRegistry::statusSegment(const QString& segmentId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_statusSegments.constFind(segmentId);
  if (it == m_statusSegments.constEnd()) return std::nullopt;
  return it.value();
}

QStringList DeclarativeUiRegistry::statusSegmentIds() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_statusSegments.keys();
}

GridLockStatus DeclarativeUiRegistry::invokeStatusSegmentClick(const QString& segmentId) {
  DeclarativeStatusSegment seg;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_statusSegments.constFind(segmentId);
    if (it == m_statusSegments.constEnd()) return GRIDLOCK_ERR_NOT_FOUND;
    seg = it.value();
  }
  if (!seg.onClick) return GRIDLOCK_OK;
  const QByteArray idUtf8 = segmentId.toUtf8();
  try {
    return seg.onClick(seg.pluginCtx, seg.hostApi, idUtf8.constData());
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

void DeclarativeUiRegistry::completePrompt(uint64_t promptId, bool accepted, const QString& value) {
  PendingPrompt pending;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_pendingPrompts.find(promptId);
    if (it == m_pendingPrompts.end()) return;
    pending = it->second;
    m_pendingPrompts.erase(it);
  }
  if (pending.callback != nullptr) {
    const QByteArray utf8 = value.toUtf8();
    try {
      pending.callback(pending.userData, accepted, accepted ? utf8.constData() : "");
    } catch (...) {
    }
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCreatePanel(
    void* hostCtx, const gridlock_panel_desc_t* desc, gridlock_panel_id_t* outPanelId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr || outPanelId == nullptr ||
        desc->struct_size < sizeof(gridlock_panel_desc_t) ||
        desc->panel_key_utf8 == nullptr || desc->title_utf8 == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString key = QString::fromUtf8(desc->panel_key_utf8).trimmed();
    const QString title = QString::fromUtf8(desc->title_utf8).trimmed();
    if (key.isEmpty() || title.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    QStringList headers;
    if (desc->column_headers_utf8 != nullptr && desc->column_count > 0u) {
      headers.reserve(static_cast<qsizetype>(std::min<size_t>(desc->column_count, 64u)));
      for (size_t i = 0; i < std::min<size_t>(desc->column_count, 64u); ++i) {
        headers.append(desc->column_headers_utf8[i] ? QString::fromUtf8(desc->column_headers_utf8[i]) : QString());
      }
    }

    uint64_t panelId = GRIDLOCK_INVALID_PANEL_ID;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (self->m_panelKeyToId.contains(key)) {
        panelId = self->m_panelKeyToId.value(key);
        auto& existing = self->m_panels[panelId];
        existing.info.title = title;
        existing.info.kind = desc->kind;
        existing.info.dockArea = desc->dock_area;
        existing.info.customBufferId = desc->custom_buffer_id;
      } else {
        panelId = self->m_nextPanelId++;
        ManagedPanel mp;
        mp.info.panelId = panelId;
        mp.info.ownerPluginId = ctx->numericPluginId;
        mp.info.pluginIdStr = ctx->pluginId;
        mp.info.panelKey = key;
        mp.info.title = title;
        mp.info.kind = desc->kind;
        mp.info.dockArea = desc->dock_area;
        mp.info.customBufferId = desc->custom_buffer_id;
        mp.model = std::make_unique<PluginPanelModel>(desc->kind, headers);
        self->m_panels.emplace(panelId, std::move(mp));
        self->m_panelKeyToId.insert(key, panelId);
      }
    }
    *outPanelId = panelId;
    emit self->panelCreated(panelId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbClosePanel(void* hostCtx, gridlock_panel_id_t panelId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_INVALID_ARG;
    QString key;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      auto it = self->m_panels.find(panelId);
      if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
      key = it->second.info.panelKey;
      self->m_panelKeyToId.remove(key);
      self->m_panels.erase(it);
    }
    emit self->panelClosed(panelId, key);
    emit self->panelDestroyed(panelId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

void DeclarativeUiRegistry::destroyPanel(uint64_t panelId) {
  if (panelId == GRIDLOCK_INVALID_PANEL_ID) return;
  QString key;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_panels.find(panelId);
    if (it == m_panels.end()) return;
    key = it->second.info.panelKey;
    m_panelKeyToId.remove(key);
    m_panels.erase(it);
  }
  emit panelClosed(panelId, key);
  emit panelDestroyed(panelId);
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbUpdatePanelRows(
    void* hostCtx, gridlock_panel_id_t panelId, const gridlock_panel_row_t* rows, size_t rowCount) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || (rowCount > 0u && rows == nullptr)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QVector<PluginPanelRowData> parsed;
    parsed.reserve(static_cast<qsizetype>(std::min<size_t>(rowCount, 10000u)));
    for (size_t i = 0; i < std::min<size_t>(rowCount, 10000u); ++i) {
      if (rows[i].struct_size < sizeof(gridlock_panel_row_t)) return GRIDLOCK_ERR_INVALID_ARG;
      PluginPanelRowData rd;
      rd.rowId = rows[i].row_id_utf8 ? QString::fromUtf8(rows[i].row_id_utf8) : QString::number(i);
      rd.parentRowId = rows[i].parent_row_id_utf8 ? QString::fromUtf8(rows[i].parent_row_id_utf8) : QString();
      rd.colorToken = rows[i].color_token_utf8 ? QString::fromUtf8(rows[i].color_token_utf8) : QString();
      rd.tooltip = rows[i].tooltip_utf8 ? QString::fromUtf8(rows[i].tooltip_utf8) : QString();
      if (rows[i].cells_utf8 != nullptr) {
        const size_t nCells = std::min<size_t>(rows[i].cell_count, 64u);
        rd.cells.reserve(static_cast<qsizetype>(nCells));
        for (size_t c = 0; c < nCells; ++c) {
          rd.cells.append(rows[i].cells_utf8[c] ? QString::fromUtf8(rows[i].cells_utf8[c]) : QString());
        }
      }
      parsed.append(std::move(rd));
    }

    auto applyRows = [self, panelId, parsed = std::move(parsed)]() {
      PluginPanelModel* model = self->panelModel(panelId);
      if (!model) return;
      model->replaceRows(parsed);
      emit self->panelUpdated(panelId);
    };

    if (self->panelModel(panelId) == nullptr) return GRIDLOCK_ERR_NOT_FOUND;
    if (QCoreApplication::instance() != nullptr && QThread::currentThread() != self->thread()) {
      QMetaObject::invokeMethod(self, std::move(applyRows), Qt::QueuedConnection);
    } else {
      applyRows();
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbOpenPopup(
    void* hostCtx, const gridlock_popup_desc_t* desc, gridlock_popup_id_t* outPopupId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr || outPopupId == nullptr ||
        desc->struct_size < sizeof(gridlock_popup_desc_t) ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    DeclarativePopupSpec spec;
    spec.ownerPluginId = ctx->numericPluginId;
    spec.pluginIdStr = ctx->pluginId;
    spec.title = desc->title_utf8 ? QString::fromUtf8(desc->title_utf8).trimmed() : QString();
    spec.body = desc->body_utf8 ? QString::fromUtf8(desc->body_utf8) : QString();
    spec.anchorBufferId = desc->anchor_buffer_id;
    spec.anchorLine = std::max<uint32_t>(1u, desc->anchor_line);
    spec.anchorCol = desc->anchor_col;
    spec.widthPx = std::clamp<uint32_t>(desc->width_px == 0u ? 280u : desc->width_px, 120u, 800u);
    spec.heightPx = std::clamp<uint32_t>(desc->height_px == 0u ? 96u : desc->height_px, 48u, 600u);
    spec.border = desc->border;
    spec.focusable = desc->focusable;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      spec.popupId = self->m_nextPopupId++;
      self->m_popups.emplace(spec.popupId, spec);
    }
    *outPopupId = spec.popupId;
    emit self->popupOpened(spec.popupId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbClosePopup(void* hostCtx, gridlock_popup_id_t popupId) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || popupId == GRIDLOCK_INVALID_POPUP_ID) return GRIDLOCK_ERR_INVALID_ARG;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (self->m_popups.erase(popupId) == 0u) return GRIDLOCK_ERR_NOT_FOUND;
    }
    emit self->popupClosed(popupId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbSetStatusSegment(
    void* hostCtx, const gridlock_status_segment_desc_t* desc) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr || desc->struct_size < sizeof(gridlock_status_segment_desc_t) ||
        desc->segment_id_utf8 == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString segId = QString::fromUtf8(desc->segment_id_utf8).trimmed();
    if (segId.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    const QString text = desc->text_utf8 ? QString::fromUtf8(desc->text_utf8).trimmed() : QString();
    if (text.isEmpty()) return cbRemoveStatusSegment(hostCtx, desc->segment_id_utf8);

    DeclarativeStatusSegment seg;
    seg.ownerPluginId = ctx->numericPluginId;
    seg.pluginIdStr = ctx->pluginId;
    seg.segmentId = segId;
    seg.text = text;
    seg.tooltip = desc->tooltip_utf8 ? QString::fromUtf8(desc->tooltip_utf8).trimmed() : text;
    seg.colorToken = desc->color_token_utf8 ? QString::fromUtf8(desc->color_token_utf8).trimmed() : QString();
    seg.priority = desc->priority;
    seg.onClick = desc->on_click;
    seg.pluginCtx = desc->plugin_ctx;
    seg.hostApi = ctx->boundApi ? ctx->boundApi : ctx->bridge->hostApi();
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      self->m_statusSegments.insert(segId, std::move(seg));
    }
    emit self->statusSegmentUpdated(segId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbRemoveStatusSegment(
    void* hostCtx, const char* segmentIdUtf8) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || segmentIdUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    const QString segId = QString::fromUtf8(segmentIdUtf8).trimmed();
    if (segId.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    bool removed = false;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      removed = (self->m_statusSegments.remove(segId) > 0);
    }
    if (!removed) return GRIDLOCK_ERR_NOT_FOUND;
    emit self->statusSegmentRemoved(segId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbPromptInput(
    void* hostCtx, const gridlock_prompt_desc_t* desc,
    gridlock_prompt_reply_fn_t replyCb, void* userData) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || desc == nullptr || desc->struct_size < sizeof(gridlock_prompt_desc_t) ||
        replyCb == nullptr || ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    uint64_t promptId = 0u;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      promptId = self->m_nextPromptId++;
      self->m_pendingPrompts.emplace(promptId, PendingPrompt{ctx->numericPluginId, replyCb, userData});
    }
    const QString title = desc->title_utf8 ? QString::fromUtf8(desc->title_utf8) : QStringLiteral("Plugin Input");
    const QString label = desc->label_utf8 ? QString::fromUtf8(desc->label_utf8) : QStringLiteral("Value:");
    const QString defVal = desc->default_value_utf8 ? QString::fromUtf8(desc->default_value_utf8) : QString();
    const QString ph = desc->placeholder_utf8 ? QString::fromUtf8(desc->placeholder_utf8) : QString();
    emit self->promptRequested(promptId, title, label, defVal, ph);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbShowToast(
    void* hostCtx, GridLockDialogSeverity severity, const char* titleUtf8,
    const char* bodyUtf8, int32_t durationMs) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    if (uiRegFromHostCtx(hostCtx, &ctx) == nullptr || titleUtf8 == nullptr || bodyUtf8 == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    emit ctx->bridge->toastRequested(ctx->pluginId, static_cast<int>(severity),
                                     QString::fromUtf8(titleUtf8), QString::fromUtf8(bodyUtf8),
                                     std::clamp<int>(durationMs, 500, 30000));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbNavigateToLocation(
    void* hostCtx, const char* fileUtf8, int32_t line, int32_t column) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    if (uiRegFromHostCtx(hostCtx, &ctx) == nullptr || fileUtf8 == nullptr || line <= 0) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    emit ctx->bridge->navigateRequested(ctx->pluginId, QString::fromUtf8(fileUtf8), line, std::max(0, column));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbGetThemeInfo(
    void* hostCtx, GridLockThemeInfo* outTheme) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    if (uiRegFromHostCtx(hostCtx, &ctx) == nullptr || outTheme == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    bool handled = false;
    emit ctx->bridge->themeInfoRequested(outTheme, &handled);
    return handled ? GRIDLOCK_OK : GRIDLOCK_ERR_UNSUPPORTED;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbEmitStructuredEvent(
    void* hostCtx, const char* channelUtf8, const char* jsonPayloadUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    if (uiRegFromHostCtx(hostCtx, &ctx) == nullptr || channelUtf8 == nullptr || jsonPayloadUtf8 == nullptr) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    emit ctx->bridge->structuredEventEmitted(QString::fromUtf8(channelUtf8), QString::fromUtf8(jsonPayloadUtf8));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

QImage DeclarativeUiRegistry::scalarGridToImage(const float* data,
                                                uint32_t rows,
                                                uint32_t cols,
                                                float vmin,
                                                float vmax,
                                                gridlock_colormap_t cmap) {
  if (data == nullptr || rows == 0u || cols == 0u || rows > 4096u || cols > 4096u) return {};
  QImage img(static_cast<int>(cols), static_cast<int>(rows), QImage::Format_RGBA8888);
  if (img.isNull()) return {};
  const auto& lut = colormapLutFor(cmap);
  const float span = vmax - vmin;
  const bool degenerate = !(span > 1e-12f);
  for (uint32_t r = 0u; r < rows; ++r) {
    auto* scan = img.scanLine(static_cast<int>(r));
    const float* srcRow = data + static_cast<size_t>(r) * static_cast<size_t>(cols);
    for (uint32_t c = 0u; c < cols; ++c) {
      const float v = srcRow[c];
      uint32_t px = lut[0];
      if (!std::isnan(v)) {
        const float norm = degenerate ? 0.5f : std::clamp((v - vmin) / span, 0.0f, 1.0f);
        const size_t idx = static_cast<size_t>(std::clamp<int>(static_cast<int>(std::lround(norm * 255.0f)), 0, 255));
        px = lut[idx];
      }
      scan[c * 4u + 0u] = static_cast<uchar>(px & 0xFFu);
      scan[c * 4u + 1u] = static_cast<uchar>((px >> 8) & 0xFFu);
      scan[c * 4u + 2u] = static_cast<uchar>((px >> 16) & 0xFFu);
      scan[c * 4u + 3u] = static_cast<uchar>((px >> 24) & 0xFFu);
    }
  }
  return img;
}

std::optional<CanvasSurfaceSnapshot> DeclarativeUiRegistry::canvasSnapshot(uint64_t panelId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_panels.find(panelId);
  if (it == m_panels.end()) return std::nullopt;
  return it->second.canvas;
}

void DeclarativeUiRegistry::invokeCanvasClick(uint64_t panelId,
                                              float worldX,
                                              float worldY,
                                              int32_t gridRow,
                                              int32_t gridCol,
                                              int32_t button) {
  gridlock_canvas_click_cb cb = nullptr;
  void* userData = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_panels.find(panelId);
    if (it == m_panels.end() || it->second.canvasClickCb == nullptr) return;
    cb = it->second.canvasClickCb;
    userData = it->second.canvasClickUserData;
  }
  try { cb(userData, panelId, worldX, worldY, gridRow, gridCol, button); } catch (...) {}
}

bool DeclarativeUiRegistry::hasCanvasKeyHandler(uint64_t panelId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_panels.find(panelId);
  return it != m_panels.end() && it->second.canvasKeyCb != nullptr;
}

void DeclarativeUiRegistry::invokeCanvasKey(uint64_t panelId, const QString& keyName, int32_t qtKey, uint32_t mods) {
  gridlock_canvas_key_cb cb = nullptr; void* ud = nullptr;
  { std::lock_guard<std::mutex> lock(m_mutex); auto it = m_panels.find(panelId);
    if (it == m_panels.end() || !it->second.canvasKeyCb) return;
    cb = it->second.canvasKeyCb; ud = it->second.canvasKeyUserData; }
  const QByteArray k = keyName.toUtf8();
  try { cb(ud, panelId, k.constData(), qtKey, mods); } catch (...) {}
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasSubmitCommands(
    void* hostCtx, gridlock_panel_id_t panelId, const gridlock_draw_cmd_t* cmds, uint32_t count) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || (count > 0u && cmds == nullptr) || count > 65536u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QVector<RetainedDrawCmd> retained;
    retained.reserve(static_cast<qsizetype>(count));
    for (uint32_t i = 0u; i < count; ++i) {
      const gridlock_draw_cmd_t& src = cmds[i];
      if (src.struct_size < sizeof(gridlock_draw_cmd_t)) return GRIDLOCK_ERR_INVALID_ARG;
      RetainedDrawCmd dst;
      dst.op = src.op; dst.x = src.x; dst.y = src.y; dst.w = src.w; dst.h = src.h; dst.radius = src.radius;
      dst.strokeWidth = src.stroke_width > 0.0f ? src.stroke_width : 1.5f;
      dst.rgbaStroke = src.rgba_stroke; dst.rgbaFill = src.rgba_fill;
      dst.fontPt = src.font_pt > 0.0f ? src.font_pt : 9.0f;
      if (src.text_utf8 != nullptr) dst.text = QString::fromUtf8(src.text_utf8);
      if (src.points != nullptr && src.point_count > 0u) {
        const uint32_t nPts = std::min<uint32_t>(src.point_count, 65536u);
        dst.points.reserve(static_cast<qsizetype>(nPts));
        for (uint32_t j = 0u; j < nPts; ++j) dst.points.append(QPointF(src.points[j].x, src.points[j].y));
      }
      retained.append(std::move(dst));
    }
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      auto it = self->m_panels.find(panelId);
      if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
      if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
      it->second.canvas.drawCommands = std::move(retained);
      ++it->second.canvas.revision;
    }
    emit self->canvasUpdated(panelId);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasBlitScalarGrid(
    void* hostCtx, gridlock_panel_id_t panelId, const float* data,
    uint32_t rows, uint32_t cols, float vmin, float vmax, gridlock_colormap_t cmap) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || data == nullptr ||
        rows == 0u || cols == 0u || rows > 4096u || cols > 4096u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QImage img = DeclarativeUiRegistry::scalarGridToImage(data, rows, cols, vmin, vmax, cmap);
    if (img.isNull()) return GRIDLOCK_ERR_INVALID_ARG;
    const size_t total = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    QVector<float> copy(static_cast<qsizetype>(total));
    std::memcpy(copy.data(), data, total * sizeof(float));
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      auto it = self->m_panels.find(panelId);
      if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
      if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
      it->second.canvas.backingImage = std::move(img);
      it->second.canvas.scalarGrid = std::move(copy);
      it->second.canvas.gridRows = rows;
      it->second.canvas.gridCols = cols;
      it->second.canvas.vmin = vmin;
      it->second.canvas.vmax = vmax;
      it->second.canvas.colormap = cmap;
      ++it->second.canvas.revision;
    }
    emit self->canvasUpdated(panelId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasBlitRgba(
    void* hostCtx, gridlock_panel_id_t panelId, const uint8_t* rgbaBytes,
    uint32_t width, uint32_t height) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || rgbaBytes == nullptr ||
        width == 0u || height == 0u || width > 4096u || height > 4096u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QImage img(static_cast<int>(width), static_cast<int>(height), QImage::Format_RGBA8888);
    if (img.isNull()) return GRIDLOCK_ERR_INVALID_ARG;
    const size_t rowBytes = static_cast<size_t>(width) * 4u;
    for (uint32_t y = 0u; y < height; ++y) {
      std::memcpy(img.scanLine(static_cast<int>(y)), rgbaBytes + static_cast<size_t>(y) * rowBytes, rowBytes);
    }
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      auto it = self->m_panels.find(panelId);
      if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
      if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
      it->second.canvas.backingImage = std::move(img);
      it->second.canvas.scalarGrid.clear();
      it->second.canvas.gridRows = height;
      it->second.canvas.gridCols = width;
      ++it->second.canvas.revision;
    }
    emit self->canvasUpdated(panelId);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasSetClickHandler(
    void* hostCtx, gridlock_panel_id_t panelId, gridlock_canvas_click_cb cb, void* userData) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (!self || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(self->m_mutex);
    auto it = self->m_panels.find(panelId);
    if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
    if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
    it->second.canvasClickCb = cb; it->second.canvasClickUserData = cb ? userData : nullptr;
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasSetKeyHandler(
    void* hostCtx, gridlock_panel_id_t panelId, gridlock_canvas_key_cb cb, void* userData) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (!self || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(self->m_mutex);
    auto it = self->m_panels.find(panelId);
    if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
    if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
    it->second.canvasKeyCb = cb; it->second.canvasKeyUserData = cb ? userData : nullptr;
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

}  // namespace gridlock::core::plugins
