#pragma once

/**
 * @file ZigZonParser.hpp
 * @brief Inert Zig Object Notation (`build.zig.zon`) tokenizer and parser (zero subprocesses).
 */

#include "ExternalToolchainTypes.hpp"

#include <QString>

namespace gridlock::core {

/// @brief Parses raw `build.zig.zon` text into `ZigZonInfo` without invoking `zig`.
[[nodiscard]] ZigZonInfo parseZigZonDocument(const QString& text, const QString& zonPath = QString());

}  // namespace gridlock::core
