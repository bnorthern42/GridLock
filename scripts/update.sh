#!/usr/bin/env bash
set -euo pipefail

# GridLock incremental updater: verifies clean tree (unless --force), pulls master,
# syncs submodules, rebuilds incrementally, optionally runs headless tests, and installs.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

MODE=""              # empty preserves existing builddir configuration; full | lite forces reconfigure
PREFIX="${HOME}/.local"
BACKEND="auto"       # auto | spack | system
NO_PULL=0
RUN_TESTS=0
FORCE=0
DRY_RUN=0
JOBS="$(nproc 2>/dev/null || echo 4)"

usage() {
    cat << 'EOF'
Usage: scripts/update.sh [OPTIONS]

Pull fast-forward updates, sync submodules, rebuild incrementally, and install GridLock.

Options:
  --mode <full|lite>   Force Meson feature mode ('full' or 'lite') and reconfigure
  --prefix <dir>       Installation prefix (default: $HOME/.local)
  --spack              Load cluster Spack toolchain via scripts/spack_env.sh before building
  --system             Use host system toolchain even if SPACK_ROOT is set
  --no-pull            Skip 'git pull --ff-only' and rebuild current checkout
  --test               Run 'QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs'
  --force              Allow update even with uncommitted tracked changes
  --jobs <N>           Parallel Ninja jobs (default: nproc)
  --dry-run            Print commands without executing them
  -h, --help           Show this help message and exit
EOF
}

log_cmd() {
    echo "+ $*"
}

run_cmd() {
    log_cmd "$@"
    if [[ "${DRY_RUN}" -eq 0 ]]; then
        "$@"
    fi
}

run_root() {
    if [[ "$(id -u)" -eq 0 ]]; then
        run_cmd "$@"
    elif command -v sudo >/dev/null 2>&1; then
        run_cmd sudo "$@"
    else
        echo "ERROR: Root privileges required to run: $*" >&2
        exit 1
    fi
}

while [[ "$#" -gt 0 ]]; do
    case "$1" in
        --mode)
            [[ "$#" -lt 2 ]] && { echo "ERROR: --mode requires an argument." >&2; exit 1; }
            MODE="$2"
            shift 2
            ;;
        --mode=*)
            MODE="${1#*=}"
            shift
            ;;
        --prefix)
            [[ "$#" -lt 2 ]] && { echo "ERROR: --prefix requires a directory." >&2; exit 1; }
            PREFIX="$2"
            shift 2
            ;;
        --prefix=*)
            PREFIX="${1#*=}"
            shift
            ;;
        --spack) BACKEND="spack"; shift ;;
        --system) BACKEND="system"; shift ;;
        --no-pull) NO_PULL=1; shift ;;
        --test) RUN_TESTS=1; shift ;;
        --force) FORCE=1; shift ;;
        --jobs)
            [[ "$#" -lt 2 ]] && { echo "ERROR: --jobs requires an integer." >&2; exit 1; }
            JOBS="$2"
            shift 2
            ;;
        --jobs=*)
            JOBS="${1#*=}"
            shift
            ;;
        --dry-run) DRY_RUN=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *)
            echo "ERROR: Unknown option '$1'. Run '$0 --help' for usage." >&2
            exit 1
            ;;
    esac
done

if [[ -n "${MODE}" && "${MODE}" != "full" && "${MODE}" != "lite" ]]; then
    echo "ERROR: Unsupported --mode '${MODE}'. Expected 'full' or 'lite'." >&2
    exit 1
fi

if ! [[ "${JOBS}" =~ ^[0-9]+$ ]] || [[ "${JOBS}" -lt 1 ]]; then
    echo "ERROR: --jobs must be a positive integer (got '${JOBS}')." >&2
    exit 1
fi

if [[ "${BACKEND}" == "auto" ]]; then
    if [[ -n "${SPACK_ROOT:-}" ]]; then
        BACKEND="spack"
    else
        BACKEND="system"
    fi
