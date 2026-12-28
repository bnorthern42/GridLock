# Core Text Utilities (`src/core/text/`)

Shared linear-time text processing utilities consumed by build diagnostics, GDB output consoles, and parsers (`gridlock::core::text`).

## Contents

- `AnsiColorParser.hpp`, `AnsiColorParser.cpp`: Linear-time (`O(N)`) ANSI SGR escape parser (`parseAnsiRuns`), full CSI/OSC/DCS/C0 escape stripper (`stripAnsi`), SGR-preserving sanitizer (`sanitizePreservingAnsiSgr`), WCAG contrast adjustment (`ensureContrastOnBackground`), and `ThemeManager`-aware `QTextCharFormat` insertion (`appendAnsiFormattedText`) via `QTextCursor::insertText` (never HTML).
