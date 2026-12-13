#!/usr/bin/env python3
"""Stage GitHub Wiki + repository plugin/screenshot docs into a clean MkDocs docs_dir."""

from __future__ import annotations

import argparse
import os
import pathlib
import re
import shutil
import sys

GITHUB_BLOB_BASE = "https://github.com/bnorthern42/GridLock/blob/master"
WIKI_LINK_RE = re.compile(r"\[\[([^\[\]]+)\]\]")
MD_LINK_RE = re.compile(r"(!?\[(?:`[^`]*`|[^\[\]])*\])\(([^)\s]+(?:\s+\"[^\"]*\")?)\)")
TOKEN_RE = re.compile(
    r"(?P<mdlink>!?\[(?:`[^`]*`|[^\[\]])*\]\([^)\s]+(?:\s+\"[^\"]*\")?\))"
    r"|(?P<inline>`+[^`]+`+)"
    r"|(?P<wiki>\[\[[^\[\]]+\]\])"
)
WIKI_IMG_URL_RE = re.compile(
    r"https://github\.com/bnorthern42/GridLock/wiki/images/([^\s\)\"']+)",
    re.IGNORECASE,
)
DOCS_SCREENSHOT_RE = re.compile(r"(?<![A-Za-z0-9_./-])docs/screenshots/([^\s\)\"']+)")
SIDEBAR_MD_LINK_RE = re.compile(r"^[-*]\s+\[([^\]]+)\]\(([^)]+)\)")
SIDEBAR_WIKI_LINK_RE = re.compile(r"^[-*]\s+\[\[([^\[\]]+)\]\]")
HEADING_RE = re.compile(r"^#{1,6}\s+(.+?)\s*$")
EXCLUDED_WIKI_FILES = {"_Sidebar.md", "_Footer.md", "_Header.md"}
WIKI_VERSION_RE = re.compile(r"\(`?(v\d+\.\d+\.\d+)`?\)")

# Legacy redirect stubs and nested duplicate mirrors kept on disk for inbound links
# but excluded from the sidebar navigation.
HIDDEN_NAV_FILES = {
    "plugin-c99-abi-reference.md",
    "plugin-authoring.md",
    "plugin-authoring-and-ui-surfaces.md",
    "plugin-lua-api.md",
    "reference-manuals-index.md",
    "cpp-reference.md",
    "c-reference.md",
    "fortran-reference.md",
    "gdb-reference.md",
    "mpi-reference.md",
    "openmp-reference.md",
    "pthreads-reference.md",
    "x86-64-assembly-reference.md",
    "armv8-assembly-reference.md",
}

