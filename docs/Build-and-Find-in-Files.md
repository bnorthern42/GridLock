# Build, Code Diagnostics and Find in Files

GridLock groups **Build**, **Code Diagnostics**, **Find in Files**, and **Program Output** under their own dedicated **`Build`** vertical category icon on the bottom dock rail (`#BottomConsoleTabs`), keeping compiler, LSP, and workspace search workflows cleanly separated from the **`Debug`** bottom rail group (`GDB Console`, `Memory View`, `Evaluator`). Neither workflow hijacks the interactive **`Terminal`** tab or spawns detached floating docks.

---

## Live LSP Code Diagnostics Dock (`Quick Fix` & `Fix All`)

The editor gutter stays dedicated exclusively to debugging and code structure (breakpoints, tracepoints, execution arrow, rank pills, line numbers, code folds, and optional Git Blame), while all live `clangd` (C/C++) and `fortls` (Fortran) diagnostics aggregate into the bottom **`Code Diagnostics`** tab and clickable status-bar `Errors / Warnings` counter pill:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/code_diagnostics_bottom_dock-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/code_diagnostics_bottom_dock-light.png">
  <img alt="Dedicated Build bottom rail category showing Code Diagnostics dock with severity filter pills, clickable Quick Fix row buttons, Fix All toolbar button, and status-bar counter pill" src="screenshots/code_diagnostics_bottom_dock-dark.png">
</picture>

* **Severity Filter Pills & Instant Search:** Filter across **`All`**, **`Errors`**, **`Warnings`**, and **`Info/Hints`**, or type in the search bar to filter by diagnostic message text or file path (diagnostic codes are not matched by the text filter).
* **Real Clickable `Quick Fix` Row Buttons & `Fix All`:** Diagnostic rows with available LSP quick fixes expose an inline **`Quick Fix`** button in the rightmost column. The toolbar **`Fix All`** button applies preferred quick fixes matching the current severity and text filters in bottom-to-top order, flushes `textDocument/didChange` per modified file, and reports applied and skipped counts. Open buffers each get their own undo group (not a single workspace-wide undo transaction), closed files are updated on disk without an editor undo group, and diagnostics with unavailable or failed edits are skipped, so review the reported counts and changed files afterward.

---

## Unified Build Tab & Side-by-Side Splitter

All build triggers in GridLock-toolbar **`Build`** (`Ctrl+B`), the toolbar **Build** dropdown menu, **`Tools -> Build Target / Clean Target / Rebuild Target / Reconfigure Build Directory`**, and pre-launch compilation when clicking **`Run`**-route exclusively into the **`Build`** tab inside `#BottomConsoleTabs`.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/build_diagnostics_splitter-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/build_diagnostics_splitter-light.png">
  <img alt="Unified Build tab showing side-by-side diagnostics table, raw compiler log, and active checked filter toggles" src="screenshots/build_diagnostics_splitter-dark.png">
</picture>

### Key Capabilities

* **Auto-Detected Build Systems & Profiles:** Detects `Meson` (`meson.build`), `CMake` (`CMakeLists.txt`), `Make` (`Makefile` / `GNUmakefile`), standalone MPI/C/C++/Fortran targets (`mpicxx -g -O0`, `mpicc -g -O0`, `mpifort -g -O0 -fopenmp`), and standalone x86 (`x86_64`/`i386`) or ARM (`AArch64`/`ARM`) **Assembly** files (`.s`, `.S`, `.asm`) with quick profile switching (`Debug`, `Release`, `RelWithDebInfo`, `Sanitize`):
  * Single-file `.s`, `.S`, and `.asm` sources compile automatically with `gcc`/`clang -g -no-pie` (passing `-x assembler-with-cpp` for `.asm`), automatically append `-nostartfiles` when `_start` is defined without `main`, and switch to `mpicc -g` when `MPI_Init` is referenced.
  * GNU `as`, GCC, and Clang assembler `file.s:42: Error: ...` and `file.s:42: Warning: ...` lines parse directly into clickable diagnostics rows and editor gutter squiggles.
