#!/usr/bin/env python3
"""GridLock E2E Phase 0 Feasibility Probe.

Runs an external desktop smoke experiment against an unchanged GridLock binary
inside a fresh isolated XDG/HOME sandbox on a private X11 (Xvfb) display with a
lightweight window manager and isolated D-Bus/AT-SPI session.

Release eligibility: DISABLED (Phase 0 feasibility only).
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TIMEOUT_PROBE_S = 15.0
TIMEOUT_LAUNCH_S = 30.0
TIMEOUT_STEP_S = 5.0
TIMEOUT_CASE_S = 120.0
TIMEOUT_CLEANUP_S = 30.0

WM_CANDIDATES = (
    "openbox",
    "fluxbox",
    "matchbox-window-manager",
    "twm",
    "icewm",
    "xfwm4",
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def compare_exact_bytes(actual_path: Path, expected_path: Path) -> tuple[bool, str]:
    actual = actual_path.read_bytes()
    expected = expected_path.read_bytes()
    if actual == expected:
        return True, f"PASS: exact byte match ({len(actual)} bytes, sha256={sha256_file(actual_path)})"
    return (
        False,
        "FAIL: byte mismatch\n"
        f"  actual   ({len(actual)} B): {actual!r}\n"
        f"  expected ({len(expected)} B): {expected!r}",
    )


def detect_prerequisites() -> dict[str, str | None]:
    wm_path = None
    for cand in WM_CANDIDATES:
        found = shutil.which(cand)
        if found:
            wm_path = found
            break

    atspi_binding = None
    try:
        import pyatspi  # noqa: F401
        atspi_binding = "pyatspi"
    except Exception:
        try:
            import gi
            gi.require_version("Atspi", "2.0")
            from gi.repository import Atspi  # noqa: F401
            atspi_binding = "gi.repository.Atspi"
        except Exception:
            atspi_binding = None

    xcb_plugin = None
    for candidate in (
        "/usr/lib64/qt6/plugins/platforms/libqxcb.so",
        "/usr/lib/x86_64-linux-gnu/qt6/plugins/platforms/libqxcb.so",
        "/usr/lib/qt6/plugins/platforms/libqxcb.so",
    ):
        if Path(candidate).is_file():
            xcb_plugin = candidate
            break

    return {
        "Xvfb": shutil.which("Xvfb"),
        "xdotool": shutil.which("xdotool"),
        "dbus-run-session": shutil.which("dbus-run-session"),
        "window_manager": wm_path,
        "atspi_binding": atspi_binding,
        "qt_xcb_plugin": xcb_plugin,
    }


def terminate_pgroup(proc: subprocess.Popen[bytes] | None, label: str) -> None:
    if proc is None:
        return
    if proc.poll() is not None:
        return
    try:
        pgid = os.getpgid(proc.pid)
        os.killpg(pgid, signal.SIGTERM)
    except ProcessLookupError:
        return
    deadline = time.monotonic() + TIMEOUT_CLEANUP_S
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            return
        time.sleep(0.1)
    try:
        pgid = os.getpgid(proc.pid)
        os.killpg(pgid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    try:
        proc.wait(timeout=5.0)
    except subprocess.TimeoutExpired:
        print(f"WARNING: {label} did not exit cleanly after SIGKILL", file=sys.stderr)


def find_free_display() -> str:
    for num in range(90, 190):
        if not Path(f"/tmp/.X{num}-lock").exists() and not Path(f"/tmp/.X11-unix/X{num}").exists():
            return f":{num}"
    raise RuntimeError("No free X11 display number found in :90..:189")


def verify_active_window(env: dict[str, str], target_pid: int) -> str:
    res = subprocess.run(
        ["xdotool", "getactivewindow"],
        env=env,
        capture_output=True,
        text=True,
        timeout=TIMEOUT_STEP_S,
        check=True,
    )
    win_id = res.stdout.strip()
    pid_res = subprocess.run(
        ["xdotool", "getwindowpid", win_id],
        env=env,
        capture_output=True,
        text=True,
        timeout=TIMEOUT_STEP_S,
        check=True,
    )
    active_pid = int(pid_res.stdout.strip())
    if active_pid != target_pid:
        raise RuntimeError(
            f"Active window {win_id} belongs to PID {active_pid}, expected GridLock PID {target_pid}"
        )
    return win_id


def send_verified_key(env: dict[str, str], target_pid: int, key_spec: str) -> None:
    verify_active_window(env, target_pid)
    subprocess.run(
        ["xdotool", "key", "--clearmodifiers", key_spec],
        env=env,
        timeout=TIMEOUT_STEP_S,
        check=True,
    )


def probe_atspi_tree(app_name_substr: str = "gridlock") -> dict[str, object]:
    summary: dict[str, object] = {
        "observable_apps": [],
        "matched_app": False,
        "child_roles": [],
        "editor_text_observable": False,
    }
    try:
        import gi
        gi.require_version("Atspi", "2.0")
        from gi.repository import Atspi

        desktop = Atspi.get_desktop(0)
        for i in range(desktop.get_child_count()):
            app = desktop.get_child_at_index(i)
            if not app:
                continue
            name = app.get_name() or ""
            summary["observable_apps"].append(name)
            if app_name_substr.lower() in name.lower():
                summary["matched_app"] = True
                for j in range(min(app.get_child_count(), 20)):
                    child = app.get_child_at_index(j)
                    if child:
                        summary["child_roles"].append(f"{child.get_role_name()}:{child.get_name()}")
    except Exception as exc:
        summary["error"] = str(exc)
    return summary


def run_phase0_smoke(
    candidate: Path,
    fixture: Path,
    expected: Path,
    prereqs: dict[str, str | None],
) -> int:
    missing = [k for k in ("Xvfb", "xdotool", "dbus-run-session", "window_manager", "qt_xcb_plugin") if not prereqs[k]]
    if missing:
        print("BLOCKED: missing required host desktop prerequisites:")
        for item in missing:
            print(f"  - {item}")
        return 2

    case_start = time.monotonic()
    xvfb_proc: subprocess.Popen[bytes] | None = None
    wm_proc: subprocess.Popen[bytes] | None = None
    app_proc: subprocess.Popen[bytes] | None = None

    with tempfile.TemporaryDirectory(prefix="gridlock_e2e_phase0_") as sandbox_str:
        sandbox = Path(sandbox_str)
        work_file = sandbox / "work" / fixture.name
        work_file.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(fixture, work_file)

        env = os.environ.copy()
        for var in ("WAYLAND_DISPLAY", "GRIDLOCK_TEST_CONFIG_DIR", "GRIDLOCK_CONFIG_DIR"):
            env.pop(var, None)
        env["HOME"] = str(sandbox / "home")
        env["XDG_CONFIG_HOME"] = str(sandbox / "config")
        env["XDG_CACHE_HOME"] = str(sandbox / "cache")
        env["XDG_DATA_HOME"] = str(sandbox / "data")
        env["XDG_RUNTIME_DIR"] = str(sandbox / "runtime")
        for d in (env["HOME"], env["XDG_CONFIG_HOME"], env["XDG_CACHE_HOME"], env["XDG_DATA_HOME"], env["XDG_RUNTIME_DIR"]):
            Path(d).mkdir(parents=True, exist_ok=True)
        os.chmod(env["XDG_RUNTIME_DIR"], 0o700)

        display = find_free_display()
        env["DISPLAY"] = display
        env["QT_QPA_PLATFORM"] = "xcb"
        env["QT_ACCESSIBILITY"] = "1"
        env["GTK_MODULES"] = "gail:atk-bridge"

        try:
            xvfb_proc = subprocess.Popen(
                [prereqs["Xvfb"], display, "-screen", "0", "1600x960x24", "-nolisten", "tcp"],
                env=env,
                start_new_session=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            time.sleep(0.8)

            wm_proc = subprocess.Popen(
                [prereqs["window_manager"]],
                env=env,
                start_new_session=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            time.sleep(0.5)

            # Launch unchanged candidate binary with isolated config and positional fixture file.
            app_proc = subprocess.Popen(
                [
                    prereqs["dbus-run-session"],
                    "--",
                    str(candidate),
                    "--config-dir",
                    env["XDG_CONFIG_HOME"],
                    str(work_file),
                ],
                env=env,
                start_new_session=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )

            # Wait for GridLock window to appear and focus it.
            win_id = ""
            launch_deadline = time.monotonic() + TIMEOUT_LAUNCH_S
            while time.monotonic() < launch_deadline:
                search = subprocess.run(
                    ["xdotool", "search", "--onlyvisible", "--name", "GridLock"],
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=TIMEOUT_STEP_S,
                )
                ids = [line.strip() for line in search.stdout.splitlines() if line.strip()]
                if ids:
                    win_id = ids[0]
                    break
                time.sleep(0.25)
            if not win_id:
                raise RuntimeError("Timed out waiting for visible GridLock window on Xvfb")

            pid_out = subprocess.run(
                ["xdotool", "getwindowpid", win_id],
                env=env,
                capture_output=True,
                text=True,
                timeout=TIMEOUT_STEP_S,
                check=True,
            ).stdout.strip()
            gridlock_pid = int(pid_out)

            subprocess.run(
                ["xdotool", "windowactivate", "--sync", win_id],
                env=env,
                timeout=TIMEOUT_STEP_S,
                check=True,
            )
            time.sleep(0.4)

            # Record AT-SPI tree visibility.
            atspi_info = probe_atspi_tree("gridlock")
            print(f"AT-SPI probe: {atspi_info}")

            # Move cursor to line 2 (Down from line 1), toggle comment (Ctrl+/), save (Ctrl+S).
            send_verified_key(env, gridlock_pid, "Down")
            time.sleep(0.15)
            send_verified_key(env, gridlock_pid, "ctrl+slash")
            time.sleep(0.25)
            send_verified_key(env, gridlock_pid, "ctrl+s")
            time.sleep(0.4)

            # Close cleanly via Ctrl+Q + Return (confirms #exitConfirmDialog Yes default button).
            send_verified_key(env, gridlock_pid, "ctrl+q")
            time.sleep(0.35)
            subprocess.run(["xdotool", "key", "--clearmodifiers", "Return"], env=env, timeout=TIMEOUT_STEP_S)

            exit_code = app_proc.wait(timeout=TIMEOUT_CLEANUP_S)
            if exit_code != 0:
                print(f"FAIL: GridLock exited with non-zero status {exit_code}", file=sys.stderr)
                return 1

            ok, msg = compare_exact_bytes(work_file, expected)
            print(msg)
            if time.monotonic() - case_start > TIMEOUT_CASE_S:
                print("FAIL: case timeout exceeded", file=sys.stderr)
                return 1
            return 0 if ok else 1
        finally:
            terminate_pgroup(app_proc, "gridlock")
            terminate_pgroup(wm_proc, "window_manager")
            terminate_pgroup(xvfb_proc, "Xvfb")


def main() -> int:
    repo_root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description="GridLock E2E Phase 0 Feasibility Probe")
    parser.add_argument(
        "--candidate",
        type=Path,
        default=repo_root / "bazel-bin" / "gridlock",
        help="Path to unchanged GridLock candidate binary",
    )
    parser.add_argument(
        "--fixture",
        type=Path,
        default=repo_root / "tests" / "e2e" / "fixtures" / "comment.cpp",
        help="Input source fixture",
    )
    parser.add_argument(
        "--expected",
        type=Path,
        default=repo_root / "tests" / "e2e" / "expected" / "comment_commented.cpp",
        help="Independently authored expected output file",
    )
    parser.add_argument(
        "--probe-only",
        action="store_true",
        help="Print candidate SHA-256 and host prerequisite availability without launching GUI",
    )
    parser.add_argument(
        "--verify-comparator",
        action="store_true",
        help="Verify positive and negative byte-comparison controls against fixture/expected files",
    )
    args = parser.parse_args()

    candidate = args.candidate.resolve()
    if not candidate.is_file():
        print(f"ERROR: candidate binary not found: {candidate}", file=sys.stderr)
        return 1

    prereqs = detect_prerequisites()
    print(f"Candidate : {candidate}")
    print(f"SHA-256   : {sha256_file(candidate)}")
    print("Prerequisites:")
    for k, v in prereqs.items():
        print(f"  {k:18s}: {v or 'MISSING'}")

    if args.verify_comparator:
        exp_dir = repo_root / "tests" / "e2e" / "expected"
        pos_ok, pos_msg = compare_exact_bytes(args.fixture, exp_dir / "comment_original.cpp")
        neg_ok, neg_msg = compare_exact_bytes(exp_dir / "comment_commented.cpp", exp_dir / "comment_negative_wrong.cpp")
        print(f"Comparator positive control: {pos_msg}")
        print(f"Comparator negative control: {neg_msg}")
        if not pos_ok:
            return 1
        if neg_ok:
            print("FAIL: negative control unexpectedly matched!", file=sys.stderr)
            return 1
        print("PASS: negative control rejected deliberate byte mismatch as expected.")
        return 0

    if args.probe_only:
        missing = [k for k in ("Xvfb", "xdotool", "dbus-run-session", "window_manager", "qt_xcb_plugin") if not prereqs[k]]
        if missing:
            print(f"STATUS: BLOCKED (missing: {', '.join(missing)})")
            return 2
        print("STATUS: READY")
        return 0

    return run_phase0_smoke(candidate, args.fixture.resolve(), args.expected.resolve(), prereqs)


if __name__ == "__main__":
    raise SystemExit(main())
