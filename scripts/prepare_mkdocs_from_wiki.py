#!/usr/bin/env python3
"""Stage GitHub Wiki + repository plugin/screenshot docs into a clean MkDocs docs_dir."""

from __future__ import annotations

import argparse
import pathlib
import re
import shutil
import sys

WIKI_LINK_RE = re.compile(r"\[\[([^\[\]]+)\]\]")
INLINE_CODE_RE = re.compile(r"(`+)(.+?)\1")
WIKI_IMG_URL_RE = re.compile(
    r"https://github\.com/bnorthern42/GridLock/wiki/images/([^\s\)\"']+)",
    re.IGNORECASE,
)
DOCS_SCREENSHOT_RE = re.compile(r"(?<![A-Za-z0-9_./-])docs/screenshots/([^\s\)\"']+)")
SIDEBAR_MD_LINK_RE = re.compile(r"^[-*]\s+\[([^\]]+)\]\(([^)]+)\)")
SIDEBAR_WIKI_LINK_RE = re.compile(r"^[-*]\s+\[\[([^\[\]]+)\]\]")
HEADING_RE = re.compile(r"^#{1,6}\s+(.+?)\s*$")
EXCLUDED_WIKI_FILES = {"_Sidebar.md", "_Footer.md", "_Header.md"}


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


def _replace_wiki_links_in_text(segment: str, has_screenshots_dir: bool) -> str:
    def _link_repl(match: re.Match[str]) -> str:
        inner = match.group(1).strip()
        if "|" in inner:
            label, target = inner.split("|", 1)
            label = label.strip()
            target = target.strip()
        else:
            label = inner
            target = inner
        return f"[{label}]({_slug_to_md_target(target)})"

    out = WIKI_LINK_RE.sub(_link_repl, segment)
    out = DOCS_SCREENSHOT_RE.sub(r"screenshots/\1", out)
    img_prefix = "screenshots/" if has_screenshots_dir else "images/"
    out = WIKI_IMG_URL_RE.sub(lambda m: f"{img_prefix}{m.group(1)}", out)
    return out


def _transform_line_outside_inline_code(line: str, has_screenshots_dir: bool) -> str:
    parts: list[str] = []
    last = 0
    for m in INLINE_CODE_RE.finditer(line):
        if m.start() > last:
            parts.append(_replace_wiki_links_in_text(line[last : m.start()], has_screenshots_dir))
        parts.append(m.group(0))
        last = m.end()
    if last < len(line):
        parts.append(_replace_wiki_links_in_text(line[last:], has_screenshots_dir))
    return "".join(parts)


def transform_markdown(text: str, has_screenshots_dir: bool = True) -> str:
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
            out_lines.append(_transform_line_outside_inline_code(line, has_screenshots_dir))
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

    for item in sorted(wiki_dir.rglob("*")):
        rel = item.relative_to(wiki_dir)
        if ".git" in rel.parts:
            continue
        if item.is_dir():
            continue
        if len(rel.parts) == 1 and rel.name in EXCLUDED_WIKI_FILES:
            continue

        dest_rel = pathlib.Path("index.md") if (len(rel.parts) == 1 and rel.name == "Home.md") else rel
        dest = out_dir / dest_rel
        dest.parent.mkdir(parents=True, exist_ok=True)

        if item.suffix.lower() == ".md":
            raw = item.read_text(encoding="utf-8")
            dest.write_text(transform_markdown(raw, has_screenshots_dir=has_screenshots), encoding="utf-8")
        else:
            shutil.copy2(item, dest)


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