* **Dynamic Side-by-Side Splitter:** Displays structured compiler diagnostics (`Severity`, `File`, `Line`, `Message`) on the left and live monospace raw build output on the right:
  * During clean builds, the raw log expands automatically.
  * When errors or warnings are parsed, the splitter snaps to a **55% / 45%** split and updates the tab badge (`Build (N)`).
  * Manual splitter drags are preserved for the session.
* **Highlighted Checked Filter Pills:** Toggle **`Errors (N)`**, **`Warnings (N)`**, **`All`**, and **`Raw Log`** with theme-aware active states across all dark and light themes, or narrow diagnostics further with the inline text filter.
* **Source Navigation & Squiggles:** Double-clicking any diagnostic row jumps straight to the file, line, and column in `SourceCodeView` alongside inline diagnostic squiggles.
* **Toolbar Build Dropdown:** Click the dropdown arrow next to **`Build`** on the main toolbar for one-click access to **`Build Target (Ctrl+B)`**, **`Clean Target`**, **`Rebuild Target`**, and **`Reconfigure Build Directory`**.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/build_menu-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/build_menu-light.png">
  <img alt="Toolbar Build split-button menu open above the unified Build tab" src="screenshots/build_menu-dark.png">
</picture>

---

## Workspace Find & Replace (`Find in Files`)

**`Find in Files`** lives natively inside `#BottomConsoleTabs` alongside `Build`, `Program Output`, `GDB Console`, `Memory View`, and `Evaluator`.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/find_in_files_bottom_tab-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/find_in_files_bottom_tab-light.png">
  <img alt="Find in Files tab inside the unified bottom panel with grouped matches, Replace input, and active Aa toggle" src="screenshots/find_in_files_bottom_tab-dark.png">
</picture>

### Opening Find in Files

* **Keyboard Shortcuts:** Press **`Ctrl+Shift+F`** to focus the Find query input, or **`Ctrl+Shift+H`** to focus the Replace input.
* **Menu:** Choose **`Edit -> Find in Files...`** or **`Edit -> Replace in Files...`**.
* **1-Click Search Everywhere Handoff:** Inside **Search Everywhere** (`Double Shift` / `Ctrl+P` / `Ctrl+Shift+P`), switch to `Text` mode and click **`Open in Find in Files (Ctrl+Shift+H)`** (or press **`Alt+Enter`**) to transfer your query and `Aa` / `W` / `.*` flags straight into the bottom `Find in Files` tab.

### Search & Safe Atomic Replacement

* **Match Flags & Globs:** Toggle case sensitivity (**`Aa`**), whole word (**`W`**), and regular expressions (**`.*`**), and scope scans with include/exclude glob patterns (for example `*.cpp, *.hpp` and `!build/*, !*.min.js`).
* **Selective or Bulk Replacement:** Check or uncheck individual files or match lines in the results tree, then click **`Replace Checked`** or **`Replace All`**. Replacements write atomically via `QSaveFile`, synchronize any open editor buffers automatically, and enforce PCRE2 match/depth limits and timeouts to prevent catastrophic regex backtracking.

---

## Fortran & HPC Compiler Profiles (`gfortran`, `ifx`, `nvfortran`, Cray `ftn`)

GridLock recognizes legacy fixed-form (`.f`, `.for`, `.f77`) and modern free-form (`.f90`, `.f95`, `.f03`, `.f08`) Fortran sources alongside `mpif90`/`mpifort` wrappers and synthesizes toolchain-specific flags for **Debug**, **Release**, and **FP-Trap** presets:

* **`gfortran` / `mpif90`:** Debug (`-g -O0 -fcheck=all -fbacktrace`), Release (`-O3`), FP-Trap (`-g -O0 -ffpe-trap=invalid,zero,overflow -fbacktrace`).
* **Intel `ifx` / `ifort`:** Debug (`-g -O0 -check all -traceback`), Release (`-O3`), FP-Trap (`-g -O0 -fpe0 -traceback`).
* **NVIDIA `nvfortran`:** Debug (`-g -O0 -Mbounds -traceback`), Release (`-O3`), FP-Trap (`-g -O0 -Ktrap=inv,divz,ovf -traceback`).
* **Cray `ftn`:** Debug (`-g -O0 -eD`), Release (`-O3`), FP-Trap (`-g -O0 -K trap=fp`).

