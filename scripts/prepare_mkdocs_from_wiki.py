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


def stage_docs(
    wiki_dir: pathlib.Path,
    out_dir: pathlib.Path,
    repo_docs_dir: pathlib.Path | None = None,
    nav_out: pathlib.Path | None = None,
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
    args = parser.parse_args(argv)
    stage_docs(args.wiki_dir, args.out_dir, repo_docs_dir=args.repo_docs_dir, nav_out=args.nav_out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
