# GridLock Agent Instructions

Follow [agent.md](agent.md) and [CONTRIBUTING.md](CONTRIBUTING.md) for all architecture (pure C++23 + Qt6 Widgets only, zero QML, zero GPU / no `QRhiWidget`), style (strictly `< 950` lines per `.h`/`.hpp`/`.cpp`/`.c` file, Google C++ Style Guide, zero em-dashes), binary-compatible C99 Plugin ABI v2.1 (`include/gridlock/plugin_api.h`, `MAJOR == 2`), three-build-system registration (`BUILD.bazel`, `CMakeLists.txt`, `meson.build`), and headless Bazel verification (`bazel build //... && bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`) requirements.

## Documentation & Changelog Scope

1. **Feature Guides (`docs/`):** Add or update focused `.md` guides under `docs/` (and `README.md` if top-level capabilities changed). Do not edit external `hpcdebug.com` or Starlight site configs here, and do not modify `GridLock.wiki` or `tutorial/inspection_demo.cpp` unless explicitly requested.
2. **Link Formatting:** Inside `docs/*.md`, write links to sibling guides without the `.md` suffix (for example, `[Server Rack View](Server-Rack-View)`). Inside `README.md`, link to `docs/<Page>.md`.
3. **`CHANGELOG.md` Style:** Keep `[Unreleased]` entries to short 1-2 line user-facing bullets with zero em-dashes and zero internal `#xyz`, row, or audit references.
4. **Screenshots (`docs/screenshots/`):** Capture crisp `1600x960` offscreen renders under `QT_QPA_PLATFORM=offscreen` (using an isolated `GRIDLOCK_TEST_CONFIG_DIR`) whenever a new theme, dock, or dialog is introduced, embed via `screenshots/<name>.png`, and verify zero broken image paths.

## UI Testing Scope Policy (`tests/ui/`)

1. **Test Substantive Features & Safety Only:** Write tests for substantive features, multi-component workflows (debugger/MPI stepping, breakpoints, build/launch, split views, find/replace, editor ergonomics, session persistence), and crash, data-loss, or security regressions. Never weaken or delete existing assertions to force green.
2. **No Trivial Micro-UI Tests:** Do **not** add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.
3. **Keep `ui_tests` Fast (`< 35s` Headless):** Test cohesive workflows and prefer targeted widget fixtures or `acquireSharedMainWindow()` rather than booting a full `MainWindow` per minor UI adjustment.

## UI Layout Test Rules

1. **No Hardcoded Pixel Caps or Alignment Tolerances:** Do not add hardcoded pixel caps/floors (such as `<= 1180`, `<= 1260`, `>= 165`), fixed line-count viewport padding assumptions, or `<= 1..4` px alignment tolerances to unit/UI tests under `tests/`.
2. **Test Layout Invariants Instead:** Assert `qt_toolbar_ext_button` non-overflow, `<= parent/window width`, `QWIDGETSIZE_MAX` for uncapped panels, splitter ratios, `QFontMetrics::horizontalAdvance()` / `fontMetrics().height()` bounds, before/after font-scaling deltas, and viewport-height-derived line counts.
3. **Defer Exact Visual Alignment to E2E:** Reserve exact pixel/screenshot alignment checks for a pinned E2E visual harness rather than cross-distro headless unit/UI suites.

## MPI & CI Rules

1. **MPI Root-Safeguard Rule:** Never add `::geteuid() == 0` or `OMPI_ALLOW_RUN_AS_ROOT*` / `PRTE_ALLOW_RUN_AS_ROOT*` auto-injection in `src/`; keep those environment variables strictly in CI workflows or explicit user environment.
2. **CI Trigger Rule:** `.github/workflows/ci.yml` runs on `pull_request` (with docs/markdown `paths-ignore`) and `workflow_dispatch` rather than every `master` push, while `.github/workflows/release.yml` runs on Bazel via `workflow_dispatch` or `v*` tag push.
3. **Wall-Clock Timing Budgets:** Keep strict wall-clock latency budgets gated on optimized builds (`__OPTIMIZE__`) or dedicated `-c opt` benchmarks rather than unoptimized `fastbuild`/Debug unit tests.

## Release Version Checklist

Update every current version location below on each release (do not modify frozen Plugin ABI v2.x constants in `include/gridlock/plugin_api.h` or historical entries in `CHANGELOG.md`, `docs/Roadmap*.md`, and unit-test string fixtures):

1. **Build definitions (generate `src/core/VersionConfig.hpp` from `src/core/VersionConfig.hpp.in`):**
   - `CMakeLists.txt` (`project(... VERSION X.Y.Z)`)
   - `meson.build` (`project(... version : 'X.Y.Z')`)
   - `MODULE.bazel` (`module(... version = "X.Y.Z")`)
   - `bazel/common.bzl` (`GRIDLOCK_VERSION = "X.Y.Z"`)
2. **Application source version strings:**
   - `src/core/managers/ThemeManager.cpp` (QSS disk cache tag `:vX.Y.Z`)
   - `src/ui/docks/git/GitBranchesTagsRemotesTab.cpp` (tag prompt placeholder `e.g. vX.Y.Z`)
3. **Packaging, CI & release scripts:**
   - `flake.nix` (`version = "X.Y.Z";`)
   - `data/gridlock.metainfo.xml` (prepend a new `<release version="X.Y.Z" date="YYYY-MM-DD"/>` entry above prior releases)
   - `.github/workflows/release.yml` (manual dispatch version example)
   - `scripts/sync_wiki.sh` (`VERSION="${VERSION:-X.Y.Z}"` and roadmap line)
4. **Top-level & user documentation:**
   - `README.md` (release badge and current released version line)
   - `CONTRIBUTING.md` (intro version tag)
   - `docs/Installation-and-Building.md` (AppImage and `.deb` download/install example filenames)
   - `SECURITY.md` (update supported `X.Y.x` line on minor/major bumps only)
   - `mkdocs.yml` (verify `nav:` parity against all non-stub `docs/**/*.md` files)
   - `CHANGELOG.md` (promote `## [Unreleased]` under `## [X.Y.Z] - YYYY-MM-DD`, leaving an empty `## [Unreleased]` header above it)
5. **Pre-tag verification:**
   - Run `git grep -nE '<OLD_MAJOR>\.<OLD_MINOR>\.<OLD_PATCH>' -- ':!CHANGELOG.md' ':!build*' ':!bazel-*'` and verify any remaining hits are strictly intentional historical records or test fixtures.
   - Always run the `mkdocs.yml` nav-parity check (`find docs -type f -name '*.md' | sort` vs `mkdocs.yml` `nav:`), `python3 scripts/validate_docs.py`, and `python3 -m unittest tests/scripts/test_prepare_mkdocs_from_wiki.py` on every release.
