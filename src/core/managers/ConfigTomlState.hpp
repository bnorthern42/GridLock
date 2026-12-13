/**
 * @file ConfigTomlState.hpp
 * @brief Private Pimpl storage isolating `<toml++/toml.h>` from `ConfigManager.hpp` callers.
 */

#pragma once

#include <toml++/toml.h>

namespace gridlock::core {

/// @brief Pimpl wrapper holding the parsed global `config.toml` table owned by @ref ConfigManager.
///
/// Isolates `<toml++/toml.h>` parse templates from headers that only include `ConfigManager.hpp`.
struct ConfigTomlState {
  /// @brief In-memory root TOML table synchronized with `ConfigManager::configFilePath()`.
  toml::table config;
};

}  // namespace gridlock::core
