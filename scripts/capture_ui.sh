#!/usr/bin/env bash
set -euo pipefail

ANNOTATE=0
LIVE_MODE=0
DOCS_MODE=1
OUTPUT_PATH="/tmp/gridlock_capture.png"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --annotate|-a)
            ANNOTATE=1
            DOCS_MODE=0
            shift
            ;;
        --live)
            LIVE_MODE=1
            DOCS_MODE=0
            shift
            ;;
        --docs)
            DOCS_MODE=1
            shift
            ;;
        *)
            OUTPUT_PATH="$1"
            DOCS_MODE=0
            shift
            ;;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

if [[ "${DOCS_MODE}" == "1" ]]; then
    if [[ -d "${PROJECT_ROOT}/builddir" ]]; then
        ninja -C "${PROJECT_ROOT}/builddir" gridlock_ui_tests gridlock
        UI_TESTS_BIN="${PROJECT_ROOT}/builddir/gridlock_ui_tests"
        GRIDLOCK_BIN="${PROJECT_ROOT}/builddir/gridlock"
    elif [[ -d "${PROJECT_ROOT}/build" ]]; then
        ninja -C "${PROJECT_ROOT}/build" gridlock_ui_tests gridlock
        UI_TESTS_BIN="${PROJECT_ROOT}/build/gridlock_ui_tests"
        GRIDLOCK_BIN="${PROJECT_ROOT}/build/gridlock"
    else
        echo "Error: builddir/ or build/ not found." >&2
        exit 1
    fi
    TMP_CFG_DIR="$(mktemp -d /tmp/gridlock_capture_cfg_XXXXXX)"
    trap 'rm -rf "${TMP_CFG_DIR}"' EXIT
    GRIDLOCK_TEST_CONFIG_DIR="${TMP_CFG_DIR}" GRIDLOCK_UPDATE_SCREENSHOTS=1 QT_QPA_PLATFORM=offscreen "${UI_TESTS_BIN}" testWorkstationProxyStyleAndUiShowcaseCapture
    # Capture one dedicated showcase shot of the developer Perf HUD while keeping all other screenshots HUD-free.
    GRIDLOCK_TEST_CONFIG_DIR="${TMP_CFG_DIR}" GRIDLOCK_SCREENSHOT_MODE=1 GRIDLOCK_CAPTURE_PERF_HUD=1 QT_QPA_PLATFORM=offscreen \
        "${GRIDLOCK_BIN}" --headless --perf-hud --capture-perf-hud --snapshot "${PROJECT_ROOT}/docs/screenshots/perf_hud.png"
    echo "Regenerated all documentation screenshots in ${PROJECT_ROOT}/docs/screenshots/"
    exit 0
fi

if [[ -x "${PROJECT_ROOT}/builddir/gridlock" ]]; then
    GRIDLOCK_BIN="${PROJECT_ROOT}/builddir/gridlock"
elif [[ -x "${PROJECT_ROOT}/build/gridlock" ]]; then
    GRIDLOCK_BIN="${PROJECT_ROOT}/build/gridlock"
else
    echo "Error: gridlock binary not found in builddir/ or build/." >&2
    exit 1
fi

RAW_IMG="${OUTPUT_PATH}"
if [[ "${ANNOTATE}" == "1" ]] || [[ "${GRIDLOCK_USE_SATTY:-0}" == "1" ]]; then
    RAW_IMG="$(mktemp /tmp/gridlock_raw_XXXXXX.png)"
fi

if [[ "${LIVE_MODE}" == "1" ]] && [[ -n "${WAYLAND_DISPLAY:-}" ]] && command -v grim >/dev/null 2>&1; then
    "${GRIDLOCK_BIN}" &
    APP_PID=$!
    sleep 1.5
    grim "${RAW_IMG}"
    kill "${APP_PID}" 2>/dev/null || true
    wait "${APP_PID}" 2>/dev/null || true
else
    QT_QPA_PLATFORM=offscreen "${GRIDLOCK_BIN}" --headless --snapshot "${RAW_IMG}"
fi

if [[ "${ANNOTATE}" == "1" ]] || [[ "${GRIDLOCK_USE_SATTY:-0}" == "1" ]]; then
    if [[ -n "${WAYLAND_DISPLAY:-}" ]] && command -v satty >/dev/null 2>&1; then
        satty --filename "${RAW_IMG}" --early-exit --output-filename "${OUTPUT_PATH}" || cp -f "${RAW_IMG}" "${OUTPUT_PATH}"
    else
        cp -f "${RAW_IMG}" "${OUTPUT_PATH}"
    fi
    rm -f "${RAW_IMG}"
fi

if [[ ! -s "${OUTPUT_PATH}" ]]; then
    echo "Error: Snapshot was not created or is empty at ${OUTPUT_PATH}" >&2
    exit 1
fi

echo "Captured UI snapshot to ${OUTPUT_PATH}"