CANONICAL_NAV_SECTIONS: list[tuple[str, list[tuple[str, str]]]] = [
    (
        "Getting Started",
        [
            ("Installation & Building", "Installation-and-Building.md"),
            ("Quickstart & Workflows", "Quickstart-and-Workflows.md"),
            ("Tutorials Walkthrough", "Tutorials-Walkthrough.md"),
            ("Hybrid MPI + OpenMP Fortran Tutorial", "Tutorial-Fortran-OpenMP.md"),
            ("Screenshot Gallery", "Gallery.md"),
        ],
    ),
    (
        "User Guide & Debugging",
        [
            ("UI & Debugging Manual", "User-Manual-UI-and-Debugging.md"),
            ("View Modes & Layout", "View-Modes-and-Layout.md"),
            ("Registers & SIMD Inspection", "Registers-and-SIMD-Inspection.md"),
            ("Memory, Reverse Engineering & Profiling", "Memory-Reverse-Engineering-and-Profiling.md"),
            ("Struct Layout & Cache Lines", "Struct-Layout-and-Cache-Line-Inspector.md"),
            ("Build Diagnostics & Find in Files", "Build-and-Find-in-Files.md"),
            ("Vim Modal Editing", "Vim-Modal-Editing.md"),
            ("Keyboard Shortcuts & Quick Reference", "Keyboard-Shortcuts-and-Reference.md"),
            ("Configuration & Customization", "Configuration-and-Customization.md"),
            ("Preferences Reference", "Preferences.md"),
        ],
    ),
    (
        "Language, Runtime & Assembly Reference",
        [
            ("Reference Overview", "reference/README.md"),
            ("C++ (C++17/20/23) Reference", "reference/cpp.md"),
            ("C (C11/17/23) Reference", "reference/c.md"),
            ("Fortran (90–2018) Reference", "reference/fortran.md"),
            ("GDB Reference & Cheat Sheet", "reference/gdb.md"),
            ("MPI Reference", "reference/mpi.md"),
            ("OpenMP Reference", "reference/openmp.md"),
            ("POSIX Threads (Pthreads) Reference", "reference/pthreads.md"),
            ("x86-64 (AMD64) Assembly Reference", "reference/asm-x86_64.md"),
            ("ARMv8-A (AArch64) Assembly Reference", "reference/asm-armv8.md"),
        ],
    ),
    (
        "HPC & Parallel Analysis",
        [
            ("Server Rack View", "Server-Rack-View.md"),
            ("MPI Diagnostics & HPC Analysis", "MPI-Diagnostics-and-HPC-Analysis.md"),
            ("MPI Message Queue (MPIR / mqs_) Inspector", "MPI-Message-Queue-Inspector.md"),
            ("OpenMP Logical Region, Task & Barrier Inspector (OMPD)", "OpenMP-OMPD-Inspector.md"),
        ],
    ),
    (
        "Plugin System (ABI v2.0)",
        [
            ("Using Plugins", "Plugins.md"),
            ("Plugin API v2.0 Hub", "Plugin-API-Hub.md"),
            ("Plugin Architecture, Lifecycle & Security", "Plugin-Architecture-and-Lifecycle.md"),
            ("C99 Plugin ABI v2.0 Reference", "Plugin-C99-ABI.md"),
            ("C++23 Plugin Guide", "Plugin-CPP23-API.md"),
            ("Lua / LuaJIT gl.* API Reference", "Lua-API.md"),
        ],
    ),
    (
        "Project & Reference",
        [
            ("Developer Architecture & Testing", "Developer-Architecture-and-Testing.md"),
            ("C++23 & Qt 6 Developer Reference", "Cpp23-and-Qt6-Developer-Reference.md"),
            ("Reference Manual & Package Search", "Reference-Manual-and-Package-Search.md"),
            ("Engineering Roadmap", "Roadmap.md"),
            ("Stability Audit", "Stability-Audit.md"),
        ],
    ),
]
ROOT_REPO_FILES = {
    "LICENSE",
    "CONTRIBUTING.md",
    "CHANGELOG.md",
    "SECURITY.md",
    "ACCESSIBILITY.md",
    "flake.nix",
    "meson.build",
    "meson_options.txt",
    "README.md",
}
ROOT_REPO_PREFIXES = (
    "examples/",
    ".github/",
    "scripts/",
    "include/",
    "src/",
    "plugins/",
    "tests/",
    "tutorial/",
    "packaging/",
)


def _slug_to_md_target(raw_target: str) -> str:
    target = raw_target.strip()
    anchor = ""
    if "#" in target:
        target, raw_anchor = target.split("#", 1)
        anchor = "#" + re.sub(r"[^a-z0-9\-]+", "-", raw_anchor.strip().lower()).strip("-")
    target = target.strip()
    if target.lower() in {"home", "home.md"}:
        return f"index.md{anchor}"
    if target.endswith(".md"):
        return f"{target}{anchor}"
    slug = re.sub(r"\s+", "-", target)
    return f"{slug}.md{anchor}"


