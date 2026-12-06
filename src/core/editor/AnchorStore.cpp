/**
 * @file AnchorStore.cpp
 * @brief Persistent byte-offset anchor tracker with Left/Right insertion gravity.
 */

#include "AnchorStore.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace gridlock::core::editor {

AnchorId AnchorStore::insert_anchor(size_t byte_offset,
                                    Gravity gravity,
                                    AnchorCategory category,
                                    uint64_t tag) {
  const AnchorId id = m_nextId++;
  m_anchors.emplace(id, AnchorRecord{id, byte_offset, gravity, category, tag, {}, {}});
  return id;
}

AnchorId AnchorStore::insert_virtual_text(size_t byte_offset,
                                          std::string virt_text,
                                          std::string virt_text_hl,
                                          Gravity gravity,
                                          uint64_t tag) {
  const AnchorId id = m_nextId++;
  m_anchors.emplace(id, AnchorRecord{id, byte_offset, gravity, AnchorCategory::Extmark, tag,
                                     std::move(virt_text), std::move(virt_text_hl)});
  return id;
}

bool AnchorStore::remove_anchor(AnchorId id) { return m_anchors.erase(id) > 0; }

void AnchorStore::clear_category(AnchorCategory category) {
  for (auto it = m_anchors.begin(); it != m_anchors.end();) {
    if (it->second.category == category) {
      it = m_anchors.erase(it);
    } else {
      ++it;
    }
  }
}

void AnchorStore::clear_by_tag(AnchorCategory category, uint64_t tag) {
  if (tag == 0) {
    clear_category(category);
    return;
  }
  for (auto it = m_anchors.begin(); it != m_anchors.end();) {
    if (it->second.category == category && it->second.tag == tag) {
      it = m_anchors.erase(it);
    } else {
      ++it;
    }
  }
}

void AnchorStore::clear() { m_anchors.clear(); }

std::optional<size_t> AnchorStore::resolve(AnchorId id) const noexcept {
  const auto it = m_anchors.find(id);
  if (it == m_anchors.end()) {
    return std::nullopt;
  }
  return it->second.byte_offset;
}

std::optional<AnchorRecord> AnchorStore::get(AnchorId id) const noexcept {
  const auto it = m_anchors.find(id);
  if (it == m_anchors.end()) {
    return std::nullopt;
  }
  return it->second;
}

std::vector<AnchorRecord> AnchorStore::all_sorted() const {
  std::vector<AnchorRecord> out;
  out.reserve(m_anchors.size());
  for (const auto& [id, rec] : m_anchors) {
    (void)id;
    out.push_back(rec);
  }
  std::sort(out.begin(), out.end(), [](const AnchorRecord& a, const AnchorRecord& b) {
    if (a.byte_offset != b.byte_offset) {
      return a.byte_offset < b.byte_offset;
    }
    return a.id < b.id;
  });
  return out;
}

std::vector<AnchorRecord> AnchorStore::by_category(AnchorCategory category) const {
  std::vector<AnchorRecord> out;
  for (const auto& [id, rec] : m_anchors) {
    (void)id;
    if (rec.category == category) {
      out.push_back(rec);
    }
  }
  std::sort(out.begin(), out.end(), [](const AnchorRecord& a, const AnchorRecord& b) {
    if (a.byte_offset != b.byte_offset) {
      return a.byte_offset < b.byte_offset;
    }
    return a.id < b.id;
  });
  return out;
}

void AnchorStore::apply_edit(size_t offset,
                             size_t deleted_len,
                             size_t inserted_len,
                             std::vector<SavedAnchorOffset>* touched_out) {
  const size_t del_end = offset + deleted_len;
  for (auto& [id, rec] : m_anchors) {
    const size_t pos = rec.byte_offset;
    if (touched_out != nullptr && offset <= pos && pos <= del_end) {
      touched_out->push_back(SavedAnchorOffset{id, pos});
    }

    if (pos < offset) {
      continue;
    }
    if (deleted_len == 0) {
      if (pos > offset) {
        rec.byte_offset = pos + inserted_len;
      } else if (rec.gravity == Gravity::Right) {
        rec.byte_offset = offset + inserted_len;
      }
      continue;
    }

    if (pos >= del_end) {
      rec.byte_offset = (pos - deleted_len) + inserted_len;
    } else if (rec.gravity == Gravity::Left) {
      rec.byte_offset = offset;
    } else {
      rec.byte_offset = offset + inserted_len;
    }
  }
}

void AnchorStore::restore_saved_offsets(std::span<const SavedAnchorOffset> saved) {
  for (const auto& entry : saved) {
    const auto it = m_anchors.find(entry.id);
    if (it != m_anchors.end()) {
      it->second.byte_offset = entry.byte_offset;
    }
  }
}

void AnchorStore::clamp_all(size_t max_byte_offset) noexcept {
  for (auto& [id, rec] : m_anchors) {
    (void)id;
    if (rec.byte_offset > max_byte_offset) {
      rec.byte_offset = max_byte_offset;
    }
  }
}

}  // namespace gridlock::core::editor
