# Core Utilities (`src/core/utils/`)

Standalone infrastructure utilities for CLI argument parsing, Search Everywhere fuzzy ranking, and bounded JSON-RPC framing.

## Contents

- `CliParser.hpp`, `CliParser.cpp`:
  - Defines `CliOptions` and `CliParser`, wrapping `QCommandLineParser` for `--test-mode`, `--tutorial-mode`, `--verbose`, `--headless`, and `--snapshot <file>`.
  - Exposes `shouldEnableOffscreenPlatform()` prior to `QApplication` initialization (`tests/core/test_cliparser.cpp`).
- `SafeFileLoader.hpp`, `SafeFileLoader.cpp`:
  - Non-blocking, TOCTOU-hardened POSIX file inspection (`lstat`/`stat`/`fstat` regular-file verification rejecting FIFOs, `/dev/zero`, sockets, and circular/broken symlinks before opening), configurable text-buffer ceiling (default `32 MiB`), NUL-byte binary detection, strict stateless UTF-8 decoding (`hasInvalidUtf8` / `hasBom`), and atomic `QSaveFile` checked writes refusing silent lossy `U+FFFD` overwrites (`tests/core/test_filesystem_resilience.cpp`).
- `BufferRecoveryJournal.hpp`, `BufferRecoveryJournal.cpp`:
  - Atomic `0600` per-buffer unsaved-edit crash-recovery journal under `AppLocalDataLocation/recovery/` keyed by SHA-256 of workspace + canonical path, clean/unclean session markers, plus defensive `State_v9` Qt layout blob validation and `compile_commands.json` parsing (`tests/core/test_state_recovery.cpp`).
- `WorkspaceSecurityGuard.hpp`, `WorkspaceSecurityGuard.cpp`:
  - POSIX single-quote shell escaping (`shellQuotePosix`) neutralizing `$(...)`/backtick/metacharacter expansion; Trojan Source (CVE-2021-42574) Unicode bidi override/isolate detection (`detectBidiControls`); and ANSI CSI/OSC/DCS/BEL escape stripping (`sanitizeProcessOutput`) for `BuildDiagnosticsDockWidget` and `Program Output` (`tests/core/test_workspace_security.cpp`).
- `SearchEverywhereEngine.hpp`, `SearchEverywhereEngine.cpp`:
  - Defines `SearchScope`, `IndexedSymbol`, `TextSearchHit`, and `IndexedFile`.
  - Implements deterministic CamelCase, `snake_case`, and path-segment fuzzy scoring.
  - Caches workspace file/symbol indices, performs fast capped text grep, and extracts context-window source snippets.
- `WorkspaceReplaceEngine.hpp`, `WorkspaceReplaceEngine.cpp`:
  - Cancellable multi-file search and atomic `QSaveFile` replacement engine with comma-separated include/exclude glob filtering (`!build/*`), NUL-byte binary exclusion, whole-word (`\b`) and regex capture-group (`$1`/`\1`) expansion, and non-mutating dry-run previews (`tests/core/test_workspace_replace.cpp`).
- `WorkspaceGitBranchProbe.hpp`, `WorkspaceGitBranchProbe.cpp`:
  - Lightweight, non-blocking workspace VCS branch probe supporting Git (`.git` dirs and `gitdir:` worktree/submodule files), Jujutsu (`.jj`), Mercurial (`.hg`), Perforce (`.p4config`), Subversion (`.svn`), Sapling (`.sl`), Fossil (`.fslckout`/`_FOSSIL_`), Pijul (`.pijul`), Plastic SCM (`.plastic`), and Darcs (`_darcs`), with `QFileSystemWatcher` live updates, Preferences enable/disable toggle, and optional custom VCS CLI path (`tests/core/test_cliparser.cpp`).
- `JsonRpcFramer.hpp`:
  - Bounded `Content-Length` JSON-RPC message framing shared by `src/core/lsp/ClangdLspClient` and `src/core/hpc/dap/DapCoordinator`.
- `RankOutputRingBuffer.hpp`:
  - Thread-safe bounded per-rank stdout/stderr/MI ring buffer (`kDefaultMaxLinesPerRank = 2000`) with lock-free cancellation backpressure for 256-rank output bursts (`tests/hpc/test_adversarial_parsers.cpp`).
- Related domain subdirectories:
  - Native ELF64 inspection lives in `src/core/binary/` (`ElfBinaryInspector.{hpp,cpp}`, `ElfBinaryParser.cpp`).
  - `clangd` LSP client lives in `src/core/lsp/` (`ClangdLspClient.{hpp,cpp}`, `ClangdLspNavigation.cpp`, `ClangdLspScopeAnalyzer.hpp`, `ClangdLspTextHelpers.hpp`).

## Expected Behavior & Invariants

- **Bounded Indexing**:
  - `SearchEverywhereEngine` enforces file count, binary exclusion, and result caps to keep Search Everywhere interactive.
- **Translation Unit Line Budget**:
  - Keep all `src/core/utils/` C++ source and header files strictly under `800` lines (`agent.md`).

## Maintainer & Agent Notes

- Keep `CliParser` completely free of `QtWidgets` so `src/main.cpp` resolves headless QPA flags before instantiating `QApplication`.
- Keep all Search Everywhere fuzzy scoring, workspace file walking, and grep caps inside `SearchEverywhereEngine` rather than inside `CommandPaletteDialog.cpp`.
- Route all LSP/DAP transport framing through `JsonRpcFramer` (`src/core/utils/JsonRpcFramer.hpp`).
- Update this `README.md` and `meson.build` whenever adding or splitting utility units.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:lsp_tests //:tier1_leaf_modules_tests //:calculator_engine_tests //:caliper_preset_tests //:filesystem_resilience_tests //:workspace_security_tests //:state_recovery_tests //:workspace_replace_tests --test_output=errors` (`cliparser_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(cliparser_tests|lsp_tests|tier1_leaf_modules_tests|filesystem_resilience_tests|workspace_security_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir cliparser_tests lsp_tests tier1_leaf_modules_tests filesystem_resilience_tests workspace_security_tests --print-errorlogs`
