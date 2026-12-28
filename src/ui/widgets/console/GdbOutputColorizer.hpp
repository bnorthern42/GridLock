/**
 * @file GdbOutputColorizer.hpp
 * @brief Linear-time ANSI SGR + semantic GDB console line colorizer using ThemeManager tokens and QTextCharFormat.
 */

#pragma once

#include <QStringView>
#include <QTextCharFormat>

#include "../../../core/managers/ThemeManager.hpp"

class QTextCursor;

namespace gridlock::ui {

/// @brief Inserts GDB console text into @p cursor using `QTextCursor::insertText` (never HTML).
///        When @p colorize is true, renders ANSI SGR runs and layers semantic highlighting for prompts,
///        hex addresses, stack frame headers, breakpoints/watchpoints, `$N =` values, quoted strings,
///        warnings, and errors using @p pal. When @p colorize is false, strips all ANSI escapes cleanly.
void appendColorizedGdbText(QTextCursor& cursor,
                            QStringView text,
                            bool colorize,
                            bool isErrorLine,
                            const core::managers::ThemeManager::ThemePalette& pal,
                            const QTextCharFormat& baseFormat = {});

}  // namespace gridlock::ui
