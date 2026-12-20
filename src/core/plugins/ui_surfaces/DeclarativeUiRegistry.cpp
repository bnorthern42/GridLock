/**
 * @file DeclarativeUiRegistry.cpp
 * @brief Implementation of `gridlock_ui_api_t` declarative panels, popups, status segments, and prompts.
 */

#include "DeclarativeUiRegistry.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

namespace gridlock::core::plugins {

namespace {

DeclarativeUiRegistry* uiRegFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->uiRegistry();
}

template <typename Fn>
bool invokeOnUiRegistryThread(DeclarativeUiRegistry* self, Fn&& fn) {
  if (self == nullptr) return false;
  if (QCoreApplication::instance() != nullptr && QThread::currentThread() != self->thread()) {
    return QMetaObject::invokeMethod(self, std::forward<Fn>(fn), Qt::BlockingQueuedConnection);
  }
  std::forward<Fn>(fn)();
  return true;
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
  m_vtable.get_active_pane_id = &DeclarativeUiRegistry::cbGetActivePaneId;
  m_vtable.split_pane = &DeclarativeUiRegistry::cbSplitPane;
  m_vtable.focus_pane = &DeclarativeUiRegistry::cbFocusPane;
  m_vtable.close_pane = &DeclarativeUiRegistry::cbClosePane;
  m_vtable.publish_profile_dataset = &DeclarativeUiRegistry::cbPublishProfileDataset;
  m_vtable.publish_profile_artifact = &DeclarativeUiRegistry::cbPublishProfileArtifact;
}

void DeclarativeUiRegistry::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  invokeOnUiRegistryThread(this, [this, numericPluginId, pluginId]() {
    QVector<std::pair<uint64_t, QString>> removedPanels;
    std::vector<std::unique_ptr<PluginPanelModel>> retiredModels;
    QVector<uint64_t> removedPopups;
    QStringList removedSegments;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      for (auto it = m_panels.begin(); it != m_panels.end();) {
        if ((numericPluginId != 0u && it->second.info.ownerPluginId == numericPluginId) ||
            (!pluginId.isEmpty() && it->second.info.pluginIdStr == pluginId)) {
          removedPanels.append({it->first, it->second.info.panelKey});
          if (it->second.model) retiredModels.push_back(std::move(it->second.model));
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
    // Emit close/destroy signals before freeing retired PluginPanelModel instances on GUI thread.
    for (const auto& [pid, pkey] : removedPanels) {
      emit panelClosed(pid, pkey);
      emit panelDestroyed(pid);
    }
    retiredModels.clear();
    for (const uint64_t popId : removedPopups) emit popupClosed(popId);
    for (const QString& segId : removedSegments) emit statusSegmentRemoved(segId);
  });
}

void DeclarativeUiRegistry::clearAll() {
  invokeOnUiRegistryThread(this, [this]() {
    QVector<std::pair<uint64_t, QString>> removedPanels;
    std::vector<std::unique_ptr<PluginPanelModel>> retiredModels;
    QVector<uint64_t> removedPopups;
    QStringList removedSegments;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      retiredModels.reserve(m_panels.size());
      for (auto& [id, p] : m_panels) {
        removedPanels.append({id, p.info.panelKey});
        if (p.model) retiredModels.push_back(std::move(p.model));
      }
      for (const auto& [id, pop] : m_popups) { (void)pop; removedPopups.append(id); }
      removedSegments = m_statusSegments.keys();
      m_panels.clear();
      m_panelKeyToId.clear();
      m_popups.clear();
      m_statusSegments.clear();
      m_pendingPrompts.clear();
      m_lastProfileDataset.reset();
      m_publishedArtifacts.clear();
    }
    for (const auto& [pid, pkey] : removedPanels) {
      emit panelClosed(pid, pkey);
      emit panelDestroyed(pid);
    }
    retiredModels.clear();
    for (const uint64_t popId : removedPopups) emit popupClosed(popId);
    for (const QString& segId : removedSegments) emit statusSegmentRemoved(segId);
  });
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

    const GridLockPanelKind kind = desc->kind;
    const GridLockPanelDockArea dockArea = desc->dock_area;
    const uint64_t customBufferId = desc->custom_buffer_id;
    const uint32_t ownerPluginId = ctx->numericPluginId;
    const QString pluginIdStr = ctx->pluginId;

    uint64_t panelId = GRIDLOCK_INVALID_PANEL_ID;
    const bool invoked = invokeOnUiRegistryThread(self, [&]() {
      {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        if (self->m_panelKeyToId.contains(key)) {
          panelId = self->m_panelKeyToId.value(key);
          auto& existing = self->m_panels[panelId];
          existing.info.title = title;
          existing.info.kind = kind;
          existing.info.dockArea = dockArea;
          existing.info.customBufferId = customBufferId;
          existing.info.faIconCode = desc->fa_icon_code;
        } else {
          panelId = self->m_nextPanelId++;
          ManagedPanel mp;
          mp.info.panelId = panelId;
          mp.info.ownerPluginId = ownerPluginId;
          mp.info.pluginIdStr = pluginIdStr;
          mp.info.panelKey = key;
          mp.info.title = title;
          mp.info.kind = kind;
          mp.info.dockArea = dockArea;
          mp.info.customBufferId = customBufferId;
          mp.info.faIconCode = desc->fa_icon_code;
          mp.model = std::make_unique<PluginPanelModel>(kind, headers);
          self->m_panels.emplace(panelId, std::move(mp));
          self->m_panelKeyToId.insert(key, panelId);
        }
      }
      emit self->panelCreated(panelId);
    });
    if (!invoked || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_UNSUPPORTED;
    *outPanelId = panelId;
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
    GridLockStatus status = GRIDLOCK_ERR_UNSUPPORTED;
    const bool invoked = invokeOnUiRegistryThread(self, [&]() {
      QString key;
      std::unique_ptr<PluginPanelModel> retiredModel;
      {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        auto it = self->m_panels.find(panelId);
        if (it == self->m_panels.end()) {
          status = GRIDLOCK_ERR_NOT_FOUND;
          return;
        }
        key = it->second.info.panelKey;
        retiredModel = std::move(it->second.model);
        self->m_panelKeyToId.remove(key);
        self->m_panels.erase(it);
      }
      emit self->panelClosed(panelId, key);
      emit self->panelDestroyed(panelId);
      retiredModel.reset();
      status = GRIDLOCK_OK;
    });
    return invoked ? status : GRIDLOCK_ERR_UNSUPPORTED;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

void DeclarativeUiRegistry::destroyPanel(uint64_t panelId) {
  if (panelId == GRIDLOCK_INVALID_PANEL_ID) return;
  invokeOnUiRegistryThread(this, [this, panelId]() {
    QString key;
    std::unique_ptr<PluginPanelModel> retiredModel;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      auto it = m_panels.find(panelId);
      if (it == m_panels.end()) return;
      key = it->second.info.panelKey;
      retiredModel = std::move(it->second.model);
      m_panelKeyToId.remove(key);
      m_panels.erase(it);
    }
    emit panelClosed(panelId, key);
    emit panelDestroyed(panelId);
    retiredModel.reset();
  });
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

    auto applyRows = [guard = QPointer<DeclarativeUiRegistry>(self), panelId, parsed = std::move(parsed)]() {
      if (!guard) return;
      PluginPanelModel* model = guard->panelModel(panelId);
      if (!model) return;
      model->replaceRows(parsed);
      emit guard->panelUpdated(panelId);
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
    seg.faIconCode = desc->fa_icon_code;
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
    emit ctx->bridge->navigateRequested(ctx->pluginId, QString::fromUtf8(fileUtf8), line, (std::max)(0, column));
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbGetThemeInfo(
    void* hostCtx, GridLockThemeInfo* outTheme) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || outTheme == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    bool handled = false;
    const bool invoked = invokeOnUiRegistryThread(self, [bridge = ctx->bridge, outTheme, &handled]() {
      emit bridge->themeInfoRequested(outTheme, &handled);
    });
    if (!invoked) return GRIDLOCK_ERR_UNSUPPORTED;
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

void DeclarativeUiRegistry::setSplitPaneHooks(
    std::function<uint64_t()> getActivePaneFn,
    std::function<uint64_t(int32_t, const QString&)> splitPaneFn,
    std::function<GridLockStatus(uint64_t)> focusPaneFn,
    std::function<GridLockStatus(uint64_t)> closePaneFn) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_getActivePaneFn = std::move(getActivePaneFn);
  m_splitPaneFn = std::move(splitPaneFn);
  m_focusPaneFn = std::move(focusPaneFn);
  m_closePaneFn = std::move(closePaneFn);
}

uint64_t GRIDLOCK_CALL DeclarativeUiRegistry::cbGetActivePaneId(void* hostCtx) noexcept {
  try {
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx);
    if (!self) return 0u;
    std::function<uint64_t()> fn;
    uint64_t fallback = 1u;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      fn = self->m_getActivePaneFn;
      fallback = self->m_headlessActivePaneId;
    }
    if (fn) {
      uint64_t res = 0u;
      invokeOnUiRegistryThread(self, [&]() { res = fn(); });
      return res;
    }
    return fallback;
  } catch (...) {
    return 0u;
  }
}

uint64_t GRIDLOCK_CALL DeclarativeUiRegistry::cbSplitPane(void* hostCtx,
                                                          int32_t orientation,
                                                          const char* filePathUtf8) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (!self) return 0u;
    const QString path = filePathUtf8 ? QString::fromUtf8(filePathUtf8) : QString();
    std::function<uint64_t(int32_t, const QString&)> fn;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      fn = self->m_splitPaneFn;
    }
    if (fn) {
      uint64_t newPaneId = 0u;
      invokeOnUiRegistryThread(self, [&]() { newPaneId = fn(orientation, path); });
      return newPaneId;
    }
    uint64_t newId = 0u;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      newId = self->m_nextHeadlessPaneId++;
      self->m_headlessPaneIds.insert(newId);
      self->m_headlessActivePaneId = newId;
    }
    if (ctx && ctx->bridge && ctx->bridge->autocmdDispatcher()) {
      ctx->bridge->autocmdDispatcher()->dispatchPaneFocusChanged(
          newId, ctx->bridge->bufferStore()->activeBufferId(), path);
    }
    return newId;
  } catch (...) {
    return 0u;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbFocusPane(void* hostCtx,
                                                                uint64_t paneId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (!self || paneId == 0u) return GRIDLOCK_ERR_INVALID_ARG;
    std::function<GridLockStatus(uint64_t)> fn;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      fn = self->m_focusPaneFn;
    }
    if (fn) {
      GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
      invokeOnUiRegistryThread(self, [&]() { st = fn(paneId); });
      return st;
    }
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (!self->m_headlessPaneIds.contains(paneId)) return GRIDLOCK_ERR_NOT_FOUND;
      self->m_headlessActivePaneId = paneId;
    }
    if (ctx && ctx->bridge && ctx->bridge->autocmdDispatcher()) {
      ctx->bridge->autocmdDispatcher()->dispatchPaneFocusChanged(
          paneId, ctx->bridge->bufferStore()->activeBufferId());
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbClosePane(void* hostCtx,
                                                                uint64_t paneId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    DeclarativeUiRegistry* self = uiRegFromHostCtx(hostCtx, &ctx);
    if (!self || paneId == 0u) return GRIDLOCK_ERR_INVALID_ARG;
    std::function<GridLockStatus(uint64_t)> fn;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      fn = self->m_closePaneFn;
    }
    if (fn) {
      GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
      invokeOnUiRegistryThread(self, [&]() { st = fn(paneId); });
      return st;
    }
    uint64_t nextFocus = 1u;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (!self->m_headlessPaneIds.contains(paneId)) return GRIDLOCK_ERR_NOT_FOUND;
      if (self->m_headlessPaneIds.size() <= 1) return GRIDLOCK_ERR_UNSUPPORTED;
      self->m_headlessPaneIds.remove(paneId);
      if (self->m_headlessActivePaneId == paneId) {
        self->m_headlessActivePaneId = *self->m_headlessPaneIds.constBegin();
      }
      nextFocus = self->m_headlessActivePaneId;
    }
    if (ctx && ctx->bridge && ctx->bridge->autocmdDispatcher()) {
      ctx->bridge->autocmdDispatcher()->dispatchPaneFocusChanged(
          nextFocus, ctx->bridge->bufferStore()->activeBufferId());
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