def _normalize_md_target(
    raw_target: str,
    current_file: pathlib.Path | None,
    out_dir: pathlib.Path | None,
) -> str:
    target = raw_target.strip()
    title_suffix = ""
    if " \"" in target and target.endswith("\""):
        idx = target.index(" \"")
        title_suffix = target[idx:]
        target = target[:idx].strip()

    if (
        not target
        or target.startswith("#")
        or target.startswith(("http://", "https://", "mailto:", "tel:", "data:"))
    ):
        return raw_target

    path_part = target
    anchor = ""
    if "#" in target:
        path_part, raw_anchor = target.split("#", 1)
        anchor = f"#{raw_anchor}"

    if path_part.startswith("./"):
        path_part = path_part[2:]

    # 1. Strip leading docs/ prefix when target lives in out_dir.
    if path_part.startswith("docs/"):
        stripped = path_part[len("docs/") :]
        if out_dir is None or (out_dir / stripped).exists() or (out_dir / f"{stripped}.md").exists():
            path_part = stripped

    # 2. Check parent-relative links escaping out_dir.
    if current_file is not None and out_dir is not None and path_part.startswith("../"):
        out_root = out_dir.resolve()
        resolved = (current_file.parent / path_part).resolve()
        try:
            rel_inside = resolved.relative_to(out_root)
            if resolved.is_file():
                norm_rel = os.path.relpath(resolved, current_file.parent).replace(os.sep, "/")
                return f"{norm_rel}{anchor}{title_suffix}"
            if (out_root / f"{rel_inside.as_posix()}.md").is_file():
                norm_rel = os.path.relpath(
                    out_root / f"{rel_inside.as_posix()}.md", current_file.parent
                ).replace(os.sep, "/")
                return f"{norm_rel}{anchor}{title_suffix}"
        except ValueError:
            repo_rel = path_part
            while repo_rel.startswith("../"):
                repo_rel = repo_rel[3:]
            if repo_rel.lower() == "readme.md":
                rel_idx = os.path.relpath(out_root / "index.md", current_file.parent).replace(os.sep, "/")
                return f"{rel_idx}{anchor}{title_suffix}"
            return f"{GITHUB_BLOB_BASE}/{repo_rel}{anchor}{title_suffix}"

    # 3. Map Home / Home.md -> index.md, and nested plugins/* -> top-level Plugin-* when absent.
    if path_part.lower() in {"home", "home.md"} and current_file is not None and out_dir is not None:
        rel_idx = os.path.relpath(out_dir.resolve() / "index.md", current_file.parent.resolve()).replace(os.sep, "/")
        return f"{rel_idx}{anchor}{title_suffix}"

    plugin_aliases = {
        "plugins/readme.md": "Plugin-API-Hub.md",
        "plugins/c99-api.md": "Plugin-C99-ABI.md",
        "plugins/cpp23-api.md": "Plugin-CPP23-API.md",
        "plugins/lua-api.md": "Plugin-Lua-API.md",
    }
    if current_file is not None and out_dir is not None and path_part.lower() in plugin_aliases:
        if not (current_file.parent / path_part).is_file():
            alias_target = out_dir.resolve() / plugin_aliases[path_part.lower()]
            if alias_target.is_file():
                rel_alias = os.path.relpath(alias_target, current_file.parent.resolve()).replace(os.sep, "/")
                return f"{rel_alias}{anchor}{title_suffix}"

    # 4. Resolve internal links (exact or case-insensitive, with or without .md) against out_dir.
    if current_file is not None and out_dir is not None and not path_part.endswith("/"):
        cand_file = current_file.parent / path_part
        if not cand_file.is_file():
            cand_md = current_file.parent / f"{path_part}.md"
            if cand_md.is_file():
                return f"{path_part}.md{anchor}{title_suffix}"
            # Case-insensitive fallback within target parent directory (e.g. ROADMAP.md -> Roadmap.md).
            target_dir = (current_file.parent / pathlib.Path(path_part).parent).resolve()
            if target_dir.is_dir():
                want_exact = pathlib.Path(path_part).name.lower()
                want_md = f"{want_exact}.md" if not want_exact.endswith(".md") else want_exact
                for entry in sorted(target_dir.iterdir()):
                    if not entry.is_file():
                        continue
                    elower = entry.name.lower()
                    if elower == want_exact or elower == want_md:
                        rel_match = os.path.relpath(entry, current_file.parent.resolve()).replace(os.sep, "/")
                        return f"{rel_match}{anchor}{title_suffix}"

    # 5. Rewrite root repository file/directory links to GitHub blob URLs if absent from out_dir.
    is_root_repo = path_part in ROOT_REPO_FILES or path_part.startswith(ROOT_REPO_PREFIXES)
    if is_root_repo:
        exists_in_out = current_file is not None and (current_file.parent / path_part).exists()
        if not exists_in_out:
            if path_part.lower() == "readme.md" and current_file is not None and out_dir is not None:
                rel_idx = os.path.relpath(out_dir.resolve() / "index.md", current_file.parent.resolve()).replace(
                    os.sep, "/"
                )
                return f"{rel_idx}{anchor}{title_suffix}"
            return f"{GITHUB_BLOB_BASE}/{path_part}{anchor}{title_suffix}"

    return f"{path_part}{anchor}{title_suffix}"


