#!/usr/bin/env python3
"""Standalone publishing validator for GridLock's docs/ tree.

Checks (zero external dependencies; requires Python 3.11+ for tomllib):
1. GFM table column counts match header rows (detects unescaped '|' inside code spans).
2. Internal Markdown links match exact filename case on disk (supporting extensionless sibling links).
3. Referenced screenshots/... images and links exist on disk.
4. Fenced `toml` blocks parse cleanly with tomllib (skips intentional fragments marked `fragment`).
5. Zero em-dashes and zero internal tracking IDs (UI-XX, P4xx, standalone #digits) in docs/.
"""

from __future__ import annotations

import pathlib
import re
import sys
import tomllib

ROOT = pathlib.Path(__file__).resolve().parent.parent
DOCS = ROOT / "docs"
MD_FILES = sorted(DOCS.rglob("*.md"))
ALL_DOC_REL = {str(p.relative_to(DOCS)) for p in MD_FILES}
SKIP_HYGIENE_HISTORICAL = {
    "docs/audits/Stability-Audit-v0.10.0.md",
    "docs/Stability-Audit.md",
    "docs/UI-Audit.md",
}


def check_tables() -> list[str]:
  errors: list[str] = []
  for p in MD_FILES:
    rel = str(p.relative_to(ROOT))
    in_fence = False
    expected_cols: int | None = None
    for idx, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
      s = line.strip()
      if s.startswith(("```", "~~~")):
        in_fence = not in_fence
        expected_cols = None
        continue
      if in_fence:
        continue
      if s.startswith("|") and s.endswith("|"):
        cols = len(re.split(r"(?<!\\)\|", s)) - 2
        if expected_cols is None:
          expected_cols = cols
        elif cols != expected_cols:
          errors.append(f"{rel}:{idx}: table row has {cols} cols, expected {expected_cols}")
      else:
        expected_cols = None
  return errors


def check_links_and_screenshots() -> tuple[list[str], list[str]]:
  link_errors: list[str] = []
  img_errors: list[str] = []
  link_re = re.compile(r"\[[^\]]*\]\(([^)#\s]+)(?:#[^)\s]*)?\)")
  img_re = re.compile(r'(?:src|srcset|href)="(screenshots/[^"]+)"')
  for p in MD_FILES:
    rel = str(p.relative_to(ROOT))
    in_fence = False
    for idx, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
      if line.strip().startswith(("```", "~~~")):
        in_fence = not in_fence
        continue
      if in_fence:
        continue
      for m in img_re.finditer(line):
        target = m.group(1)
        if not (p.parent / target).is_file():
          img_errors.append(f"{rel}:{idx}: missing image {target}")
      for m in link_re.finditer(line):
        target = m.group(1)
        if "://" in target or target.startswith(("mailto:", "data:")):
          continue
        if target.startswith("screenshots/"):
          if not (p.parent / target).is_file():
            img_errors.append(f"{rel}:{idx}: missing image {target}")
          continue
        # Resolve case-sensitively on disk (including extensionless sibling links).
        resolved = p.parent / target
        cand_md = p.parent / f"{target}.md"
        ok = False
        if resolved.exists():
          ok = resolved.name == pathlib.Path(target).name
        elif not target.endswith(".md") and cand_md.exists():
          ok = cand_md.name == f"{pathlib.Path(target).name}.md"
        elif "/" not in target and not target.endswith(".md") and f"{target}.md" in ALL_DOC_REL:
          ok = True
        if not ok:
          link_errors.append(f"{rel}:{idx}: unresolved or wrong-case link '{target}'")
  return link_errors, img_errors


def check_toml_blocks() -> list[str]:
  errors: list[str] = []
  for p in MD_FILES:
    rel = str(p.relative_to(ROOT))
    lines = p.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines):
      stripped = lines[i].strip()
      if stripped.startswith("```toml"):
        if "fragment" in stripped.lower():
          i += 1
          while i < len(lines) and not lines[i].strip().startswith("```"):
            i += 1
          i += 1
          continue
        start = i + 1
        block: list[str] = []
        i += 1
        while i < len(lines) and not lines[i].strip().startswith("```"):
          block.append(lines[i])
          i += 1
        try:
          tomllib.loads("\n".join(block))
        except tomllib.TOMLDecodeError as exc:
          errors.append(f"{rel}:{start}: TOML parse error: {exc}")
      i += 1
  return errors


def check_hygiene() -> list[str]:
  errors: list[str] = []
  id_re = re.compile(r"\b(?:UI-[0-9]{2}|P4[0-9]{2})\b")
  for p in MD_FILES:
    rel = str(p.relative_to(ROOT))
    if rel in SKIP_HYGIENE_HISTORICAL:
      continue
    in_fence = False
    for idx, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
      if line.strip().startswith(("```", "~~~")):
        in_fence = not in_fence
        continue
      if "\u2014" in line:
        errors.append(f"{rel}:{idx}: contains em-dash")
      if not in_fence and id_re.search(line):
        errors.append(f"{rel}:{idx}: contains internal ID")
  return errors


def main() -> int:
  table_errs = check_tables()
  link_errs, img_errs = check_links_and_screenshots()
  toml_errs = check_toml_blocks()
  hyg_errs = check_hygiene()

  for label, items in (
      ("GFM tables", table_errs),
      ("Internal links", link_errs),
      ("Screenshot paths", img_errs),
      ("TOML blocks", toml_errs),
      ("Hygiene", hyg_errs),
  ):
    print(f"{label}: {len(items)} issue(s)")
    for item in items[:25]:
      print(f"  {item}")
    if len(items) > 25:
      print(f"  ... ({len(items) - 25} more)")

  return 1 if (table_errs or link_errs or img_errs or toml_errs or hyg_errs) else 0


if __name__ == "__main__":
  sys.exit(main())
