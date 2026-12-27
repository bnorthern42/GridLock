# Core Utilities (`src/core/utils/`)

Standalone infrastructure utilities for CLI argument parsing, logging, crash recovery, security guardrails, Search Everywhere fuzzy ranking, workspace search/replace, DWARF path remapping, VCS branch probing, and bounded JSON-RPC framing.

## Contents

- `CliParser.hpp`, `CliParser.cpp`:
  - Defines `CliOptions` and `CliParser`, wrapping `QCommandLineParser` for `--test-mode`, `--tutorial-mode`, `--verbose`, `--headless`, `--attach`, `--remote`, `--core`, and `--snapshot <file>`, plus `shouldEnableOffscreenPlatform()` prior to `QApplication` initialization.
- `GridlockLog.hpp`, `ErrorLog.hpp`:
  - Atomic threshold-filtered terminal logging (`LogLevel`, `glLogError`, `glLogWarn`, `glLogInfo`, `glLogTrace`) backed by vendored `bnorthern42/Kitpp` (`ErrorLog.hpp` is a compatibility forwarding header).
- `SafeFileLoader.hpp`, `SafeFileLoader.cpp`:
  - Non-blocking, TOCTOU-hardened POSIX file inspection (`SafeFileStatus`, `SafeFileLoadOptions`), configurable text-buffer ceiling, NUL-byte binary detection, strict UTF-8 decoding, and atomic `QSaveFile` checked saves refusing silent lossy `U+FFFD` overwrites.
- `BufferRecoveryJournal.hpp`, `BufferRecoveryJournal.cpp`:
  - Atomic `0600` per-buffer unsaved-edit crash-recovery journal (`BufferRecoveryEntry`) under `AppLocalDataLocation/recovery/` plus defensive Qt layout blob and `compile_commands.json` (`CompileCommandEntry`) validators.
- `WorkspaceSecurityGuard.hpp`, `WorkspaceSecurityGuard.cpp`:
  - POSIX single-quote shell escaping (`shellQuotePosix`), Trojan Source (CVE-2021-42574) Unicode bidi override/isolate detection (`BidiControlMatch`), and ANSI CSI/OSC/DCS/BEL escape stripping (`sanitizeProcessOutput`).
- `SearchEverywhereEngine.hpp`, `SearchEverywhereEngine.cpp`:
  - Defines `SearchScope`, `FindFocusTarget`, `SearchMatchOptions`, `IndexedSymbol`, `TextSearchHit`, and `IndexedFile`; implements CamelCase/`snake_case`/path fuzzy scoring, workspace file scanning (including `BuildSystemRegistry` manifests and ABI v2.2 `PluginLanguageMetadataStore` extensions/badges), capped text grep, and preview snippet extraction.
- `WorkspaceReplaceEngine.hpp`, `WorkspaceReplaceEngine.cpp`:
  - Cancellable multi-file search and atomic `QSaveFile` replacement engine (`WorkspaceReplaceMatch`, `WorkspaceReplaceFileResult`) with glob filtering, binary exclusion, regex capture expansion, and dry-run previews.
- `WorkspaceGitBranchProbe.hpp`, `WorkspaceGitBranchProbe.cpp`:
  - Lightweight, non-blocking multi-VCS workspace status probe (`GitBranchSnapshot`) for the bottom status bar supporting Git, Jujutsu, Mercurial, Perforce, Subversion, Sapling, Fossil, Pijul, Plastic SCM, and Darcs.
- `SourceCodeFoldEngine.hpp`, `SourceCodeFoldEngine.cpp`:
  - Non-GUI C/C++ and Fortran structural, preprocessor, and comment code-folding range parser (`FoldLanguage`, `FoldRegionKind`, `FoldRegion`).
- `SourceFileDialogFilters.hpp`, `SourceFileDialogFilters.cpp`:
  - Shared `QFileDialog` filter builder (`SourceFilterGroup`, `SourceFileDialogFilters`) aggregating built-in language groups, build/config/script files, dynamic ABI v2.2 `PluginLanguageMetadataStore` entries, and `All Files (*)`.
- `SourcePathMapper.hpp`, `SourcePathMapper.cpp`:
  - DWARF build-time to local source-path remapping and GDB/MI `-gdb-set substitute-path` command synthesis (`SourcePathMapper`).
- `JsonRpcFramer.hpp`:
  - Bounded `Content-Length` JSON-RPC stream framer (`JsonRpcFramer`, `FeedResult`) shared by `src/core/lsp/` and `src/core/hpc/dap/`.
- `RankOutputRingBuffer.hpp`:
  - Thread-safe bounded per-rank stdout/stderr/MI ring buffer (`RankOutputRingBuffer`) with lock-free cancellation backpressure for large MPI rank output bursts.

## Expected Behavior & Invariants

- **Bounded Indexing**:
  - `SearchEverywhereEngine` enforces file count, binary exclusion, and result caps to keep Search Everywhere interactive.
- **Pre-`QApplication` Purity**:
  - `CliParser` remains free of `QtWidgets` so `src/main.cpp` resolves headless QPA flags before instantiating `QApplication`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:cliparser_tests //:lsp_tests //:tier1_leaf_modules_tests //:calculator_engine_tests //:caliper_preset_tests //:filesystem_resilience_tests //:workspace_security_tests //:state_recovery_tests //:workspace_replace_tests //:source_path_mapper_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(cliparser_tests|lsp_tests|tier1_leaf_modules_tests|filesystem_resilience_tests|workspace_security_tests|source_path_mapper_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir cliparser_tests lsp_tests tier1_leaf_modules_tests filesystem_resilience_tests workspace_security_tests source_path_mapper_tests --print-errorlogs`