def _transform_line_outside_inline_code(
    line: str,
    has_screenshots_dir: bool,
    current_file: pathlib.Path | None,
    out_dir: pathlib.Path | None,
) -> str:
    img_prefix = "screenshots/" if has_screenshots_dir else "images/"

    def _rewrite_plain(seg: str) -> str:
        seg = DOCS_SCREENSHOT_RE.sub(r"screenshots/\1", seg)
        seg = WIKI_IMG_URL_RE.sub(lambda m: f"{img_prefix}{m.group(1)}", seg)
        return seg

    parts: list[str] = []
    last = 0
    for m in TOKEN_RE.finditer(line):
        if m.start() > last:
            parts.append(_rewrite_plain(line[last : m.start()]))
        if m.group("inline") is not None:
            parts.append(m.group("inline"))
        elif m.group("wiki") is not None:
            inner = m.group("wiki")[2:-2].strip()
            if "|" in inner:
                label, target = (p.strip() for p in inner.split("|", 1))
            else:
                label = target = inner
            parts.append(f"[{label}]({_slug_to_md_target(target)})")
        elif m.group("mdlink") is not None:
            lm = MD_LINK_RE.fullmatch(m.group("mdlink"))
            if lm:
                prefix = lm.group(1)
                raw_tgt = _rewrite_plain(lm.group(2))
                parts.append(f"{prefix}({_normalize_md_target(raw_tgt, current_file, out_dir)})")
            else:
                parts.append(m.group("mdlink"))
        last = m.end()
    if last < len(line):
        parts.append(_rewrite_plain(line[last:]))
    return "".join(parts)


def transform_markdown(
    text: str,
    has_screenshots_dir: bool = True,
    current_file: pathlib.Path | None = None,
    out_dir: pathlib.Path | None = None,
) -> str:
    out_lines: list[str] = []
    in_fence = False
    fence_char = ""
    fence_len = 0

    for line in text.splitlines(keepends=True):
        stripped = line.lstrip()
        fence_match = re.match(r"^(`{3,}|~{3,})", stripped)
        if fence_match:
            marker = fence_match.group(1)
            if not in_fence:
                in_fence = True
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and stripped[len(marker) :].strip() == "":
                in_fence = False
            out_lines.append(line)
            continue

        if in_fence:
            out_lines.append(line)
        else:
            out_lines.append(
                _transform_line_outside_inline_code(line, has_screenshots_dir, current_file, out_dir)
            )
    return "".join(out_lines)


def _yaml_escape(value: str) -> str:
    if any(ch in value for ch in (":", "#", "[", "]", "{", "}", "'", '"')):
        escaped = value.replace('"', '\\"')
        return f'"{escaped}"'
    return value


