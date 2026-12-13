/**
 * @file DeclarativeUiCanvas.cpp
 * @brief Canvas surface colormap LUTs, blitting, retained draw commands, and input dispatch
 *        for `DeclarativeUiRegistry`.
 */

#include "DeclarativeUiRegistry.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include <QByteArray>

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
    const float u = std::clamp((t - a.t) / (std::max)(1e-6f, b.t - a.t), 0.0f, 1.0f);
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

DeclarativeUiRegistry* canvasUiRegFromHostCtx(void* hostCtx) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->uiRegistry();
}

}  // namespace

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
        const size_t idx =
            static_cast<size_t>(std::clamp<int>(static_cast<int>(std::lround(norm * 255.0f)), 0, 255));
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
  try {
    cb(userData, panelId, worldX, worldY, gridRow, gridCol, button);
  } catch (...) {
  }
}

bool DeclarativeUiRegistry::hasCanvasKeyHandler(uint64_t panelId) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_panels.find(panelId);
  return it != m_panels.end() && it->second.canvasKeyCb != nullptr;
}

void DeclarativeUiRegistry::invokeCanvasKey(
    uint64_t panelId, const QString& keyName, int32_t qtKey, uint32_t mods) {
  gridlock_canvas_key_cb cb = nullptr;
  void* ud = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_panels.find(panelId);
    if (it == m_panels.end() || !it->second.canvasKeyCb) return;
    cb = it->second.canvasKeyCb;
    ud = it->second.canvasKeyUserData;
  }
  const QByteArray k = keyName.toUtf8();
  try {
    cb(ud, panelId, k.constData(), qtKey, mods);
  } catch (...) {
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasSubmitCommands(
    void* hostCtx, gridlock_panel_id_t panelId, const gridlock_draw_cmd_t* cmds, uint32_t count) noexcept {
  try {
    DeclarativeUiRegistry* self = canvasUiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || (count > 0u && cmds == nullptr) ||
        count > 65536u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QVector<RetainedDrawCmd> retained;
    retained.reserve(static_cast<qsizetype>(count));
    for (uint32_t i = 0u; i < count; ++i) {
      const gridlock_draw_cmd_t& src = cmds[i];
      if (src.struct_size < sizeof(gridlock_draw_cmd_t)) return GRIDLOCK_ERR_INVALID_ARG;
      RetainedDrawCmd dst;
      dst.op = src.op;
      dst.x = src.x;
      dst.y = src.y;
      dst.w = src.w;
      dst.h = src.h;
      dst.radius = src.radius;
      dst.strokeWidth = src.stroke_width > 0.0f ? src.stroke_width : 1.5f;
      dst.rgbaStroke = src.rgba_stroke;
      dst.rgbaFill = src.rgba_fill;
      dst.fontPt = src.font_pt > 0.0f ? src.font_pt : 9.0f;
      if (src.text_utf8 != nullptr) dst.text = QString::fromUtf8(src.text_utf8);
      if (src.points != nullptr && src.point_count > 0u) {
        const uint32_t nPts = std::min<uint32_t>(src.point_count, 65536u);
        dst.points.reserve(static_cast<qsizetype>(nPts));
        for (uint32_t j = 0u; j < nPts; ++j) {
          dst.points.append(QPointF(src.points[j].x, src.points[j].y));
        }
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
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasBlitScalarGrid(
    void* hostCtx,
    gridlock_panel_id_t panelId,
    const float* data,
    uint32_t rows,
    uint32_t cols,
    float vmin,
    float vmax,
    gridlock_colormap_t cmap) noexcept {
  try {
    DeclarativeUiRegistry* self = canvasUiRegFromHostCtx(hostCtx);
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
    void* hostCtx,
    gridlock_panel_id_t panelId,
    const uint8_t* rgbaBytes,
    uint32_t width,
    uint32_t height) noexcept {
  try {
    DeclarativeUiRegistry* self = canvasUiRegFromHostCtx(hostCtx);
    if (self == nullptr || panelId == GRIDLOCK_INVALID_PANEL_ID || rgbaBytes == nullptr ||
        width == 0u || height == 0u || width > 4096u || height > 4096u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    QImage img(static_cast<int>(width), static_cast<int>(height), QImage::Format_RGBA8888);
    if (img.isNull()) return GRIDLOCK_ERR_INVALID_ARG;
    const size_t rowBytes = static_cast<size_t>(width) * 4u;
    for (uint32_t y = 0u; y < height; ++y) {
      std::memcpy(img.scanLine(static_cast<int>(y)),
                  rgbaBytes + static_cast<size_t>(y) * rowBytes, rowBytes);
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
    DeclarativeUiRegistry* self = canvasUiRegFromHostCtx(hostCtx);
    if (!self || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(self->m_mutex);
    auto it = self->m_panels.find(panelId);
    if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
    if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
    it->second.canvasClickCb = cb;
    it->second.canvasClickUserData = cb ? userData : nullptr;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL DeclarativeUiRegistry::cbCanvasSetKeyHandler(
    void* hostCtx, gridlock_panel_id_t panelId, gridlock_canvas_key_cb cb, void* userData) noexcept {
  try {
    DeclarativeUiRegistry* self = canvasUiRegFromHostCtx(hostCtx);
    if (!self || panelId == GRIDLOCK_INVALID_PANEL_ID) return GRIDLOCK_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(self->m_mutex);
    auto it = self->m_panels.find(panelId);
    if (it == self->m_panels.end()) return GRIDLOCK_ERR_NOT_FOUND;
    if (it->second.info.kind != GRIDLOCK_PANEL_CANVAS) return GRIDLOCK_ERR_INVALID_ARG;
    it->second.canvasKeyCb = cb;
    it->second.canvasKeyUserData = cb ? userData : nullptr;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
