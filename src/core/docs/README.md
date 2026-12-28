# Documentation Providers (`src/core/docs/`)

Offline-first command documentation helpers shared by GridLock's Reference Manual viewer and Preferences.

## Contents

- `TldrProvider.hpp`, `TldrProvider.cpp`: Safe command validation (`validateAndNormalizeCommand`), local XDG/client cache discovery (`lookupCachedPage`), async local `tldr` CLI fallback via `IProcessRunner::runAsync()` (`lookupAsync`, zero shell interpolation, `NO_COLOR=1`), CommonMark & plain-text `tldr` parser honoring `{{placeholder}}` nested braces and `\{\{`/`\}\}` escapes, and strictly HTML-escaped theme-aware rendering (`renderTldrPageHtml`, `renderTldrNotFoundHtml`).
