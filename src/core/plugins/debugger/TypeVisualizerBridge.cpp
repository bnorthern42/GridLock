/**
 * @file TypeVisualizerBridge.cpp
 * @brief Implementation of C99 plugin type visualizer registration, evaluation, and unload cleanup.
 */

#include "TypeVisualizerBridge.hpp"

#include <algorithm>

#include <QByteArray>

namespace gridlock::core::plugins {

namespace {

constexpr int kMaxVisualizerChildren = 256;

struct VisualizerWriterState {
  QString summary;
  QVector<VisualizerChildRow> children;
  bool summarySet = false;
};

GridLockStatus GRIDLOCK_CALL cbSetSummary(void* writerCtx, const char* summaryUtf8) noexcept {
  try {
    auto* st = static_cast<VisualizerWriterState*>(writerCtx);
    if (st == nullptr || summaryUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    st->summary = QString::fromUtf8(summaryUtf8);
    st->summarySet = true;
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL cbAddChild(void* writerCtx,
                                        const char* nameUtf8,
                                        const char* valueUtf8,
                                        const char* typeUtf8) noexcept {
  try {
    auto* st = static_cast<VisualizerWriterState*>(writerCtx);
    if (st == nullptr || nameUtf8 == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    if (st->children.size() >= kMaxVisualizerChildren) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    st->children.append(VisualizerChildRow{
        QString::fromUtf8(nameUtf8),
        valueUtf8 ? QString::fromUtf8(valueUtf8) : QString(),
        typeUtf8 ? QString::fromUtf8(typeUtf8) : QString(),
    });
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace

TypeVisualizerBridge::TypeVisualizerBridge(QObject* parent) : QObject(parent) {}

void TypeVisualizerBridge::onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) {
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const size_t n = std::erase_if(m_visualizers, [&](const RegisteredTypeVisualizer& v) {
      return (numericPluginId != 0u && v.ownerPluginId == numericPluginId) ||
             (!pluginId.isEmpty() && v.pluginIdStr == pluginId);
    });
    removed = (n > 0u);
  }
  if (removed) emit visualizersChanged();
}

void TypeVisualizerBridge::clearAll() {
  bool hadAny = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    hadAny = !m_visualizers.empty();
    m_visualizers.clear();
  }
  if (hadAny) emit visualizersChanged();
}

GridLockStatus TypeVisualizerBridge::registerVisualizer(uint32_t ownerPluginId,
                                                        const QString& pluginIdStr,
                                                        const gridlock_host_api_t* hostApi,
                                                        const gridlock_type_visualizer_desc_t* desc) {
  if (desc == nullptr || desc->struct_size < sizeof(gridlock_type_visualizer_desc_t) ||
      desc->visualizer_id_utf8 == nullptr || desc->type_regex_utf8 == nullptr ||
      desc->format_fn == nullptr) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const QString visId = QString::fromUtf8(desc->visualizer_id_utf8).trimmed();
  const QString pattern = QString::fromUtf8(desc->type_regex_utf8).trimmed();
  if (visId.isEmpty() || pattern.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

  QRegularExpression rx(pattern);
  if (!rx.isValid()) return GRIDLOCK_ERR_INVALID_ARG;

  RegisteredTypeVisualizer rec;
  rec.ownerPluginId = ownerPluginId;
  rec.pluginIdStr = pluginIdStr;
  rec.visualizerId = visId;
  rec.typeRegexPattern = pattern;
  rec.compiledRegex = std::move(rx);
  rec.priority = desc->priority;
  rec.formatFn = desc->format_fn;
  rec.pluginCtx = desc->plugin_ctx;
  rec.hostApi = hostApi;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::erase_if(m_visualizers, [&](const RegisteredTypeVisualizer& existing) {
      return existing.visualizerId == visId && existing.ownerPluginId == ownerPluginId;
    });
    const auto pos = std::upper_bound(
        m_visualizers.begin(), m_visualizers.end(), rec,
        [](const RegisteredTypeVisualizer& a, const RegisteredTypeVisualizer& b) {
          return a.priority < b.priority;
        });
    m_visualizers.insert(pos, std::move(rec));
  }
  emit visualizersChanged();
  return GRIDLOCK_OK;
}

GridLockStatus TypeVisualizerBridge::unregisterVisualizer(uint32_t ownerPluginId,
                                                          const QString& visualizerId) {
  const QString clean = visualizerId.trimmed();
  if (clean.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
  bool removed = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const size_t n = std::erase_if(m_visualizers, [&](const RegisteredTypeVisualizer& v) {
      return v.visualizerId == clean && (ownerPluginId == 0u || v.ownerPluginId == ownerPluginId);
    });
    removed = (n > 0u);
  }
  if (!removed) return GRIDLOCK_ERR_NOT_FOUND;
  emit visualizersChanged();
  return GRIDLOCK_OK;
}

EvaluatedTypeVisualization TypeVisualizerBridge::evaluate(int32_t rank,
                                                          const QString& name,
                                                          const QString& expression,
                                                          const QString& typeName,
                                                          const QString& rawValue,
                                                          uint64_t address) const {
  EvaluatedTypeVisualization result;
  if (typeName.trimmed().isEmpty()) return result;

  RegisteredTypeVisualizer matchedVis;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& vis : m_visualizers) {
      if (vis.compiledRegex.isValid() && vis.compiledRegex.match(typeName).hasMatch()) {
        matchedVis = vis;
        found = true;
        break;
      }
    }
  }
  if (!found || matchedVis.formatFn == nullptr) return result;

  const QByteArray nameUtf8 = name.toUtf8();
  const QByteArray exprUtf8 = expression.toUtf8();
  const QByteArray typeUtf8 = typeName.toUtf8();
  const QByteArray rawValUtf8 = rawValue.toUtf8();

  gridlock_visualizer_input_t input = {};
  input.struct_size = static_cast<uint32_t>(sizeof(gridlock_visualizer_input_t));
  input.rank = rank;
  input.name_utf8 = nameUtf8.constData();
  input.expression_utf8 = exprUtf8.constData();
  input.type_utf8 = typeUtf8.constData();
  input.raw_value_utf8 = rawValUtf8.constData();
  input.address = address;

  VisualizerWriterState writer;
  gridlock_visualizer_output_t output = {};
  output.struct_size = static_cast<uint32_t>(sizeof(gridlock_visualizer_output_t));
  output.writer_ctx = &writer;
  output.set_summary = &cbSetSummary;
  output.add_child = &cbAddChild;

  try {
    const GridLockStatus st = matchedVis.formatFn(matchedVis.pluginCtx, matchedVis.hostApi, &input, &output);
    if (st == GRIDLOCK_OK && (writer.summarySet || !writer.children.isEmpty())) {
      result.matched = true;
      result.summary = writer.summarySet ? writer.summary : rawValue;
      result.children = std::move(writer.children);
    }
  } catch (...) {
  }
  return result;
}

bool TypeVisualizerBridge::hasVisualizers() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return !m_visualizers.empty();
}

}  // namespace gridlock::core::plugins
