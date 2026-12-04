"""Unit tests for scripts/prepare_mkdocs_from_wiki.py."""

from __future__ import annotations

import pathlib
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT_PATH = REPO_ROOT / "scripts" / "prepare_mkdocs_from_wiki.py"


class TestPrepareMkdocsFromWiki(unittest.TestCase):
    def _run_cli(
        self,
        wiki_dir: pathlib.Path,
        out_dir: pathlib.Path,
        repo_docs_dir: pathlib.Path | None = None,
        nav_out: pathlib.Path | None = None,
    ) -> subprocess.CompletedProcess[str]:
        cmd = [
            sys.executable,
            str(SCRIPT_PATH),
            "--wiki-dir",
            str(wiki_dir),
            "--out-dir",
            str(out_dir),
        ]
        if repo_docs_dir is not None:
            cmd.extend(["--repo-docs-dir", str(repo_docs_dir)])
        if nav_out is not None:
            cmd.extend(["--nav-out", str(nav_out)])
        return subprocess.run(cmd, capture_output=True, text=True, check=False)

    def test_home_promoted_to_index_and_source_unmodified(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            out = root / "build_docs"
            wiki.mkdir()
            home_text = "# GridLock Wiki\n\nWelcome to [[Quickstart and Workflows]].\n"
            (wiki / "Home.md").write_text(home_text, encoding="utf-8")
            (wiki / "Quickstart-and-Workflows.md").write_text("# Quickstart\n", encoding="utf-8")

            res = self._run_cli(wiki, out)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            self.assertTrue((out / "index.md").is_file())
            self.assertFalse((out / "Home.md").exists())
            self.assertEqual((wiki / "Home.md").read_text(encoding="utf-8"), home_text)

    def test_wiki_links_rewritten_preserving_code_fences_and_inline_code(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            out = root / "build_docs"
            wiki.mkdir()
            (wiki / "Home.md").write_text(
                "# Links\n\n"
                "See [[Server Rack View]] and [[Install Guide|Installation and Building]].\n"
                "Inline code `[[Do Not Touch]]` stays literal.\n\n"
                "```markdown\n"
                "[[Inside Fence]] and [[Label|Target Page]]\n"
                "```\n\n"
                "After fence: [[MPI Diagnostics]].\n",
                encoding="utf-8",
            )

            res = self._run_cli(wiki, out)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            idx = (out / "index.md").read_text(encoding="utf-8")
            self.assertIn("[Server Rack View](Server-Rack-View.md)", idx)
            self.assertIn("[Install Guide](Installation-and-Building.md)", idx)
            self.assertIn("[MPI Diagnostics](MPI-Diagnostics.md)", idx)
            self.assertIn("`[[Do Not Touch]]`", idx)
            self.assertIn("[[Inside Fence]] and [[Label|Target Page]]", idx)

    def test_sidebar_nav_generation_footer_excluded_and_assets_copied(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            repo_docs = root / "repo_docs"
            out = root / "build_docs"
            nav_out = root / "nav.yml"
            wiki.mkdir()
            (repo_docs / "screenshots").mkdir(parents=True)
            (repo_docs / "plugins").mkdir(parents=True)
            (repo_docs / "screenshots" / "demo.png").write_bytes(b"\x89PNG\r\n\x1a\n")
            (repo_docs / "plugins" / "README.md").write_text("# Plugins\n", encoding="utf-8")
            (repo_docs / "plugins" / "lua-api.md").write_text("# Lua API\n", encoding="utf-8")

            (wiki / "Home.md").write_text(
                "# Home\n\n"
                "![Demo](docs/screenshots/demo.png)\n"
                "![WikiImg](https://github.com/bnorthern42/GridLock/wiki/images/demo.png)\n",
                encoding="utf-8",
            )
            (wiki / "Installation-and-Building.md").write_text("# Install\n", encoding="utf-8")
            (wiki / "_Sidebar.md").write_text(
                "### Getting Started\n"
                "- [Home](Home)\n"
                "- [[Installation and Building]]\n"
                "### Plugins\n"
                "- [Plugin Hub](plugins/README.md)\n",
                encoding="utf-8",
            )
            (wiki / "_Footer.md").write_text("GridLock Footer\n", encoding="utf-8")

            res = self._run_cli(wiki, out, repo_docs_dir=repo_docs, nav_out=nav_out)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            self.assertFalse((out / "_Sidebar.md").exists())
            self.assertFalse((out / "_Footer.md").exists())
            self.assertTrue((out / "screenshots" / "demo.png").is_file())
            self.assertTrue((out / "plugins" / "README.md").is_file())
            self.assertTrue((out / "plugins" / "lua-api.md").is_file())

            idx = (out / "index.md").read_text(encoding="utf-8")
            self.assertIn("![Demo](screenshots/demo.png)", idx)
            self.assertIn("![WikiImg](screenshots/demo.png)", idx)

            nav_yml = nav_out.read_text(encoding="utf-8")
            self.assertIn("nav:", nav_yml)
            self.assertIn("Getting Started:", nav_yml)
            self.assertIn("Home: index.md", nav_yml)
            self.assertIn("Installation and Building: Installation-and-Building.md", nav_yml)
            self.assertIn("Plugin Hub: plugins/README.md", nav_yml)
            self.assertNotIn("_Footer", nav_yml)


if __name__ == "__main__":
    unittest.main()
