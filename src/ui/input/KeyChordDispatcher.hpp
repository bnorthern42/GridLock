/**
 * @file KeyChordDispatcher.hpp
 * @brief Compatibility alias forwarding `KeyChordDispatcher` directly to the single
 *        unified `KeySequenceDispatcher`.
 */

#pragma once

#include "KeySequenceDispatcher.hpp"

namespace gridlock::ui {

using KeyChordDispatcher = KeySequenceDispatcher;

}  // namespace gridlock::ui
