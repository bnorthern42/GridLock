"""Unit and staging tests for scripts/build_deb.sh."""

from __future__ import annotations

import hashlib
import os
import pathlib
import stat
import subprocess
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT_PATH = REPO_ROOT / "scripts" / "build_deb.sh"


def _create_mock_destdir(root: pathlib.Path) -> pathlib.Path:
    dest = root / "mock_destdir"
    (dest / "usr" / "bin").mkdir(parents=True)
    (dest / "usr" / "lib" / "gridlock").mkdir(parents=True)
    (dest / "usr" / "include" / "gridlock").mkdir(parents=True)
    (dest / "usr" / "share" / "applications").mkdir(parents=True)
    (dest / "usr" / "bin" / "gridlock").write_bytes(b"\x7fELFmockbinary" + b"\x00" * 4096)
    (dest / "usr" / "bin" / "gridlock").chmod(0o755)
    (dest / "usr" / "lib" / "gridlock" / "libgridlock_lua.so").write_bytes(b"\x7fELFmockso")
    (dest / "usr" / "include" / "gridlock" / "plugin_api.h").write_text("/* abi */\n", encoding="utf-8")
    (dest / "usr" / "share" / "applications" / "gridlock.desktop").write_text(
        "[Desktop Entry]\nName=GridLock\nExec=gridlock\nType=Application\n", encoding="utf-8"
    )
    return dest


class TestBuildDebScript(unittest.TestCase):
    def test_stage_only_generates_valid_debian_control_and_permissions(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            mock_dest = _create_mock_destdir(root)
            out_dir = root / "dist"
            stage_dir = root / "stage"

            res = subprocess.run(
                [
                    "bash",
                    str(SCRIPT_PATH),
                    "--destdir",
                    str(mock_dest),
                    "--stage-dir",
                    str(stage_dir),
                    "--out-dir",
                    str(out_dir),
                    "--version",
                    "v0.14.1",
                    "--arch",
                    "amd64",
                    "--stage-only",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(res.returncode, 0, msg=res.stderr + res.stdout)

            debian_dir = stage_dir / "DEBIAN"
            control_path = debian_dir / "control"
            postinst_path = debian_dir / "postinst"
            postrm_path = debian_dir / "postrm"
            self.assertTrue(debian_dir.is_dir())
            self.assertTrue(control_path.is_file())
            self.assertTrue(postinst_path.is_file())
            self.assertTrue(postrm_path.is_file())

            self.assertEqual(stat.S_IMODE(debian_dir.stat().st_mode), 0o755)
            self.assertEqual(stat.S_IMODE(control_path.stat().st_mode), 0o644)
            self.assertEqual(stat.S_IMODE(postinst_path.stat().st_mode), 0o755)
            self.assertEqual(stat.S_IMODE(postrm_path.stat().st_mode), 0o755)

            control = control_path.read_text(encoding="utf-8")
            self.assertIn("Package: gridlock\n", control)
            self.assertIn("Version: 0.14.1\n", control)
            self.assertIn("Architecture: amd64\n", control)
            self.assertIn("Section: devel\n", control)
            self.assertIn("Priority: optional\n", control)
            self.assertIn("Homepage: https://bnorthern42.github.io/GridLock/\n", control)
            self.assertIn("Maintainer:", control)
            self.assertIn("Installed-Size:", control)
            self.assertIn("Depends:", control)
            self.assertIn("Description:", control)

    def test_deb_build_and_sha256_generation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            mock_dest = _create_mock_destdir(root)
            out_dir = root / "dist"
            stage_dir = root / "stage"

            # Provide a minimal dpkg-deb stub on PATH when running on non-Debian hosts (e.g. Fedora).
            env = os.environ.copy()
            if subprocess.run(["bash", "-c", "command -v dpkg-deb"], capture_output=True).returncode != 0:
                fake_bin = root / "fake_bin"
                fake_bin.mkdir()
                stub = fake_bin / "dpkg-deb"
                stub.write_text(
                    "#!/usr/bin/env bash\n"
                    "set -euo pipefail\n"
                    "out=\"${@: -1}\"\n"
                    "printf '!<arch>\\ndebian-binary   ' > \"$out\"\n",
                    encoding="utf-8",
                )
                stub.chmod(0o755)
                env["PATH"] = f"{fake_bin}:{env.get('PATH', '')}"

            res = subprocess.run(
                [
                    "bash",
                    str(SCRIPT_PATH),
                    "--destdir",
                    str(mock_dest),
                    "--stage-dir",
                    str(stage_dir),
                    "--out-dir",
                    str(out_dir),
                    "--version",
                    "v0.14.1",
                    "--arch",
                    "amd64",
                ],
                capture_output=True,
                text=True,
                env=env,
                check=False,
            )
            self.assertEqual(res.returncode, 0, msg=res.stderr + res.stdout)

            deb_file = out_dir / "gridlock_0.14.1_amd64.deb"
            sha_file = out_dir / "gridlock_0.14.1_amd64.deb.sha256"
            self.assertTrue(deb_file.is_file())
            self.assertTrue(sha_file.is_file())

            expected_hex = hashlib.sha256(deb_file.read_bytes()).hexdigest()
            sha_text = sha_file.read_text(encoding="utf-8").strip()
            self.assertIn(expected_hex, sha_text)
            self.assertIn("gridlock_0.14.1_amd64.deb", sha_text)


if __name__ == "__main__":
    unittest.main()