def build_nav_yaml_from_sidebar(sidebar_text: str) -> str:
    sections: list[tuple[str | None, list[tuple[str, str]]]] = []
    current_section: str | None = None
    current_items: list[tuple[str, str]] = []

    def _flush() -> None:
        if current_items:
            sections.append((current_section, list(current_items)))
            current_items.clear()

    for raw_line in sidebar_text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        hm = HEADING_RE.match(line)
        if hm:
            _flush()
            current_section = hm.group(1).strip()
            continue
        ml = SIDEBAR_MD_LINK_RE.match(line)
        if ml:
            label = ml.group(1).strip()
            target = ml.group(2).strip()
            if not target.startswith(("http://", "https://")):
                target = _slug_to_md_target(target)
            current_items.append((label, target))
            continue
        wl = SIDEBAR_WIKI_LINK_RE.match(line)
        if wl:
            inner = wl.group(1).strip()
            if "|" in inner:
                label, target = (p.strip() for p in inner.split("|", 1))
            else:
                label = target = inner
            current_items.append((label, _slug_to_md_target(target)))

    _flush()

    lines = ["nav:"]
    for sec, items in sections:
        if sec is None:
            for label, target in items:
                lines.append(f"  - {_yaml_escape(label)}: {target}")
        else:
            lines.append(f"  - {_yaml_escape(sec)}:")
            for label, target in items:
                lines.append(f"      - {_yaml_escape(label)}: {target}")
    return "\n".join(lines) + "\n"


def _clean_page_label(md_path: pathlib.Path) -> str:
    label = md_path.stem.replace("-", " ").replace("_", " ").strip()
    try:
        for raw_line in md_path.read_text(encoding="utf-8").splitlines()[:20]:
            m = re.match(r"^#\s+(.+?)\s*$", raw_line.strip())
            if m:
                label = m.group(1).strip()
                break
    except OSError:
        pass
    label = re.sub(r"^GridLock\s+", "", label, flags=re.IGNORECASE).strip()
    return label or md_path.stem


def build_categorized_nav_yaml(out_dir: pathlib.Path) -> str:
    """Build a categorized, deduplicated MkDocs Material nav: tree from staged out_dir."""
    available: dict[str, str] = {}
    for md in sorted(out_dir.glob("*.md")):
        if md.is_file():
            available[md.name.lower()] = md.name
    ref_dir = out_dir / "reference"
    if ref_dir.is_dir():
        for md in sorted(ref_dir.glob("*.md")):
            if md.is_file():
                rel_ref = f"reference/{md.name}"
                available[rel_ref.lower()] = rel_ref

    seen: set[str] = set()
    lines = ["nav:"]

    if "index.md" in available:
        lines.append("  - Home: index.md")
        seen.add("index.md")

    section_entries: list[tuple[str, list[tuple[str, str]]]] = []
    for section_title, specs in CANONICAL_NAV_SECTIONS:
        items: list[tuple[str, str]] = []
        for label, filename in specs:
            low = filename.lower()
            if low in available and low not in seen and low not in HIDDEN_NAV_FILES:
                items.append((label, available[low]))
                seen.add(low)
        section_entries.append((section_title, items))

    # Append any unmapped top-level Markdown pages under Project & Reference so nothing is lost.
    unmapped: list[tuple[str, str]] = []
    for low, fname in sorted(available.items()):
        if "/" in fname or low in seen or low in HIDDEN_NAV_FILES:
            continue
        unmapped.append((_clean_page_label(out_dir / fname), fname))
        seen.add(low)

    if unmapped:
        placed = False
        for idx, (sec_title, items) in enumerate(section_entries):
            if sec_title == "Project & Reference":
                section_entries[idx] = (sec_title, items + unmapped)
                placed = True
                break
        if not placed:
            section_entries.append(("Reference", unmapped))

    for sec_title, items in section_entries:
        if not items:
            continue
        lines.append(f"  - {_yaml_escape(sec_title)}:")
        for label, target in items:
            lines.append(f"      - {_yaml_escape(label)}: {target}")

    return "\n".join(lines) + "\n"


def is_wiki_home_boilerplate(text: str) -> bool:
    head = text[:600].lower()
    return (
        "# gridlock documentation wiki" in head
        or "welcome to the **gridlock** documentation wiki" in head
    )


