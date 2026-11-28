/**
 * @file ConfigTomlState.hpp
 * @brief Private Pimpl storage isolating `<toml++/toml.h>` from `ConfigManager.hpp` callers.
 */

#pragma once

#include <toml++/toml.h>

namespace gridlock::core {

/** @brief Opaque in-memory TOML table state owned by `ConfigManager`. */
struct ConfigTomlState {
  toml::table config;
};

}  // namespace gridlock::core
