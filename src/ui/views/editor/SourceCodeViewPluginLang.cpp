/**
 * @file SourceCodeViewPluginLang.cpp
 * @brief ABI v2.2 plugin highlight, nested injection, fold, and outline provider integration for `SourceCodeView`.
 */

#include "SourceCodeView.hpp"

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "PluginLanguageHighlighter.hpp"

#include <QPalette>
#include <QTimer>

#include <algorithm>
#include <string>

namespace gridlock::ui {

namespace {

[[nodiscard]] bool isBuiltInOutlineOwnedLanguage(services::editor::EditorLanguage lang) noexcept {
  return lang == services::editor::EditorLanguage::C ||
         lang == services::editor::EditorLanguage::Cpp ||
         lang == services::editor::EditorLanguage::Fortran;
}

[[nodiscard]] QString currentLanguageIdForView(const SourceCodeView* view) {
  if (!view) return {};
  const std::string_view lid = services::editor::TreeSitterService::language_id(view->languageMode());
  return QString::fromLatin1(lid.data(), static_cast<qsizetype>(lid.size()));
}

}  // namespace

void SourceCodeView::schedulePluginLanguageRefresh() {
  if (m_largeFileMode || !m_pluginBridge) return;
  auto* reg = m_pluginBridge->languageProviderRegistry();
  if (!reg) return;
  const QString langId = currentLanguageIdForView(this);
  if (!reg->hasHighlightProviderFor(m_currentFilePath, langId) &&
      !reg->hasOutlineProviderFor(m_currentFilePath, langId)) {
    return;
  }
  if (m_pluginLangTimer) m_pluginLangTimer->start(40);
}

void SourceCodeView::clearPluginLanguageProviderState() {
  if (m_pluginLangTimer) m_pluginLangTimer->stop();
  const bool hadHighlight = m_hasPluginHighlightResult;
  const bool hadFolds = m_hasPluginHighlightResult && !m_pluginHighlightResult.folds.empty();
  const bool hadOutline = !m_pluginOutlineEntries.empty();

  m_hasPluginHighlightResult = false;
  m_pluginHighlightResult = {};
  m_pluginOutlineEntries.clear();
  m_pluginOutlineOwnerPluginId = 0u;
  m_pluginOutlineRevision = 0u;

  if (m_treeSitter) {
    m_treeSitter->set_external_provider_active(false);
  }
  if (hadHighlight && m_editorViewport) {
    m_editorViewport->layout_cache().clear_all_base_formats();
    if (m_treeSitter) m_treeSitter->rehighlight();
    if (m_editorViewport->viewport()) m_editorViewport->viewport()->update();
  }
  if (hadFolds) {
    refreshFoldRegions();
  }
  if (hadOutline) {
    emit pluginOutlineChanged(m_engine.revision());
  }
}

bool SourceCodeView::applyPluginDocumentData(
    const core::plugins::PluginDocumentDataResult& result) {
  if (!result.matched || !result.ok) return false;
  if (result.revision != m_engine.revision()) return false;

  m_pluginHighlightResult = result;
  m_hasPluginHighlightResult = true;
  if (m_treeSitter) m_treeSitter->set_external_provider_active(true);

  reapplyPluginLanguageTheme();
  refreshFoldRegions();
  return true;
}

bool SourceCodeView::applyPluginOutlineResult(
    const core::plugins::PluginOutlineResult& result) {
  if (!result.matched || !result.ok) return false;
  if (result.revision != m_engine.revision()) return false;

  m_pluginOutlineEntries = result.entries;
  m_pluginOutlineOwnerPluginId = result.ownerPluginId;
  m_pluginOutlineRevision = result.revision;
  emit pluginOutlineChanged(result.revision);
  return true;
}

void SourceCodeView::reapplyPluginLanguageTheme() {
  if (!m_hasPluginHighlightResult || !m_editorViewport) return;
  if (m_pluginHighlightResult.revision != m_engine.revision()) return;

  const auto tsCfg = core::ConfigManager::instance().treeSitterConfig();
  const QString langId = currentLanguageIdForView(this);
  const bool enableInjections = tsCfg.effectiveInjectionsEnabled(langId);

  const services::editor::SyntaxPalette syn =
      m_treeSitter ? m_treeSitter->syntax_palette() : services::editor::SyntaxPalette{};
  const QColor defaultFg = m_editorViewport->palette_colors().foreground.isValid()
                               ? m_editorViewport->palette_colors().foreground
                               : palette().color(QPalette::Text);

  const std::string utf8 = m_engine.text();
  auto perLine = services::editor::PluginLanguageHighlighter::buildLineFormats(
      utf8, m_pluginHighlightResult, syn, defaultFg, enableInjections);

  m_editorViewport->layout_cache().clear_all_base_formats();
  const size_t lineLimit = (std::min)(perLine.size(), m_engine.line_count());
  for (size_t ln = 0u; ln < lineLimit; ++ln) {
    if (!perLine[ln].isEmpty()) {
      m_editorViewport->layout_cache().set_line_formats(ln, std::move(perLine[ln]));
    }
  }
  if (m_editorViewport->viewport()) m_editorViewport->viewport()->update();
}

void SourceCodeView::refreshPluginLanguageProvidersNow() {
  if (m_pluginLangTimer) m_pluginLangTimer->stop();
  if (m_largeFileMode || !m_pluginBridge) {
    clearPluginLanguageProviderState();
    return;
  }
  auto* reg = m_pluginBridge->languageProviderRegistry();
  if (!reg) {
    clearPluginLanguageProviderState();
    return;
  }

  const QString langId = currentLanguageIdForView(this);
  const bool hasHighlight = reg->hasHighlightProviderFor(m_currentFilePath, langId);
  const bool builtInOutline = isBuiltInOutlineOwnedLanguage(m_languageMode);
  const bool hasOutline = !builtInOutline && reg->hasOutlineProviderFor(m_currentFilePath, langId);

  if (!hasHighlight && !hasOutline) {
    clearPluginLanguageProviderState();
    return;
  }

  const uint64_t rev = m_engine.revision();
  const std::string utf8 = m_engine.text();

  if (hasHighlight) {
    const auto docRes = reg->evaluateDocument(m_currentFilePath, langId, utf8, rev);
    if (!applyPluginDocumentData(docRes)) {
      if (m_hasPluginHighlightResult) {
        m_hasPluginHighlightResult = false;
        m_pluginHighlightResult = {};
        if (m_treeSitter) m_treeSitter->set_external_provider_active(false);
        if (m_editorViewport) {
          m_editorViewport->layout_cache().clear_all_base_formats();
          if (m_treeSitter) m_treeSitter->rehighlight();
          if (m_editorViewport->viewport()) m_editorViewport->viewport()->update();
        }
        refreshFoldRegions();
      }
    }
  } else if (m_hasPluginHighlightResult) {
    m_hasPluginHighlightResult = false;
    m_pluginHighlightResult = {};
    if (m_treeSitter) m_treeSitter->set_external_provider_active(false);
    if (m_editorViewport) {
      m_editorViewport->layout_cache().clear_all_base_formats();
      if (m_treeSitter) m_treeSitter->rehighlight();
      if (m_editorViewport->viewport()) m_editorViewport->viewport()->update();
    }
    refreshFoldRegions();
  }

  if (hasOutline) {
    const auto outRes = reg->evaluateOutline(m_currentFilePath, langId, utf8, rev);
    if (!applyPluginOutlineResult(outRes) && !m_pluginOutlineEntries.empty()) {
      m_pluginOutlineEntries.clear();
      m_pluginOutlineOwnerPluginId = 0u;
      m_pluginOutlineRevision = rev;
      emit pluginOutlineChanged(rev);
    }
  } else if (!m_pluginOutlineEntries.empty()) {
    m_pluginOutlineEntries.clear();
    m_pluginOutlineOwnerPluginId = 0u;
    m_pluginOutlineRevision = rev;
    emit pluginOutlineChanged(rev);
  }
}

void SourceCodeView::onPluginLanguageProvidersChanged(uint32_t affectedPluginId) {
  if (m_pluginLangTimer) m_pluginLangTimer->stop();
  const bool highlightAffected =
      m_hasPluginHighlightResult &&
      (affectedPluginId == 0u || m_pluginHighlightResult.ownerPluginId == affectedPluginId);
  const bool outlineAffected =
      !m_pluginOutlineEntries.empty() &&
      (affectedPluginId == 0u || m_pluginOutlineOwnerPluginId == affectedPluginId);
  if (highlightAffected || outlineAffected) {
    clearPluginLanguageProviderState();
  }
  refreshPluginLanguageProvidersNow();
}

}  // namespace gridlock::ui