def render_landing_page(raw_home_text: str, out_dir: pathlib.Path) -> str:
    """Transform the GridLock Wiki Home.md into a clean MkDocs Material landing page."""
    version_match = WIKI_VERSION_RE.search(raw_home_text.splitlines()[0] if raw_home_text else "")
    version_tag = version_match.group(1) if version_match else ""
    version_badge = f" (`{version_tag}`)" if version_tag else ""

    def _link_if_exists(label: str, target: str) -> str | None:
        if (out_dir / target).is_file():
            return f"[{label}]({target})"
        return None

    hero_block = ""
    if (out_dir / "screenshots" / "workspace_overview.png").is_file():
        hero_block = "\n![GridLock Workspace Overview](screenshots/workspace_overview.png)\n"

    cards: list[str] = []

    gs_links = [
        x
        for x in (
            _link_if_exists("Installation & Building", "Installation-and-Building.md"),
            _link_if_exists("Quickstart & Workflows", "Quickstart-and-Workflows.md"),
            _link_if_exists("Tutorials Walkthrough", "Tutorials-Walkthrough.md"),
        )
        if x
    ]
    if gs_links:
        cards.append(
            "-   **Getting Started**\n\n"
            "    ---\n\n"
            "    Install GridLock on Linux, launch local or remote MPI jobs, and walk through C++ and Fortran + OpenMP debugging exercises.\n\n"
            "    " + " · ".join(gs_links)
        )

    reg_links = [
        x
        for x in (
            _link_if_exists("Registers & SIMD Inspection", "Registers-and-SIMD-Inspection.md"),
            _link_if_exists("Memory, RE & Profiling", "Memory-Reverse-Engineering-and-Profiling.md"),
            _link_if_exists("Struct Layout & Cache Lines", "Struct-Layout-and-Cache-Line-Inspector.md"),
        )
        if x
    ]
    if reg_links:
        cards.append(
            "-   **Registers & SIMD Inspection**\n\n"
            "    ---\n\n"
            "    Dynamic multi-architecture register discovery (`x86-64`, `AArch64`, `RISC-V`), expandable SIMD lanes, AVX-512 opmask toggles, decoded flags, and typed memory views.\n\n"
            "    " + " · ".join(reg_links)
        )

    hpc_links = [
        x
        for x in (
            _link_if_exists("MPI Message Queue (MPIR)", "MPI-Message-Queue-Inspector.md"),
            _link_if_exists("MPI Diagnostics & HPC", "MPI-Diagnostics-and-HPC-Analysis.md"),
            _link_if_exists("Server Rack View", "Server-Rack-View.md"),
            _link_if_exists("OpenMP OMPD", "OpenMP-OMPD-Inspector.md"),
        )
        if x
    ]
    if hpc_links:
        cards.append(
            "-   **MPI Message Queue & HPC Diagnostics**\n\n"
            "    ---\n\n"
            "    Inspect Posted Receives, Pending Sends, Unexpected Messages, the 2D Rank Communication Matrix, collective mismatches, and OpenMP thread teams.\n\n"
            "    " + " · ".join(hpc_links)
        )

    plug_links = [
        x
        for x in (
            _link_if_exists("Plugin API v2.0 Hub", "Plugin-API-Hub.md"),
            _link_if_exists("Using Plugins", "Plugins.md"),
            _link_if_exists("Lua / LuaJIT gl.* API", "Lua-API.md"),
            _link_if_exists("C99 ABI v2.0", "Plugin-C99-ABI.md"),
        )
        if x
    ]
    if plug_links:
        cards.append(
            "-   **Plugin System (ABI v2.0)**\n\n"
            "    ---\n\n"
            "    Extend GridLock with zero-core-linkage C99/C++23 plugins, Lua/LuaJIT scripts, custom type visualizers, and retained-mode 2D canvases.\n\n"
            "    " + " · ".join(plug_links)
        )

    quick_links = [
        x
        for x in (
            _link_if_exists("UI & Debugging Manual", "User-Manual-UI-and-Debugging.md"),
            _link_if_exists("Keyboard Shortcuts", "Keyboard-Shortcuts-and-Reference.md"),
            _link_if_exists("Reference Index", "reference/README.md"),
            _link_if_exists("C++ Reference", "reference/cpp.md"),
            _link_if_exists("C Reference", "reference/c.md"),
            _link_if_exists("Fortran Reference", "reference/fortran.md"),
            _link_if_exists("GDB Reference", "reference/gdb.md"),
            _link_if_exists("MPI Reference", "reference/mpi.md"),
            _link_if_exists("OpenMP Reference", "reference/openmp.md"),
            _link_if_exists("Pthreads Reference", "reference/pthreads.md"),
            _link_if_exists("x86-64 Assembly", "reference/asm-x86_64.md"),
            _link_if_exists("ARMv8 Assembly", "reference/asm-armv8.md"),
            _link_if_exists("Engineering Roadmap", "Roadmap.md"),
            _link_if_exists("Developer Architecture", "Developer-Architecture-and-Testing.md"),
        )
        if x
    ]

    lines = [
        f"# GridLock Documentation{version_badge}",
        "",
        "GridLock is a native **C++23 & Qt6** parallel-first debugger, binary inspector, and custom `PieceTable` IDE for **MPI**, **OpenMP**, **C/C++**, and **Fortran** workloads on Linux.",
    ]
    if hero_block:
        lines.append(hero_block.rstrip())
    if cards:
        lines.extend(["", '<div class="grid cards" markdown>', ""])
        lines.extend(cards)
        lines.extend(["", "</div>"])
    if quick_links:
        lines.extend(["", "## Quick Reference", ""])
        lines.append(" · ".join(quick_links))
    lines.append("")
    return "\n".join(lines)


