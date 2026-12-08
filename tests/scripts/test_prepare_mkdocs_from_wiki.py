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

    def test_index_strips_docs_prefix_and_rewrites_root_repo_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            repo_docs = root / "repo_docs"
            out = root / "build_docs"
            wiki.mkdir()
            (repo_docs / "plugins").mkdir(parents=True)
            (repo_docs / "plugins" / "README.md").write_text("# Plugins\n", encoding="utf-8")
            (wiki / "Quickstart-and-Workflows.md").write_text("# Quickstart\n", encoding="utf-8")
            (wiki / "Home.md").write_text(
                "# GridLock\n\n"
                "- [Quickstart](docs/Quickstart-and-Workflows.md)\n"
                "- [Plugins](docs/plugins/README.md)\n"
                "- [License](LICENSE)\n"
                "- [Contributing](CONTRIBUTING.md)\n"
                "- [Changelog](CHANGELOG.md)\n"
                "- [Security](SECURITY.md)\n"
                "- [Accessibility](ACCESSIBILITY.md)\n"
                "- [Flake](flake.nix)\n"
                "- [Example](examples/mpi/main.cpp)\n"
                "- [Workflow](.github/workflows/release.yml)\n"
                "`[Literal](docs/Quickstart-and-Workflows.md)`\n",
                encoding="utf-8",
            )

            res = self._run_cli(wiki, out, repo_docs_dir=repo_docs)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            idx = (out / "index.md").read_text(encoding="utf-8")
            self.assertIn("[Quickstart](Quickstart-and-Workflows.md)", idx)
            self.assertIn("[Plugins](plugins/README.md)", idx)
            self.assertIn("[License](https://github.com/bnorthern42/GridLock/blob/master/LICENSE)", idx)
            self.assertIn("[Contributing](https://github.com/bnorthern42/GridLock/blob/master/CONTRIBUTING.md)", idx)
            self.assertIn("[Changelog](https://github.com/bnorthern42/GridLock/blob/master/CHANGELOG.md)", idx)
            self.assertIn("[Security](https://github.com/bnorthern42/GridLock/blob/master/SECURITY.md)", idx)
            self.assertIn("[Accessibility](https://github.com/bnorthern42/GridLock/blob/master/ACCESSIBILITY.md)", idx)
            self.assertIn("[Flake](https://github.com/bnorthern42/GridLock/blob/master/flake.nix)", idx)
            self.assertIn("[Example](https://github.com/bnorthern42/GridLock/blob/master/examples/mpi/main.cpp)", idx)
            self.assertIn("[Workflow](https://github.com/bnorthern42/GridLock/blob/master/.github/workflows/release.yml)", idx)
            self.assertIn("`[Literal](docs/Quickstart-and-Workflows.md)`", idx)

    def test_extensionless_internal_and_parent_relative_links_normalized(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            out = root / "build_docs"
            wiki.mkdir()
            (wiki / "Home.md").write_text("# Home\n", encoding="utf-8")
            (wiki / "Server-Rack-View.md").write_text("# Server Rack\n", encoding="utf-8")
            (wiki / "Configuration-and-Customization.md").write_text("# Config\n", encoding="utf-8")
            (wiki / "Guide.md").write_text(
                "# Guide\n\n"
                "- [Config](Configuration-and-Customization)\n"
                "- [Rack](Server-Rack-View#dynamic-execution)\n"
                "- [ABI](../include/gridlock/plugin_api.h)\n"
                "- [Init](../scripts/init_plugin.lua)\n"
                "- [`../scripts/init_plugin.lua`](../scripts/init_plugin.lua)\n"
                "- [Tutorial](../tutorial/stencil_omp.f90)\n"
                "- [Tests](../tests/ui/README.md)\n"
                "- [RootReadme](../README.md#building-from-source)\n"
                "```\n"
                "[Inside](Configuration-and-Customization) [Parent](../scripts/init_plugin.lua)\n"
                "```\n",
                encoding="utf-8",
            )

            res = self._run_cli(wiki, out)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            guide = (out / "Guide.md").read_text(encoding="utf-8")
            self.assertIn("[Config](Configuration-and-Customization.md)", guide)
            self.assertIn("[Rack](Server-Rack-View.md#dynamic-execution)", guide)
            self.assertIn("[ABI](https://github.com/bnorthern42/GridLock/blob/master/include/gridlock/plugin_api.h)", guide)
            self.assertIn("[Init](https://github.com/bnorthern42/GridLock/blob/master/scripts/init_plugin.lua)", guide)
            self.assertIn(
                "[`../scripts/init_plugin.lua`](https://github.com/bnorthern42/GridLock/blob/master/scripts/init_plugin.lua)",
                guide,
            )
            self.assertIn("[Tutorial](https://github.com/bnorthern42/GridLock/blob/master/tutorial/stencil_omp.f90)", guide)
            self.assertIn("[Tests](https://github.com/bnorthern42/GridLock/blob/master/tests/ui/README.md)", guide)
            self.assertIn("[RootReadme](index.md#building-from-source)", guide)
            self.assertIn("[Inside](Configuration-and-Customization) [Parent](../scripts/init_plugin.lua)", guide)

    def test_repo_docs_fallback_and_case_insensitive_dedup(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            repo_docs = root / "repo_docs"
            out = root / "build_docs"
            wiki.mkdir()
            repo_docs.mkdir()

            (wiki / "Home.md").write_text("# Home\n", encoding="utf-8")
            (wiki / "Roadmap.md").write_text(
                "# Wiki Roadmap\n\n"
                "- [Audit](Stability-Audit.md)\n"
                "- [Build and Find](Build-and-Find-in-Files)\n"
                "- [Self](ROADMAP.md)\n",
                encoding="utf-8",
            )
            (repo_docs / "ROADMAP.md").write_text("# Repo Roadmap (should not duplicate)\n", encoding="utf-8")
            (repo_docs / "Stability-Audit.md").write_text(
                "# Stability Audit\n\nSee [Roadmap](ROADMAP).\n", encoding="utf-8"
            )
            (repo_docs / "Build-and-Find-in-Files.md").write_text("# Build and Find\n", encoding="utf-8")

            res = self._run_cli(wiki, out, repo_docs_dir=repo_docs)
            self.assertEqual(res.returncode, 0, msg=res.stderr)

            # Missing repo docs are staged into out_dir, without duplicating Roadmap.md / ROADMAP.md.
            self.assertTrue((out / "Stability-Audit.md").is_file())
            self.assertTrue((out / "Build-and-Find-in-Files.md").is_file())
            self.assertTrue((out / "Roadmap.md").is_file())
            self.assertFalse((out / "ROADMAP.md").exists())

            roadmap = (out / "Roadmap.md").read_text(encoding="utf-8")
            self.assertIn("[Audit](Stability-Audit.md)", roadmap)
            self.assertIn("[Build and Find](Build-and-Find-in-Files.md)", roadmap)
            self.assertIn("[Self](Roadmap.md)", roadmap)

            audit = (out / "Stability-Audit.md").read_text(encoding="utf-8")
            self.assertIn("[Roadmap](Roadmap.md)", audit)

    def test_nested_plugins_links_fallback_to_flat_volumes_when_absent(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            repo_docs = root / "repo_docs"
            out = root / "build_docs"
            wiki.mkdir()
            repo_docs.mkdir()
            (wiki / "Home.md").write_text("# Home\n", encoding="utf-8")
            (repo_docs / "Plugin-API-Hub.md").write_text("# Hub\n", encoding="utf-8")
            (repo_docs / "Plugin-Lua-API.md").write_text("# Lua\n", encoding="utf-8")
            (wiki / "Guide.md").write_text(
                "- [Hub](plugins/README.md)\n- [Lua](plugins/lua-api.md#canvas)\n",
                encoding="utf-8",
            )

            res = self._run_cli(wiki, out, repo_docs_dir=repo_docs)
            self.assertEqual(res.returncode, 0, msg=res.stderr)
            guide = (out / "Guide.md").read_text(encoding="utf-8")
            self.assertIn("[Hub](Plugin-API-Hub.md)", guide)
            self.assertIn("[Lua](Plugin-Lua-API.md#canvas)", guide)

    def test_landing_page_and_categorized_nav_dedup_and_stub_hiding(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            wiki = root / "wiki"
            repo_docs = root / "repo_docs"
            out = root / "build_docs"
            base_cfg = root / "mkdocs.yml"
            gen_cfg = root / "mkdocs.generated.yml"
            wiki.mkdir()
            (repo_docs / "screenshots").mkdir(parents=True)
            (repo_docs / "screenshots" / "workspace_overview.png").write_bytes(b"\x89PNG\r\n\x1a\n")
            (repo_docs / "assets" / "stylesheets").mkdir(parents=True)
            (repo_docs / "assets" / "stylesheets" / "extra.css").write_text(
                ".md-grid { max-width: min(96vw, 2200px); }\n", encoding="utf-8"
            )

            home_raw = (
                "# GridLock Documentation Wiki (`v0.14.1`)\n\n"
                "Welcome to the **GridLock** documentation wiki, organized by reader goal.\n"
            )
            (wiki / "Home.md").write_text(home_raw, encoding="utf-8")
            (wiki / "Installation-and-Building.md").write_text("# Installation\n", encoding="utf-8")
            (wiki / "Registers-and-SIMD-Inspection.md").write_text("# Registers\n", encoding="utf-8")
            (wiki / "MPI-Message-Queue-Inspector.md").write_text("# MPI Queues\n", encoding="utf-8")
            (wiki / "Lua-API.md").write_text("# Lua API\n", encoding="utf-8")
            (wiki / "Plugin-C99-ABI.md").write_text("# C99 ABI\n", encoding="utf-8")
            (wiki / "Plugin-C99-ABI-Reference.md").write_text("# Legacy Stub\n", encoding="utf-8")
            (wiki / "Plugin-Lua-API.md").write_text("# Legacy Lua Stub\n", encoding="utf-8")
            (wiki / "Extra-Guide.md").write_text("# GridLock Extra Diagnostics\n", encoding="utf-8")
            base_cfg.write_text(
                "site_name: GridLock Documentation\n"
                "docs_dir: build_docs\n"
                "extra_css:\n"
                "  - assets/stylesheets/extra.css\n",
                encoding="utf-8",
            )

            cmd = [
                sys.executable,
                str(SCRIPT_PATH),
                "--wiki-dir",
                str(wiki),
                "--repo-docs-dir",
                str(repo_docs),
                "--out-dir",
                str(out),
                "--mkdocs-config-in",
                str(base_cfg),
                "--mkdocs-config-out",
                str(gen_cfg),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, check=False)
            self.assertEqual(res.returncode, 0, msg=res.stderr)

            # Source Home.md stays untouched.
            self.assertEqual((wiki / "Home.md").read_text(encoding="utf-8"), home_raw)

            # Staged index.md becomes a clean Material landing page with grid cards.
            idx = (out / "index.md").read_text(encoding="utf-8")
            self.assertIn("# GridLock Documentation (`v0.14.1`)", idx)
            self.assertNotIn("documentation wiki", idx.lower())
            self.assertIn('<div class="grid cards" markdown>', idx)
            self.assertIn("![GridLock Workspace Overview](screenshots/workspace_overview.png)", idx)
            self.assertIn("[Registers & SIMD Inspection](Registers-and-SIMD-Inspection.md)", idx)
            self.assertIn("[MPI Message Queue (MPIR)](MPI-Message-Queue-Inspector.md)", idx)

            # Generated mkdocs config has categorized nav, hides legacy stubs, preserves extra_css, and uses custom obsidian palette (no cyan).
            self.assertTrue((out / "assets" / "stylesheets" / "extra.css").is_file())
            merged = gen_cfg.read_text(encoding="utf-8")
            self.assertIn("extra_css:", merged)
            self.assertIn("assets/stylesheets/extra.css", merged)
            self.assertNotIn("cyan", merged.lower())
            self.assertNotIn("cyan", (REPO_ROOT / "mkdocs.yml").read_text(encoding="utf-8").lower())
            self.assertIn("  - Home: index.md", merged)
            self.assertIn("  - Getting Started:", merged)
            self.assertIn("  - User Guide & Debugging:", merged)
            self.assertIn("  - HPC & Parallel Analysis:", merged)
            self.assertIn("  - Plugin System (ABI v2.0):", merged)
            self.assertIn("  - Project & Reference:", merged)
            self.assertIn("      - Extra Diagnostics: Extra-Guide.md", merged)
            self.assertNotIn("Plugin-C99-ABI-Reference.md", merged)
            self.assertNotIn("Plugin-Lua-API.md", merged)


if __name__ == "__main__":
    unittest.main()
