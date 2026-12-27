# GridLock E2E Harness (Phase 0 Feasibility & Inventory Audit)

**Release eligibility:** `DISABLED (Phase 0 feasibility only)`

This directory contains the Phase 0 feasibility probe, independently authored fixtures/expected byte files, and inventory audit for external desktop E2E testing of the unchanged GridLock binary.

## 1. Audited Candidate & Launch Facts
- **Bazel target:** `//:gridlock` (`bazel-bin/gridlock`)
- **Single-instance behavior:** GridLock does **not** use a `QLocalServer` / `QSharedMemory` single-instance lock (`src/main.cpp`). Launching a second instance starts an independent process rather than forwarding to an existing window.
- **Profile / config isolation:** Pass `--config-dir <dir>` together with private `HOME`, `XDG_CONFIG_HOME`, `XDG_CACHE_HOME`, `XDG_DATA_HOME`, and `XDG_RUNTIME_DIR` (`src/main.cpp`, `src/core/managers/ConfigManager.cpp`).
- **Positional file opening:** Passing a readable `.cpp` file path on the CLI opens it directly in the editor; missing or unreadable targets fail fast with exit code `1`.

## 2. Verified UI Routes, Shortcuts & Exit Prompts
- **File menu (`menuFile`, `src/ui/mainwindow/MainWindow.cpp`):**
  - `Open Source File...` (`actionOpenSourceFile`, `Ctrl+O`)
  - `Quick Open File...` (`actionQuickOpen`, `Ctrl+P`)
  - `Save Source File` (`actionSaveSourceFile`, `Ctrl+S`)
  - `Save All` (`Ctrl+Shift+S`)
  - `Exit` (`actionExit`, `Ctrl+Q`)
- **Edit menu (`menuEdit`, `src/ui/mainwindow/MainWindow.cpp`):**
  - `Undo` (`Ctrl+Z`), `Redo` (`Ctrl+Shift+Z` / `Ctrl+Y`), `Toggle Comment` (`Ctrl+/` -> `SourceCodeView::toggleLineComment()` -> `LineCommentAction("//")`)
- **Close / Unsaved Prompts (`src/ui/mainwindow/MainWindowLifecycle.cpp`):**
  - Modified tabs trigger `confirmCloseAllModifiedTabs()`.
  - Clean close on interactive platforms (non-`offscreen`) triggers `#exitConfirmDialog` (`QMessageBox` `"Quit GridLock"`, default button `Yes`, checkbox `#exitConfirmDontShowAgainCheck` with accessible name `"Do not show exit confirmation again"`) when `confirmQuitEnabled()` is true (default on a fresh profile).

## 3. AT-SPI Accessibility Findings
- `EditorViewport` (`src/ui/editor/EditorViewport.cpp`) is a custom-painted `QWidget` (`QPainter` over `PieceTable` / `TextLayoutCache`) without a `QAccessibleTextInterface` implementation.
- External AT-SPI clients (`pyatspi`, `gi.repository.Atspi`) **cannot** inspect document buffer text directly from `EditorViewport`; independent on-disk whole-file byte comparison after UI Save is required.
- `SourceCodeView` / `EditorViewport` do not currently assign custom `setAccessibleName(...)` labels (only popover buttons such as `GitGutterPopovers` and `LspSignaturePopup` do).
- In a bare isolated `Xvfb` + `dbus-daemon` + `at-spi-bus-launcher` session without full desktop session `org.a11y.Bus` activation, `Atspi.get_desktop(0)` reported `observable_apps: []` (`matched_app: false`, `editor_text_observable: false`), reinforcing that window/PID verification via `xdotool` plus independent on-disk byte verification is the required Phase 0 oracle.

## 4. Verified Live Phase 0 Results
- **Positive smoke run (`expected/comment_commented.cpp`):** `PASS` (exit `0`, `82` bytes, `sha256=a15d3096bcbd786fa8ff15a7b7c827395746dad3872df53da7bd83e6abcc8756`) using `Edit -> Go to Line...` (`Ctrl+L`, `2`, `Return`), `Edit -> Toggle Comment` (`Ctrl+/`), `File -> Save Source File` (`Ctrl+S`), and `File -> Exit` (`Ctrl+Q`, `Return`).
- **Negative control run (`expected/comment_negative_wrong.cpp`):** `FAIL` as expected (exit `1`, rejected deliberate byte mismatch `42` vs `43`).
- **Teardown:** Zero leaked `Xvfb`, `openbox`, `dbus-daemon`, `at-spi-bus-launcher`, or `gridlock` processes.

## 4. Host Prerequisites & Commands
Required for the private X11 (`xcb`) desktop smoke run:
- `Xvfb` (`xorg-x11-server-Xvfb`)
- Lightweight X11 window manager (`openbox`, `fluxbox`, `matchbox-window-manager`, or `twm`)
- `xdotool`, `dbus-run-session`, `python3`, `libqxcb.so`, and `pyatspi` or `gi.repository.Atspi`

```bash
# Check candidate SHA-256 and host prerequisites
python3 tests/e2e/phase0_probe.py --probe-only

# Verify positive and negative byte-comparison controls
python3 tests/e2e/phase0_probe.py --verify-comparator

# Run full private-Xvfb positive smoke test (requires Xvfb + lightweight X11 WM)
python3 tests/e2e/phase0_probe.py \
  --fixture tests/e2e/fixtures/comment.cpp \
  --expected tests/e2e/expected/comment_commented.cpp

# Run negative control (must exit non-zero)
python3 tests/e2e/phase0_probe.py \
  --fixture tests/e2e/fixtures/comment.cpp \
  --expected tests/e2e/expected/comment_negative_wrong.cpp
```

## Verification

Build the unchanged `gridlock` binary with any of the supported build systems, then run `tests/e2e/phase0_probe.py`:

- **Bazel:** `bazel build //...` (compile check; Phase 0 external desktop E2E harness is manual (`python3 tests/e2e/phase0_probe.py`) and not registered in `BUILD.bazel`, CMake, or Meson; build the candidate binary first via `bazel build //:gridlock`)
- **CMake (CTest):** `cmake --build build --target gridlock && python3 tests/e2e/phase0_probe.py --probe-only`
- **Meson:** `meson compile -C builddir gridlock && python3 tests/e2e/phase0_probe.py --probe-only`
