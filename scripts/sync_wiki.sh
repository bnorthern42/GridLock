#!/usr/bin/env bash
set -euo pipefail

WIKI_DIR="${1:-/tmp/gridlock-wiki}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
DOCS_DIR="${ROOT_DIR}/docs"

REPO_SLUG="${GITHUB_REPOSITORY:-}"
if [[ -z "${REPO_SLUG}" ]]; then
    ORIGIN_URL="$(git -C "${ROOT_DIR}" remote get-url origin 2>/dev/null || true)"
    REPO_SLUG="$(echo "${ORIGIN_URL}" | sed -E 's#^(git@github\.com:|https?://github\.com/)##; s#\.git$##')"
fi
REPO_SLUG="${REPO_SLUG:-bnorthern42/GridLock}"

VERSION="$(grep -m1 -E "^[[:space:]]*version[[:space:]]*:" "${ROOT_DIR}/meson.build" | sed -E "s/.*'([^']+)'.*/\1/")"
VERSION="${VERSION:-0.18.1}"

mkdir -p "${WIKI_DIR}/screenshots"

# Remove stale top-level Wiki Markdown pages before regenerating so deleted/renamed docs do not linger.
rm -f "${WIKI_DIR}"/*.md

# Copy screenshots into Wiki screenshots/ directory.
if [[ -d "${DOCS_DIR}/screenshots" ]]; then
    cp -f "${DOCS_DIR}/screenshots/"*.png "${WIKI_DIR}/screenshots/" 2>/dev/null || true
fi

# Map source Markdown paths (relative to docs/) to flat GitHub Wiki page names.
# Include every top-level docs/*.md file dynamically.
declare -A PAGE_MAP=()
for md_path in "${DOCS_DIR}"/*.md; do
    [[ -f "${md_path}" ]] || continue
    base_name="$(basename "${md_path}")"
    PAGE_MAP["${base_name}"]="${base_name%.md}"
done

# Map nested docs/reference/*.md guides to flat GitHub Wiki pages.
[[ -f "${DOCS_DIR}/reference/README.md" ]]     && PAGE_MAP["reference/README.md"]="Reference-Manuals-Index"
[[ -f "${DOCS_DIR}/reference/CPP.md" ]]        && PAGE_MAP["reference/CPP.md"]="CPP-Reference"
[[ -f "${DOCS_DIR}/reference/C.md" ]]          && PAGE_MAP["reference/C.md"]="C-Reference"
[[ -f "${DOCS_DIR}/reference/Fortran.md" ]]    && PAGE_MAP["reference/Fortran.md"]="Fortran-Reference"
[[ -f "${DOCS_DIR}/reference/GDB.md" ]]        && PAGE_MAP["reference/GDB.md"]="GDB-Reference"
[[ -f "${DOCS_DIR}/reference/MPI.md" ]]        && PAGE_MAP["reference/MPI.md"]="MPI-Reference"
[[ -f "${DOCS_DIR}/reference/OpenMP.md" ]]     && PAGE_MAP["reference/OpenMP.md"]="OpenMP-Reference"
[[ -f "${DOCS_DIR}/reference/Pthreads.md" ]]   && PAGE_MAP["reference/Pthreads.md"]="Pthreads-Reference"
[[ -f "${DOCS_DIR}/reference/Slurm.md" ]]      && PAGE_MAP["reference/Slurm.md"]="Slurm-Reference"
[[ -f "${DOCS_DIR}/reference/ASM-x86_64.md" ]] && PAGE_MAP["reference/ASM-x86_64.md"]="x86-64-Assembly-Reference"
[[ -f "${DOCS_DIR}/reference/ASM-ARMv8.md" ]]  && PAGE_MAP["reference/ASM-ARMv8.md"]="ARMv8-Assembly-Reference"
[[ -f "${DOCS_DIR}/audits/Stability-Audit-v0.10.0.md" ]] && PAGE_MAP["audits/Stability-Audit-v0.10.0.md"]="Stability-Audit-v0.10.0"

rewrite_markdown_links() {
    local src_rel="$1"
    local src_file="${DOCS_DIR}/${src_rel}"
    local dst_file="$2"

    cp -f "${src_file}" "${dst_file}"

    # Normalize screenshot paths (both Markdown `(...)` and HTML `src=`/`srcset=`) to flat `screenshots/<file>.png` inside Wiki.
    sed -i -E 's|\((\.\./)+screenshots/|(|g; s|\(\./screenshots/|(screenshots/|g; s|\(docs/screenshots/|(screenshots/|g' "${dst_file}"
    sed -i -E 's|(srcset=\")(\.\./)+screenshots/|\1screenshots/|g; s|(src=\")(\.\./)+screenshots/|\1screenshots/|g' "${dst_file}"
    sed -i -E 's|\(([A-Za-z0-9_.-]+\.png)\)|(screenshots/\1)|g' "${dst_file}"

    # Rewrite nested docs/plugins/* and docs/reference/README.md links first before generic basename matching.
    sed -i -E 's|\((docs/)?plugins/README\.md(#[^)]*)?\)|(Plugin-API-Hub\2)|g' "${dst_file}"
    sed -i -E 's|\((docs/)?plugins/C99-API\.md(#[^)]*)?\)|(Plugin-C99-ABI\2)|g' "${dst_file}"
    sed -i -E 's|\((docs/)?plugins/CPP23-API\.md(#[^)]*)?\)|(Plugin-CPP23-API\2)|g' "${dst_file}"
    sed -i -E 's|\((docs/)?plugins/Lua-API\.md(#[^)]*)?\)|(Plugin-Lua-API\2)|g' "${dst_file}"
    sed -i -E 's|\((docs/)?reference/README\.md(#[^)]*)?\)|(Reference-Manuals-Index\2)|g' "${dst_file}"
    if [[ "${src_rel}" == reference/* ]]; then
        sed -i -E 's|\((\./)?README\.md(#[^)]*)?\)|(Reference-Manuals-Index\2)|g' "${dst_file}"
    elif [[ "${src_rel}" == plugins/* ]]; then
        sed -i -E 's|\((\./)?README\.md(#[^)]*)?\)|(Plugin-API-Hub\2)|g' "${dst_file}"
    fi

    # Rewrite cross-links to flat GitHub Wiki page names (without .md).
    for key in "${!PAGE_MAP[@]}"; do
        local wiki_page="${PAGE_MAP[${key}]}"
        local base_name
        base_name="$(basename "${key}")"

        sed -i -E "s|\((docs/)?${key}(#[^)]*)?\)|(${wiki_page}\2)|g" "${dst_file}"
        if [[ "${base_name}" != "README.md" ]]; then
            sed -i -E "s|\((\.\./)*(\./)?([A-Za-z0-9_/-]+/)?${base_name}(#[^)]*)?\)|(${wiki_page}\4)|g" "${dst_file}"
        fi
    done

    # Strip .md from any remaining internal relative Markdown links outside fenced code blocks.
    python3 - "${dst_file}" << 'PYEOF'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
link_re = re.compile(r'\]\(([^)\s]+)\)')
out = []
in_fence = False
for line in p.read_text(encoding="utf-8").splitlines(keepends=True):
    if line.lstrip().startswith(("```", "~~~")):
        in_fence = not in_fence
        out.append(line)
        continue
    if in_fence:
        out.append(line)
        continue
    def _repl(m):
        tgt = m.group(1)
        if tgt.startswith(("http://", "https://", "mailto:", "#", "../")):
            return m.group(0)
        if ".md" in tgt:
            base, _, anc = tgt.partition("#")
            if base.endswith(".md") and "/" not in base:
                return f"]({base[:-3]}{('#' + anc) if anc else ''})"
        return m.group(0)
    out.append(link_re.sub(_repl, line))
p.write_text("".join(out), encoding="utf-8")
PYEOF

    # Rewrite links to root Roadmap doc to the Wiki Roadmap page.
    sed -i -E 's|\((\.\./)*[Rr][Oo][Aa][Dd][Mm][Aa][Pp]\.md(#[^)]*)?\)|(Roadmap\2)|g' "${dst_file}"

    # Rewrite relative repository source/example/script/test/tutorial links to GitHub blob URLs.
    sed -i -E "s#\((\.\./)+(include|examples|scripts|tests|tutorial)/([^)]+)\)#(https://github.com/${REPO_SLUG}/blob/master/\2/\3)#g" "${dst_file}"
}

for src_rel in "${!PAGE_MAP[@]}"; do
    if [[ -f "${DOCS_DIR}/${src_rel}" ]]; then
        wiki_name="${PAGE_MAP[${src_rel}]}"
        rewrite_markdown_links "${src_rel}" "${WIKI_DIR}/${wiki_name}.md"
    else
        echo "ERROR: Expected documentation file missing: ${DOCS_DIR}/${src_rel}" >&2
        exit 1
    fi
done

cat > "${WIKI_DIR}/Home.md" << 'EOF'
# GridLock Documentation Wiki (`v__GRIDLOCK_VERSION__`)

Welcome to the **GridLock** documentation wiki, organized by reader goal and synchronized automatically from `docs/` on `master`.

![GridLock Workspace Overview](screenshots/workspace_overview.png)

## Getting Started & Tutorials

- [Installation and Building](Installation-and-Building): Linux dependencies (Arch, Ubuntu/Debian, Fedora), standalone AppImages and `.deb` packages on Wayland and X11, Bazel / CMake / Meson builds, and CLI flags.
- [Quickstart and Workflows](Quickstart-and-Workflows): Launching local MPI jobs, attaching to running MPI processes (`Ctrl+Alt+P`), debugging `qemu-user` and `gdbserver` targets, and importing `#SBATCH` scripts.
- [Tutorials Walkthrough](Tutorials-Walkthrough): Step-by-step C++ MPI debugging exercises for all 8 showcase programs and 5 auxiliary demos in `tutorial/`.
- [Hybrid MPI + OpenMP Fortran Tutorial](Tutorial-Fortran-OpenMP): Compiling Fortran 90/2008 + OpenMP + MPI with DWARF symbols, navigating ranks and OpenMP threads, `scheduler-locking`, 1-based slices, and diagnosing barrier stalls.

## Debugging Workflows (How-To Guides)

- [User Manual: UI and Debugging](User-Manual-UI-and-Debugging): Perspectives (`Alt+1..3`, `Alt+8`), native `PieceTable` + Tree-sitter editor, Search Everywhere, execution controls, symbolic/logpoint breakpoints, signals/catchpoints (`Ctrl+Alt+S`), and checkpoints (`Ctrl+Alt+K`).
- [View Modes and Central Workspace Layout](View-Modes-and-Layout): Reference matrix for `SOURCE`, `SPLIT`, `CFG / ASM`, `DECOMPILER`, and `BINARY` modes, splitter ratio persistence, and automatic sourceless frame transitions.
- [Build Diagnostics and Find in Files](Build-and-Find-in-Files): Unified bottom `Build` diagnostics splitter (`Ctrl+B`) and atomic workspace `Find in Files` (`Ctrl+Shift+F` / `Ctrl+Shift+H`).
- [Server Rack View](Server-Rack-View): Triaging stalled multi-rank runs, filtering large rank counts, navigating active rank cards, and per-rank context actions.
- [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis): Diagnosing MPI deadlocks and collective mismatches, isolating stragglers with the STAT-style Merged Parallel Stack Tree, comparing divergent values across ranks, and managing OpenMP threads.
- [MPI Message Queue (`MPIR` / `mqs_`) Inspector](MPI-Message-Queue-Inspector): Inspecting Posted Receives, Pending Sends, Unexpected Messages, and the interactive 2D Rank-by-Rank Communication Matrix via OpenMPI/MPICH `mqs_` DLLs or PMPI.
- [MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay](MPI-RMA-and-Deterministic-Replay): Auditing MPI-3/4 RMA window epochs and replaying wildcard `MPI_ANY_SOURCE` schedules deterministically.
- [Hybrid MPI + OpenMP Debugging](Hybrid-MPI-OpenMP-Debugging): Correlating multi-rank MPI jobs with nested OpenMP teams, tasks, and `MPI_Init_thread` concurrency levels.
- [OpenMP Logical Region, Task & Barrier Inspector (OMPD)](OpenMP-OMPD-Inspector): Inspecting logical `Parallel Region -> Team -> OMP Thread` hierarchies via `libompd.so` (or GDB/LLDB fallback), tracing `omp task` creation backtraces, and collapsing runtime frames (`Hide OMP`).
- [LLNL Caliper Integration](Caliper-Integration): Profiling HPC runs with `CALI_CONFIG`, `.cali` capture, flamegraphs, timelines, and multi-run comparisons.
- [Caliper Example: Matrix Multiplication](Caliper-Matmul-Example): End-to-end instrumented matrix multiplication profiling walkthrough in GridLock.
- [Registers and SIMD Vector Inspection](Registers-and-SIMD-Inspection): Dynamic multi-architecture register discovery (`x86-64`, `AArch64`, `RISC-V`), expandable SIMD vector lanes (`f32`/`f64`/`i32`/`i64`/`hex`), per-lane step diffing, AVX-512 `k0`–`k7` opmask toggles, decoded `RFLAGS`/`MXCSR`/`NZCV`/`FPCR`/`fcsr` bitfields, typed `x/FMT` memory jumps, and hardware watchpoints.
- [Memory, Reverse Engineering, and Profiling](Memory-Reverse-Engineering-and-Profiling): Memory diffing and export, heap/smaps profiling, Programmer's Calculator (`Ctrl+Alt+C`), Array & Field Plotter (`Ctrl+Alt+G`), Pointer Graph, 2D CFG + Decompiler, and Registers.
- [Struct Layout, Cache-Line Inspector & Typed Memory Overlays](Struct-Layout-and-Cache-Line-Inspector): Inspecting DWARF byte offsets, padding holes, 64-byte cache-line straddles, greedy struct packing, and `(StructType*)0x...` overlays in Memory View.
- [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search): Offline Zeal/Dash `.docset` lookup, built-in MPI/x86-64/GDB cards, built-in `tldr` and live `man` pages, and multi-backend HPC package search (`spack`, `dnf`, `pacman`, `apt`, `zypper`, `eb`).

## Customization & Reference

- [Configuration and Customization](Configuration-and-Customization): Switching across 21 curated catalog themes (28 total built-ins), customizing the main toolbar, rebinding shortcuts and Which-Key sequences, and managing `config.toml` / `.gridlock/settings.toml`.
- [TOML Configuration Reference](TOML-Configuration-Reference): Complete schema and defaults for global `config.toml` (`[which_key]`, `[editor]`, `[treesitter]`, `[build]`), `state.toml`, and workspace TOML files.
- [Remote Target (`remote.toml`) Guide](Remote-TOML-Guide): Configuring SSH, `gdbserver`, and multi-rank remote debugging presets with `remote.toml`.
- [Global `init.lua` Configuration](Init-Lua): Scripted startup customization for themes, snippets, keymaps, and plugins in `~/.config/gridlock/init.lua`.
- [Custom GridLock Distributions](Custom-Distributions): Packaging and sharing portable GridLock configuration repositories.
- [CLI Batch Mode & MCP Server](CLI-and-Automation): Non-interactive `--batch` runs, `--mcp-stdio` / localhost SSE Model Context Protocol server, and complete CLI flag reference.
- [Vim Modal Editing](Vim-Modal-Editing): Opt-in `editor.vim_mode` (`gl.editor.vim_mode`), counted UTF-8 motions, composable operators, registers, AST-aware text objects (`if/af`, `ic/ac`, `il/al`), `.` dot-repeat, `q`/`@` macros, `Ctrl+V` Visual Block, `:` Ex commands, and Which-Key leader sequences.
- [Emacs Editing Mode](Emacs-Mode): Optional Emacs cursor navigation, mark/region selection, 32-entry kill ring, `C-x` Which-Key prefix chords, and Emacs chord protection.
- [Org-Mode Editing (Built-In)](Org-Mode): Built-in `.org` / `.org_archive` syntax highlighting with embedded `#+begin_src` highlighting, outline, folding, TODO cycling, checkboxes with progress cookies, UTF-8 pipe table alignment, safe links, and no-execution security defaults.
- [Snippets & Live Templates](Snippets): Human-editable `snippets.toml` templates with tab-stops, preview drawers, Which-Key chords, and multi-forge pack imports.
- [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference): Scannable lookup tables for stepping, Search Everywhere, floating tools, breakpoints, Org actions, Which-Key sequences, GDB console, and CFG navigation.
- [Preferences Reference](Preferences): Category-by-category visual reference for all 16 `Edit -> Preferences` (`Ctrl+,`) pages (including `Keybindings -> Which-Key`) plus `Open Config File...`.
- [Language, Runtime & Assembly Reference Index](Reference-Manuals-Index): Categorized hub for all ten systems language, parallel runtime, scheduler, debugger, and CPU ISA manuals.
- [C++ (C++17/20/23) Reference](CPP-Reference): Translation units, ODR, move semantics, RAII vs. `span`/`string_view`/`mdspan`, `concepts`, STL invalidation, atomics, UB/Sanitizers, and DWARF C++ debugging.
- [C (C11/17/23) Reference](C-Reference): Integer promotions, `<stdint.h>`, pointers/arrays & `restrict`, struct alignment/`offsetof` & C99 vtables, safe allocation/string idioms, `<stdatomic.h>`, and `fenv.h`/Valgrind/Memory View debugging.
- [Fortran (90-2018) Reference](Fortran-Reference): Free-form `module` units, `iso_fortran_env`, column-major layout & array descriptors/slicing, `intent` & `allocatable`, `do concurrent`/Coarrays/`mpi_f08`, `iso_c_binding`, and DWARF Fortran debugging.
- [GDB Reference & Cheat Sheet](GDB-Reference): Concise GDB command reference mapped to GridLock's UI and console workflows alongside official GNU GDB documentation.
- [MPI Reference](MPI-Reference): Distributed-memory MPI-3.1/4.0 execution model, communicators, point-to-point, collectives, RMA, and GridLock deadlock/queue diagnostics.
- [OpenMP Reference](OpenMP-Reference): Fork-join thread teams, worksharing, loop scheduling, data-sharing, reductions, task DAGs, and GridLock OMPD inspection.
- [POSIX Threads (Pthreads) Reference](Pthreads-Reference): Thread lifecycle, mutex hierarchy, condition variables, barriers, TLS, signal masks, and multi-threaded debugging.
- [Slurm Workload Manager Reference](Slurm-Reference): `#SBATCH` directives, `srun`/`sbatch`/`squeue`/`sacct`, job-step attachment, and HPC cluster debugging workflows.
- [x86-64 Assembly Reference](x86-64-Assembly-Reference): AT&T vs. Intel syntax, GPR aliasing, System V AMD64 ABI, AVX2/AVX-512, ELF64 sections, and `[Registers & ELF Symbols]` inspection.
- [ARMv8-A (AArch64) Assembly Reference](ARMv8-Assembly-Reference): A64 fixed-width ISA, AAPCS64 calling convention, `ldp`/`stp` & `adrp`, NEON/SVE, and native/QEMU debugging.
- [Screenshot Gallery](Gallery): Visual tour of GridLock's Debug/Binary/MPI perspectives, themes, 2D CFG + Heuristic Pseudo-C, Array Plotter, Pointer Graph, and Memory Profiler.
- [v0.18 Roadmap](Roadmap-v0.18): Archived milestone plan for `v0.18.0` and `v0.18.5`.
- [Engineering Roadmap](Roadmap): Completed `v__GRIDLOCK_VERSION__` deliverables and planned pre-`v1.0.0` target milestones.
- [UI & UX Audit](UI-Audit): Archived Qt6 UX and visual hierarchy audit snapshot.
- [Stability Audit](Stability-Audit): Archived stability and code-quality remediation record (plus [v0.10.0 Archive](Stability-Audit-v0.10.0)).

## Extending & Contributing (Architecture & Plugins)

- [Using Plugins in GridLock](Plugins): Installing `.so` plugins and `init.lua` scripts, `--config-dir` sandboxing, `plugins.toml` sync, and workspace `SHA-256` trust.
- [Plugin API v2.1 Hub](Plugin-API-Hub): Quick-decision matrix (Lua/LuaJIT vs. C99 vs. C++23), lifecycle diagram, `--verify-plugin` CI gate, and live Plugin Playground.
- [C99 ABI v2.1 Reference](Plugin-C99-ABI): Zero-core-linkage C99 vtable (`0x00020001u`), 9 modular sub-tables, `plugin.map` symbol hiding, and thread-safety guarantees.
- [C++23 Plugin Guide](Plugin-CPP23-API): Header-only `include/gridlock/plugin_cpp_helpers.hpp` over C99 ABI v2.1, `extern "C"` / `noexcept` exception firewalls, `std::expected` / RAII helpers, `domain_mesh_probe` walkthrough, and Meson/CMake recipes.
- [Lua / LuaJIT `gl.*` API Hub](Lua-API): Startup, sandbox/watchdog, `gl.api`/`gl.core`, plus focused guides for [Editor & Hooks](Lua-Editor-And-Hooks), [Debugger & MPI](Lua-Debugger-Api), [UI, Panels & Colors](Lua-Ui-And-Panels), [Layout](Lua-Layout-Api), and [Git & MCP](Lua-Git-And-Mcp-Api).
- [Plugin Architecture & Lifecycle](Plugin-Architecture-and-Lifecycle): `PluginHostBridge` + `IPluginSubsystem` ownership, direct `BufferEngine` + `AnchorStore` binding, `RTLD_GLOBAL`, `PluginVerifier`, and `PluginInstaller`.
- [Developer Architecture and Testing](Developer-Architecture-and-Testing): System architecture diagrams, native `PieceTable` editor layout, CLI reference, Graphify AST graph, and headless test suites (113 Bazel / 123 CMake / 122 Meson).
- [C++23 Concepts & Qt 6 Developer Reference](Cpp23-and-Qt6-Developer-Reference): Required C++23 idioms (`std::span`, `std::expected`, `deducing this`, `std::as_const`, `std::jthread`), Qt 6 Widgets modules, ownership/threading invariants, and DPI-scaled layout rules.
EOF

cat > "${WIKI_DIR}/_Sidebar.md" << 'EOF'
### GridLock Wiki (`v__GRIDLOCK_VERSION__`)

- [Home](Home)

**Getting Started & Tutorials**
- [Installation & Building](Installation-and-Building)
- [Quickstart & Workflows](Quickstart-and-Workflows)
- [Tutorials Walkthrough](Tutorials-Walkthrough)
- [Fortran + OpenMP Tutorial](Tutorial-Fortran-OpenMP)

**Debugging Workflows**
- [UI & Debugging Manual](User-Manual-UI-and-Debugging)
- [View Modes & Layout](View-Modes-and-Layout)
- [Build & Find in Files](Build-and-Find-in-Files)
- [Server Rack View](Server-Rack-View)
- [MPI Diagnostics & HPC](MPI-Diagnostics-and-HPC-Analysis)
- [MPI Message Queue (MPIR)](MPI-Message-Queue-Inspector)
- [MPI RMA & Replay](MPI-RMA-and-Deterministic-Replay)
- [Hybrid MPI + OpenMP](Hybrid-MPI-OpenMP-Debugging)
- [OpenMP OMPD Inspector](OpenMP-OMPD-Inspector)
- [LLNL Caliper Integration](Caliper-Integration)
- [Caliper Matmul Example](Caliper-Matmul-Example)
- [Registers & SIMD Lanes](Registers-and-SIMD-Inspection)
- [Memory, RE & Profiling](Memory-Reverse-Engineering-and-Profiling)
- [Struct Layout & Cache Lines](Struct-Layout-and-Cache-Line-Inspector)
- [Reference Manual & Packages](Reference-Manual-and-Package-Search)

**Customization & Reference**
- [Configuration & Themes](Configuration-and-Customization)
- [TOML Config Reference](TOML-Configuration-Reference)
- [Remote Target (remote.toml)](Remote-TOML-Guide)
- [Global init.lua](Init-Lua)
- [Custom Distributions](Custom-Distributions)
- [CLI Batch & MCP Server](CLI-and-Automation)
- [Vim Modal Editing](Vim-Modal-Editing)
- [Emacs Editing Mode](Emacs-Mode)
- [Org-Mode Editing](Org-Mode)
- [Snippets & Templates](Snippets)
- [Keyboard Shortcuts](Keyboard-Shortcuts-and-Reference)
- [Preferences Reference](Preferences)
- [Reference Manuals Index](Reference-Manuals-Index)
- [C++ (C++17/20/23) Reference](CPP-Reference)
- [C (C11/17/23) Reference](C-Reference)
- [Fortran (90–2018) Reference](Fortran-Reference)
- [GDB Reference & Cheat Sheet](GDB-Reference)
- [MPI Reference](MPI-Reference)
- [OpenMP Reference](OpenMP-Reference)
- [Pthreads Reference](Pthreads-Reference)
- [Slurm Workload Manager Reference](Slurm-Reference)
- [x86-64 Assembly Reference](x86-64-Assembly-Reference)
- [ARMv8-A Assembly Reference](ARMv8-Assembly-Reference)
- [Screenshot Gallery](Gallery)
- [v0.18 Roadmap](Roadmap-v0.18)
- [Engineering Roadmap](Roadmap)
- [UI & UX Audit](UI-Audit)
- [Stability Audit](Stability-Audit)
- [Stability Audit (v0.10.0)](Stability-Audit-v0.10.0)

**Extending & Architecture**
- [Using Plugins](Plugins)
- [Plugin API v2.1 Hub](Plugin-API-Hub)
- [C99 ABI v2.1 Reference](Plugin-C99-ABI)
- [C++23 Plugin Guide](Plugin-CPP23-API)
- [Lua / LuaJIT gl.* API Hub](Lua-API)
- [Lua Editor & Hooks](Lua-Editor-And-Hooks)
- [Lua Debugger & MPI](Lua-Debugger-Api)
- [Lua UI, Panels & Colors](Lua-Ui-And-Panels)
- [Lua Layout API](Lua-Layout-Api)
- [Lua Git & MCP API](Lua-Git-And-Mcp-Api)
- [Plugin Architecture & Lifecycle](Plugin-Architecture-and-Lifecycle)
- [Developer Architecture](Developer-Architecture-and-Testing)
- [C++23 & Qt 6 Dev Reference](Cpp23-and-Qt6-Developer-Reference)
EOF

cat > "${WIKI_DIR}/_Footer.md" << EOF
---

[GridLock Repository](https://github.com/${REPO_SLUG}) | [Releases](https://github.com/${REPO_SLUG}/releases) | [Report an Issue](https://github.com/${REPO_SLUG}/issues/new/choose) | [Roadmap](https://github.com/${REPO_SLUG}/blob/master/docs/Roadmap.md) | [Accessibility](https://github.com/${REPO_SLUG}/blob/master/ACCESSIBILITY.md) | [License (MIT)](https://github.com/${REPO_SLUG}/blob/master/LICENSE)

*Documentation mirrored from \`docs/\` on \`master\`.*
EOF

sed -i "s/__GRIDLOCK_VERSION__/${VERSION}/g" "${WIKI_DIR}/Home.md" "${WIKI_DIR}/_Sidebar.md"

echo "Synced ${#PAGE_MAP[@]} documentation pages + Home.md + _Sidebar.md + _Footer.md (v${VERSION}) into ${WIKI_DIR}"