def merge_nav_into_mkdocs_config(base_config_text: str, nav_yaml: str) -> str:
    """Replace or append the top-level nav: block in a mkdocs.yml configuration."""
    out_lines: list[str] = []
    skipping_nav = False
    for line in base_config_text.splitlines(keepends=True):
        if skipping_nav:
            if line.strip() == "" or line.startswith((" ", "\t")):
                continue
            skipping_nav = False
        if re.match(r"^nav\s*:", line):
            skipping_nav = True
            continue
        out_lines.append(line)
    base_clean = "".join(out_lines).rstrip() + "\n\n"
    return base_clean + nav_yaml


def stage_docs(
    wiki_dir: pathlib.Path,
    out_dir: pathlib.Path,
    repo_docs_dir: pathlib.Path | None = None,
    nav_out: pathlib.Path | None = None,
    mkdocs_config_in: pathlib.Path | None = None,
    mkdocs_config_out: pathlib.Path | None = None,
) -> None:
    wiki_resolved = wiki_dir.resolve()
    out_resolved = out_dir.resolve()
    if out_resolved == wiki_resolved:
        raise ValueError("--out-dir must not be the same as --wiki-dir")
    if repo_docs_dir is not None and out_resolved == repo_docs_dir.resolve():
        raise ValueError("--out-dir must not overwrite --repo-docs-dir")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    has_screenshots = False
    if repo_docs_dir is not None:
        src_screenshots = repo_docs_dir / "screenshots"
        if src_screenshots.is_dir():
            shutil.copytree(src_screenshots, out_dir / "screenshots")
            has_screenshots = True
        src_plugins = repo_docs_dir / "plugins"
        if src_plugins.is_dir():
            shutil.copytree(src_plugins, out_dir / "plugins")
        src_reference = repo_docs_dir / "reference"
        if src_reference.is_dir():
            shutil.copytree(src_reference, out_dir / "reference")
        src_assets = repo_docs_dir / "assets"
        if src_assets.is_dir():
            shutil.copytree(src_assets, out_dir / "assets")

    if not wiki_dir.is_dir():
        raise FileNotFoundError(f"Wiki directory not found: {wiki_dir}")

    sidebar_path = wiki_dir / "_Sidebar.md"
    if nav_out is not None and sidebar_path.is_file():
        nav_yaml = build_nav_yaml_from_sidebar(sidebar_path.read_text(encoding="utf-8"))
        nav_out.parent.mkdir(parents=True, exist_ok=True)
        nav_out.write_text(nav_yaml, encoding="utf-8")

    # Pass 1: copy all non-special files into out_dir (promoting Home.md -> index.md).
    for item in sorted(wiki_dir.rglob("*")):
        rel = item.relative_to(wiki_dir)
        if ".git" in rel.parts or item.is_dir():
            continue
        if len(rel.parts) == 1 and rel.name in EXCLUDED_WIKI_FILES:
            continue

        dest_rel = pathlib.Path("index.md") if (len(rel.parts) == 1 and rel.name == "Home.md") else rel
        dest = out_dir / dest_rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(item, dest)

    # Pass 1b: stage any top-level repo docs/*.md (and audits/) missing from the Wiki
    # using case-insensitive deduplication (e.g., do not duplicate ROADMAP.md alongside Roadmap.md).
    if repo_docs_dir is not None and repo_docs_dir.is_dir():
        existing_top_lower = {p.name.lower() for p in out_dir.iterdir() if p.is_file()}
        skip_lower = {"readme.md", "home.md", "_sidebar.md", "_footer.md"}
        for md in sorted(repo_docs_dir.glob("*.md")):
            if not md.is_file():
                continue
            low = md.name.lower()
            if low in existing_top_lower or low in skip_lower:
                continue
            shutil.copy2(md, out_dir / md.name)
            existing_top_lower.add(low)
        src_audits = repo_docs_dir / "audits"
        if src_audits.is_dir() and not (out_dir / "audits").exists():
            shutil.copytree(src_audits, out_dir / "audits")

    # Pass 1c: convert Wiki Home.md boilerplate into a clean MkDocs Material landing page (staging only).
    index_path = out_dir / "index.md"
    if index_path.is_file():
        raw_index = index_path.read_text(encoding="utf-8")
        if is_wiki_home_boilerplate(raw_index):
            index_path.write_text(render_landing_page(raw_index, out_dir), encoding="utf-8")

    # Pass 2: normalize links in every staged Markdown file using full out_dir knowledge.
    for md_file in sorted(out_dir.rglob("*.md")):
        raw = md_file.read_text(encoding="utf-8")
        transformed = transform_markdown(
            raw,
            has_screenshots_dir=has_screenshots or (out_dir / "screenshots").is_dir(),
            current_file=md_file,
            out_dir=out_dir,
        )
        md_file.write_text(transformed, encoding="utf-8")

    # Pass 3: optionally write merged mkdocs.yml with dynamically categorized, deduplicated nav:.
    if mkdocs_config_out is not None:
        if mkdocs_config_in is None or not mkdocs_config_in.is_file():
            raise FileNotFoundError(f"Base mkdocs config not found: {mkdocs_config_in}")
        categorized_nav = build_categorized_nav_yaml(out_dir)
        merged = merge_nav_into_mkdocs_config(mkdocs_config_in.read_text(encoding="utf-8"), categorized_nav)
        mkdocs_config_out.parent.mkdir(parents=True, exist_ok=True)
        mkdocs_config_out.write_text(merged, encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Prepare MkDocs docs_dir from a GitHub Wiki clone.")
    parser.add_argument("--wiki-dir", required=True, type=pathlib.Path, help="Path to cloned GitHub Wiki repo.")
    parser.add_argument(
        "--repo-docs-dir",
        default=None,
        type=pathlib.Path,
        help="Optional repository docs/ directory to copy screenshots/ and plugins/ from.",
    )
    parser.add_argument(
        "--out-dir",
        default=pathlib.Path("build_docs"),
        type=pathlib.Path,
        help="Staged MkDocs docs_dir output directory (default: build_docs).",
    )
    parser.add_argument(
        "--nav-out",
        default=None,
        type=pathlib.Path,
        help="Optional output path for generated MkDocs nav: YAML from _Sidebar.md.",
    )
    parser.add_argument(
        "--mkdocs-config-in",
        default=None,
        type=pathlib.Path,
        help="Optional base mkdocs.yml to merge categorized nav: into.",
    )
    parser.add_argument(
        "--mkdocs-config-out",
        default=None,
        type=pathlib.Path,
        help="Optional output path for merged mkdocs.yml with categorized nav:.",
    )
    args = parser.parse_args(argv)
    stage_docs(
        args.wiki_dir,
        args.out_dir,
        repo_docs_dir=args.repo_docs_dir,
        nav_out=args.nav_out,
        mkdocs_config_in=args.mkdocs_config_in,
        mkdocs_config_out=args.mkdocs_config_out,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
