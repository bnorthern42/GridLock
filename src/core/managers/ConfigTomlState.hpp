/**
 * @file ConfigTomlState.hpp
 * @brief Private Pimpl storage isolating `<toml++/toml.h>` from `ConfigManager.hpp` callers.
 */

#pragma once

#include <toml++/toml.h>

namespace gridlock::core {

// Pimpl wrapper holding the parsed global `config.toml` table owned by `ConfigManager`.
// Isolates `<toml++/toml.h>` parse templates from headers that only include `ConfigManager.hpp`.
struct ConfigTomlState {
  // In-memory root TOML table synchronized with `ConfigManager::configFilePath()`.
  toml::table config;
};

}  // namespace gridlock::core