fi

cd "${ROOT_DIR}"

if [[ "${NO_PULL}" -eq 0 ]]; then
    if [[ "${FORCE}" -eq 0 ]]; then
        if ! git diff --quiet || ! git diff --cached --quiet; then
            echo "ERROR: Uncommitted tracked changes detected in ${ROOT_DIR}." >&2
            echo "       Commit/stash your changes or re-run with '--force' or '--no-pull'." >&2
            exit 1
        fi
    fi
    echo "Pulling fast-forward updates..."
    run_cmd git pull --ff-only
fi

echo "Synchronizing Git submodules..."
run_cmd git submodule update --init --recursive

if [[ "${BACKEND}" == "spack" ]]; then
    if [[ "${DRY_RUN}" -eq 1 ]]; then
        log_cmd source "${SCRIPT_DIR}/spack_env.sh"
    else
        # shellcheck disable=SC1091
        source "${SCRIPT_DIR}/spack_env.sh"
    fi
fi

ACSS_SRC="${ROOT_DIR}/external/Qt-Advanced-Stylesheets"
ACSS_BUILD="${ACSS_SRC}/build"
if [[ ! -f "${ACSS_BUILD}/build.ninja" ]]; then
    run_cmd cmake -S "${ACSS_SRC}" -B "${ACSS_BUILD}" -GNinja \
        -DQT_VERSION_MAJOR=6 \
        -DACSS_BUILD_EXAMPLES=OFF \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
        -DCMAKE_INSTALL_LIBDIR=lib
fi
run_cmd ninja -C "${ACSS_BUILD}" -j "${JOBS}"
if [[ -w "${PREFIX}" ]] || [[ ! -e "${PREFIX}" && -w "$(dirname "${PREFIX}")" ]] || [[ "${DRY_RUN}" -eq 1 ]]; then
    run_cmd ninja -C "${ACSS_BUILD}" install
else
    run_root ninja -C "${ACSS_BUILD}" install
fi

BUILD_DIR="${ROOT_DIR}/builddir"
MESON_ARGS=(
    "--prefix=${PREFIX}"
    "--libdir=lib"
    "-Dbuildtype=release"
)
if [[ "${MODE}" == "lite" ]]; then
    MESON_ARGS+=("-Dsql=disabled" "-Dsvg=disabled" "-Dqtermwidget=disabled" "-Dlua=disabled" "-Dplugin_playground=false")
elif [[ "${MODE}" == "full" ]]; then
    MESON_ARGS+=("-Dsql=auto" "-Dsvg=auto" "-Dqtermwidget=auto" "-Dlua=auto")
fi

if [[ ! -d "${BUILD_DIR}" ]]; then
    run_cmd meson setup "${BUILD_DIR}" "${MESON_ARGS[@]}"
elif [[ -n "${MODE}" ]]; then
    run_cmd meson setup "${BUILD_DIR}" --reconfigure "${MESON_ARGS[@]}"
fi

echo "Rebuilding GridLock incrementally (-j ${JOBS})..."
run_cmd ninja -C "${BUILD_DIR}" -j "${JOBS}"

if [[ "${RUN_TESTS}" -eq 1 ]]; then
    echo "Running headless Meson test suite..."
    run_cmd env QT_QPA_PLATFORM=offscreen meson test -C "${BUILD_DIR}" --print-errorlogs
fi

echo "Installing updated GridLock into ${PREFIX}..."
if [[ -w "${PREFIX}" ]] || [[ ! -e "${PREFIX}" && -w "$(dirname "${PREFIX}")" ]] || [[ "${DRY_RUN}" -eq 1 ]]; then
    run_cmd meson install -C "${BUILD_DIR}"
else
    run_root meson install -C "${BUILD_DIR}"
fi

echo "GridLock updated and installed cleanly under ${PREFIX}."