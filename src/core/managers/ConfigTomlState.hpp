/**
 * @file ConfigTomlState.hpp
 * @brief Private Pimpl storage isolating `<toml++/toml.h>` from `ConfigManager.hpp` callers.
 */

#pragma once

#include <QString>
#include <string_view>

#include <toml++/toml.h>

namespace gridlock::core {

/// @brief Pimpl wrapper holding the parsed global `config.toml` table owned by @ref ConfigManager.
///
/// Isolates `<toml++/toml.h>` parse templates from headers that only include `ConfigManager.hpp`.
struct ConfigTomlState {
  /// @brief In-memory root TOML table synchronized with `ConfigManager::configFilePath()`.
  toml::table config;
  /// @brief In-memory runtime state table synchronized with `ConfigManager::stateFilePath()`.
  toml::table state;
};

namespace detail {
bool loadTomlForUpdate(const QString& filePath, toml::table& outTbl);
bool writeTomlAtomically(const QString& filePath, const toml::table& tbl);

inline toml::table& ensureChildTable(toml::table& parent, std::string_view key) {
  if (auto* tbl = parent[key].as_table()) return *tbl;
  parent.insert_or_assign(key, toml::table{});
  return *parent[key].as_table();
}

inline const toml::table* findChildTable(const toml::table& parent, std::string_view key) {
  if (const auto* node = parent.get(key)) return node->as_table();
  return nullptr;
}
}  // namespace detail

}  // namespace gridlock::core