`CompilerDiagnosticParser` (`src/core/project/CompilerDiagnosticParser.cpp`) strips ANSI CSI/SGR color codes, supports `flush()` for unterminated trailing output lines, parses GNU/Clang/LLD linker errors with O(1) deduplication, and parses multi-line `gfortran` diagnostics (`file.f90:42:15:` + caret ruler), Intel `ifx`/`ifort` (`file.f90(42): error #6404:`), and NVIDIA `nvfortran` (`NVFORTRAN-S-0038-... (file.f90: 42)`) into clickable squiggles. When **`fortls`** is installed on `PATH`, GridLock automatically spawns it for Fortran workspaces (honoring `.fortls` / `.fortls.json`) to provide diagnostics, Go to Definition (`F12`), Hover, Document Symbols, and Autocomplete, falling back gracefully to local symbol/definition analysis when `fortls` is absent.

---

## Secondary Language Toolchains (Rust, Odin, Zig)

GridLock's primary development and CI focus remains C, C++, Fortran, and Assembly for HPC workloads. Rust, Odin, and Zig are supported as secondary compiled languages with pure-C++ AST refactorings, project detection, and optional trust-gated LSP integration (`rust-analyzer`, `ols`, `zls`).

| Language | Support Tier | Verified Compiler / CLI | Verified LSP / Formatter | Stability & CI Note | Verified Date (UTC) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Rust** | Secondary (Assumed working) | `rustc 1.100.1 (20ddd0171 2026-11-25)`, `cargo 1.100.1 (3acc79c0c 2026-11-05)` | `rust-analyzer 1.100.1`; `rustfmt`: not tested (not installed) | Stable 1.x toolchain (`rustfmt --edition` matters when formatting). Live `rustc`/`cargo`/`rustfmt`/`rust-analyzer` subprocess checks are opt-in locally (`GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1`) rather than gating CI to avoid runner-image drift. | `2026-12-26` |
| **Odin** | Secondary (Pre-1.0, assumed working) | `odin version dev-2026-12` | `ols` `dev-2026-12-25-78304a15`; `odinfmt` (installed alongside `ols`, no `--version` CLI flag) | Pre-1.0 language: breaking syntax, stdlib, CLI flag, or LSP changes can occur across minor/dev releases. Only the recorded baseline versions are verified; live compiler/LSP smoke checks are intentionally excluded from GitHub Actions CI. | `2026-12-26` |
| **Zig** | Secondary (Pre-1.0, assumed working) | `zig 0.16.0` | `zls 0.16.1` (`zig fmt` bundled with `zig 0.16.0`) | Pre-1.0 language: breaking syntax, stdlib, CLI flag, or LSP changes can occur across minor/dev releases. Only the recorded baseline versions are verified; live compiler/LSP smoke checks are intentionally excluded from GitHub Actions CI. | `2026-12-26` |

> [!NOTE]
> **Debian/Ubuntu `odin` package caveat:** Debian's `odin` `apt` package is unrelated medical imaging software (Object-Oriented Development Interface for NMR), not the Odin programming language. Install the Odin compiler from its official upstream release channel if you want to run local Odin checks.

### Running Opt-In Local External-Toolchain Tests

Pure C++ lexer, parser, AST refactoring, build-detector, and mock-LSP unit tests always run in GitHub Actions CI without external compilers. Live subprocess checks against installed `rustc`, `cargo`, `odin`, and `zig` binaries are disabled by default and enabled locally with `GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1`:

```bash
# Bazel: run live Rust/Odin/Zig compiler verification locally
LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen bazel test --test_output=errors \
  --test_env=GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 \
  //:test_rust_refactor_engine //:test_zig_refactor_engine \
  //:test_odin_refactor_engine //:polyglot_builds_tests

# CMake / CTest: run live Rust/Odin/Zig compiler verification locally
GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 QT_QPA_PLATFORM=offscreen \
  ctest --test-dir build-cmake \
  -R '^(test_rust_refactor_engine|test_zig_refactor_engine|test_odin_refactor_engine|polyglot_builds_tests)$' \
  --output-on-failure
```

## See Also

* [User Manual: UI and Debugging](User-Manual-UI-and-Debugging)
* [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference)
* [Configuration and Customization](Configuration-and-Customization)
