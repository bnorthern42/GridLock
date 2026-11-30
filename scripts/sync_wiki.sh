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
VERSION="${VERSION:-0.10.0}"

mkdir -p "${WIKI_DIR}/screenshots"

# Remove stale top-level Wiki Markdown pages before regenerating so deleted/renamed docs do not linger.
rm -f "${WIKI_DIR}"/*.md

# Copy screenshots into Wiki screenshots/ directory.
if [[ -d "${DOCS_DIR}/screenshots" ]]; then
    cp -f "${DOCS_DIR}/screenshots/"*.png "${WIKI_DIR}/screenshots/" 2>/dev/null || true
fi

# Map source Markdown paths (relative to docs/) to flat GitHub Wiki page names.
declare -A PAGE_MAP=(
    ["Installation-and-Building.md"]="Installation-and-Building"
    ["Quickstart-and-Workflows.md"]="Quickstart-and-Workflows"
    ["User-Manual-UI-and-Debugging.md"]="User-Manual-UI-and-Debugging"
    ["Keyboard-Shortcuts-and-Reference.md"]="Keyboard-Shortcuts-and-Reference"
    ["MPI-Diagnostics-and-HPC-Analysis.md"]="MPI-Diagnostics-and-HPC-Analysis"
    ["Server-Rack-View.md"]="Server-Rack-View"
    ["Struct-Layout-and-Cache-Line-Inspector.md"]="Struct-Layout-and-Cache-Line-Inspector"
    ["OpenMP-OMPD-Inspector.md"]="OpenMP-OMPD-Inspector"
    ["Reference-Manual-and-Package-Search.md"]="Reference-Manual-and-Package-Search"
    ["Memory-Reverse-Engineering-and-Profiling.md"]="Memory-Reverse-Engineering-and-Profiling"
    ["Tutorials-Walkthrough.md"]="Tutorials-Walkthrough"
    ["Tutorial-Fortran-OpenMP.md"]="Tutorial-Fortran-OpenMP"
    ["Gallery.md"]="Gallery"
    ["GDB-Reference.md"]="GDB-Reference"
    ["Configuration-and-Customization.md"]="Configuration-and-Customization"
    ["Plugins.md"]="Plugins"
    ["Plugin-Architecture-and-Lifecycle.md"]="Plugin-Architecture-and-Lifecycle"
    ["Plugin-C99-ABI-Reference.md"]="Plugin-C99-ABI-Reference"
    ["Plugin-Authoring-and-UI-Surfaces.md"]="Plugin-Authoring-and-UI-Surfaces"
    ["Developer-Architecture-and-Testing.md"]="Developer-Architecture-and-Testing"
    ["ROADMAP.md"]="Roadmap"
)

rewrite_markdown_links() {
    local src_rel="$1"
    local src_file="${DOCS_DIR}/${src_rel}"
    local dst_file="$2"

    cp -f "${src_file}" "${dst_file}"

    # Normalize screenshot paths to flat `screenshots/<file>.png` inside Wiki.
    sed -i -E 's|\((\.\./)+screenshots/|(|g; s|\(\./screenshots/|(screenshots/|g; s|\(docs/screenshots/|(screenshots/|g' "${dst_file}"
    sed -i -E 's|\(([A-Za-z0-9_.-]+\.png)\)|(screenshots/\1)|g' "${dst_file}"

    # Rewrite cross-links to flat GitHub Wiki page names (without .md).
    for key in "${!PAGE_MAP[@]}"; do
        local wiki_page="${PAGE_MAP[${key}]}"
        local base_name
        base_name="$(basename "${key}")"

        sed -i -E "s|\((docs/)?${key}(#[^)]*)?\)|(${wiki_page}\2)|g" "${dst_file}"
        sed -i -E "s|\((\.\./)*(\./)?([A-Za-z0-9_/-]+/)?${base_name}(#[^)]*)?\)|(${wiki_page}\4)|g" "${dst_file}"
    done

    # Rewrite links to root ROADMAP.md to the Wiki Roadmap page.
    sed -i -E 's|\((\.\./)*ROADMAP\.md(#[^)]*)?\)|(Roadmap\2)|g' "${dst_file}"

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

- [Installation and Building](Installation-and-Building): Linux dependencies (Arch, Ubuntu/Debian, Fedora), standalone AppImages on Wayland and X11, Meson/Ninja builds, and CLI flags.
- [Quickstart and Workflows](Quickstart-and-Workflows): Launching local MPI jobs, attaching to running MPI processes (`Ctrl+Alt+P`), debugging `qemu-user` and `gdbserver` targets, and importing `#SBATCH` scripts.
- [Tutorials Walkthrough](Tutorials-Walkthrough): Step-by-step C++ MPI debugging exercises for all 8 showcase programs and 5 auxiliary demos in `tutorial/`.
- [Hybrid MPI + OpenMP Fortran Tutorial](Tutorial-Fortran-OpenMP): Compiling Fortran 90/2008 + OpenMP + MPI with DWARF symbols, navigating ranks and OpenMP threads, `scheduler-locking`, 1-based slices, and diagnosing barrier stalls.

## Debugging Workflows (How-To Guides)

- [User Manual: UI and Debugging](User-Manual-UI-and-Debugging): Perspectives (`Alt+1..4`), Search Everywhere, execution controls, breakpoints, signals/catchpoints (`Ctrl+Alt+S`), checkpoints (`Ctrl+Alt+K`), and GDB console ergonomics.
- [Server Rack View](Server-Rack-View): Triaging stalled multi-rank runs, filtering large rank counts, navigating active rank cards, and per-rank context actions.
- [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis): Diagnosing MPI deadlocks and collective mismatches, isolating stragglers with the STAT-style Merged Parallel Stack Tree, comparing divergent values across ranks, and managing OpenMP threads.
- [OpenMP Logical Region, Task & Barrier Inspector (OMPD)](OpenMP-OMPD-Inspector): Inspecting logical `Parallel Region -> Team -> OMP Thread` hierarchies via `libompd.so` (or GDB/LLDB fallback), tracing `omp task` creation backtraces, and collapsing runtime frames (`Hide OMP`).
- [Memory, Reverse Engineering, and Profiling](Memory-Reverse-Engineering-and-Profiling): Memory diffing and export, heap/smaps profiling, Programmer's Calculator (`Ctrl+Alt+C`), Array & Field Plotter (`Ctrl+Alt+G`), Pointer Graph, 2D CFG + Decompiler, and Registers.
- [Struct Layout, Cache-Line Inspector & Typed Memory Overlays](Struct-Layout-and-Cache-Line-Inspector): Inspecting DWARF byte offsets, padding holes, 64-byte cache-line straddles, greedy struct packing, and `(StructType*)0x...` overlays in Memory View.
- [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search): Offline Zeal/Dash `.docset` lookup, built-in MPI/x86-64/GDB cards, live `man` pages, and multi-backend HPC package search (`spack`, `dnf`, `pacman`, `apt`, `zypper`, `eb`).

## Customization & Reference

- [Configuration and Customization](Configuration-and-Customization): Switching across 19 curated dark and light themes, customizing the main toolbar, rebinding shortcuts, and managing `config.toml` / `.gridlock/settings.toml`.
- [Keyboard Shortcuts and Quick Reference](Keyboard-Shortcuts-and-Reference): Scannable lookup tables for stepping, Search Everywhere, floating tools, breakpoints, GDB console, and CFG navigation.
- [GDB Reference & Cheat Sheet](GDB-Reference): Concise GDB command reference mapped to GridLock's UI and console workflows alongside official GNU GDB documentation.
- [Screenshot Gallery](Gallery): Visual tour of GridLock's Debug/Binary/MPI perspectives, themes, 2D CFG + Decompiler, Array Plotter, Pointer Graph, and Memory Profiler.
- [Engineering Roadmap](Roadmap): Completed `v__GRIDLOCK_VERSION__` deliverables and planned pre-`v1.0.0` target milestones (`v0.11.0`).

## Extending & Contributing (Architecture & Plugins)

- [Using Plugins in GridLock](Plugins): Discovering, installing, updating, verifying (`--verify-plugin`), and hot-reloading native plugins from GitHub, GitLab, Codeberg, Gitea, or custom Git URLs.
- [Developer Architecture and Testing](Developer-Architecture-and-Testing): System architecture diagrams, modular C++23 layout, CLI reference, Graphify AST graph, and all 24 Meson test suites.
- [Plugin Architecture, Lifecycle & Security (Vol. 1)](Plugin-Architecture-and-Lifecycle): Host ownership, pre-`dlopen` `SHA-256` verification, live `hotReloadPlugins`, silent MI channels, and resource quotas.
- [C99 Plugin ABI & C++23 Wrapper Specification (Vol. 2)](Plugin-C99-ABI-Reference): Frozen 64-bit struct layouts, status/UI enums, all 28 `GridLockHostApi` callbacks, and `include/gridlock/plugin_cpp_helpers.hpp`.
- [Plugin Authoring, UI Surfaces & Build Recipes (Vol. 3)](Plugin-Authoring-and-UI-Surfaces): Scaffolding with `scripts/init_plugin.lua`, zero-call DWARF container reads, 5 context-menu surfaces, and CI verification.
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
- [Server Rack View](Server-Rack-View)
- [MPI Diagnostics & HPC](MPI-Diagnostics-and-HPC-Analysis)
- [OpenMP OMPD Inspector](OpenMP-OMPD-Inspector)
- [Memory, RE & Profiling](Memory-Reverse-Engineering-and-Profiling)
- [Struct Layout & Cache Lines](Struct-Layout-and-Cache-Line-Inspector)
- [Reference Manual & Packages](Reference-Manual-and-Package-Search)

**Customization & Reference**
- [Configuration & Themes](Configuration-and-Customization)
- [Keyboard Shortcuts](Keyboard-Shortcuts-and-Reference)
- [GDB Reference & Cheat Sheet](GDB-Reference)
- [Screenshot Gallery](Gallery)
- [Engineering Roadmap](Roadmap)

**Extending & Architecture**
- [Using Plugins](Plugins)
- [Developer Architecture](Developer-Architecture-and-Testing)
- [Vol. 1: Plugin Lifecycle](Plugin-Architecture-and-Lifecycle)
- [Vol. 2: C99 ABI Spec](Plugin-C99-ABI-Reference)
- [Vol. 3: Authoring Plugins](Plugin-Authoring-and-UI-Surfaces)
EOF

cat > "${WIKI_DIR}/_Footer.md" << EOF
---

[GridLock Repository](https://github.com/${REPO_SLUG}) | [Releases](https://github.com/${REPO_SLUG}/releases) | [Report an Issue](https://github.com/${REPO_SLUG}/issues/new/choose) | [Roadmap](https://github.com/${REPO_SLUG}/blob/master/docs/ROADMAP.md) | [Accessibility](https://github.com/${REPO_SLUG}/blob/master/ACCESSIBILITY.md) | [License (MIT)](https://github.com/${REPO_SLUG}/blob/master/LICENSE)

*Documentation mirrored from \`docs/\` on \`master\`.*
EOF

sed -i "s/__GRIDLOCK_VERSION__/${VERSION}/g" "${WIKI_DIR}/Home.md" "${WIKI_DIR}/_Sidebar.md"

echo "Synced ${#PAGE_MAP[@]} documentation pages + Home.md + _Sidebar.md + _Footer.md (v${VERSION}) into ${WIKI_DIR}"
