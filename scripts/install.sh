#!/usr/bin/env bash
set -euo pipefail

# GridLock auto-detecting system & Spack installer.
# Supports Fedora/RHEL (dnf), Ubuntu/Debian (apt-get), Arch/CachyOS (pacman),
# openSUSE (zypper), and HPC clusters via Spack (scripts/spack_env.sh).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

MODE="full"
PREFIX="${HOME}/.local"
BACKEND="auto"  # auto | spack | system
SPACK_INSTALL=0
NO_DEPS=0
DRY_RUN=0
JOBS="$(nproc 2>/dev/null || echo 4)"

usage() {
    cat << 'EOF'
Usage: scripts/install.sh [OPTIONS]

Install GridLock from source using system packages or Spack.

Options:
  --mode <full|lite>   Build full workstation features (default) or lite headless/minimal build
                       (lite disables -Dsql, -Dsvg, -Dqtermwidget and skips optional heavy deps)
  --prefix <dir>       Installation prefix (default: $HOME/.local; rootless when user-writable)
  --spack              Force Spack toolchain loading via scripts/spack_env.sh
  --system             Force native Linux package manager even if SPACK_ROOT is set
  --spack-install      Attempt 'spack install' for any missing entries in SPACK_SPECS
  --no-deps            Skip package-manager/Spack installation and use existing environment tools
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
        --spack-install) SPACK_INSTALL=1; BACKEND="spack"; shift ;;
        --no-deps) NO_DEPS=1; shift ;;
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

case "${MODE}" in
    full|lite) ;;
    *)
        echo "ERROR: Unsupported --mode '${MODE}'. Expected 'full' or 'lite'." >&2
        exit 1
        ;;
esac

if ! [[ "${JOBS}" =~ ^[0-9]+$ ]] || [[ "${JOBS}" -lt 1 ]]; then
    echo "ERROR: --jobs must be a positive integer (got '${JOBS}')." >&2
    exit 1
fi

detect_pkg_manager() {
    local os_id=""
    local os_like=""
    if [[ -r /etc/os-release ]]; then
        os_id="$(. /etc/os-release && echo "${ID:-}")"
        os_like="$(. /etc/os-release && echo "${ID_LIKE:-}")"
    fi
    local combined="${os_id} ${os_like}"
    combined="${combined,,}"

    if echo "${combined}" | grep -qE '\b(fedora|rhel|rocky|almalinux|centos|ultramarine)\b' && command -v dnf >/dev/null 2>&1; then
        echo "dnf"
    elif echo "${combined}" | grep -qE '\b(debian|ubuntu|pop|linuxmint)\b' && command -v apt-get >/dev/null 2>&1; then
        echo "apt-get"
    elif echo "${combined}" | grep -qE '\b(arch|cachyos|endeavouros|manjaro)\b' && command -v pacman >/dev/null 2>&1; then
        echo "pacman"
    elif echo "${combined}" | grep -qE '\b(opensuse|suse|sles)\b' && command -v zypper >/dev/null 2>&1; then
        echo "zypper"
    elif command -v dnf >/dev/null 2>&1; then
        echo "dnf"
    elif command -v apt-get >/dev/null 2>&1; then
        echo "apt-get"
    elif command -v pacman >/dev/null 2>&1; then
        echo "pacman"
    elif command -v zypper >/dev/null 2>&1; then
        echo "zypper"
    else
        echo "none"
    fi
}

PKG_MGR="$(detect_pkg_manager)"
if [[ "${BACKEND}" == "auto" ]]; then
    if [[ -n "${SPACK_ROOT:-}" ]]; then
        BACKEND="spack"
    elif [[ "${PKG_MGR}" == "none" ]] && command -v spack >/dev/null 2>&1; then
        BACKEND="spack"
    else
        BACKEND="system"
    fi
fi

echo "=== GridLock Installer ==="
echo "  Repository : ${ROOT_DIR}"
echo "  Mode       : ${MODE}"
echo "  Prefix     : ${PREFIX}"
echo "  Backend    : ${BACKEND} (detected system pkg manager: ${PKG_MGR})"
echo "  Jobs       : ${JOBS}"
echo "  Dry Run    : ${DRY_RUN}"

install_system_deps() {
    case "${PKG_MGR}" in
        dnf)
            local pkgs=(gcc-c++ cmake meson ninja-build pkgconf-pkg-config git qt6-qtbase-devel gdb binutils)
            if [[ "${MODE}" == "full" ]]; then
                pkgs+=(clang clang-tools-extra qt6-qtdeclarative-devel qt6-qtsvg-devel qt6-qttools-devel qt6-qtwayland-devel qtermwidget-qt6-devel tomlplusplus-devel sqlite-devel openmpi openmpi-devel elfutils patchelf xcb-util-cursor)
            fi
            run_root dnf install -y "${pkgs[@]}"
            if [[ "${MODE}" == "full" && -d /usr/lib64/openmpi/bin ]]; then
                export PATH="/usr/lib64/openmpi/bin:${PATH}"
            fi
            ;;
        apt-get)
            local pkgs=(build-essential g++ cmake meson ninja-build pkg-config git qt6-base-dev qt6-base-dev-tools qt6-declarative-dev gdb binutils)
            if [[ "${MODE}" == "full" ]]; then
                pkgs+=(clang clangd qt6-tools-dev qt6-tools-dev-tools qt6-wayland qt6-wayland-dev libqt6sql6-sqlite libqt6svg6-dev libsqlite3-dev openmpi-bin libopenmpi-dev elfutils libxcb-cursor0 libxcb-cursor-dev patchelf)
                if [[ "${DRY_RUN}" -eq 1 ]] || apt-cache show libqtermwidget6-dev >/dev/null 2>&1; then
                    pkgs+=(libqtermwidget6-dev)
                fi
            fi
            run_root apt-get update
            run_root env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "${pkgs[@]}"
            ;;
        pacman)
            local pkgs=(base-devel gcc meson ninja cmake pkgconf git qt6-base gdb binutils)
            if [[ "${MODE}" == "full" ]]; then
                pkgs+=(clang qt6-declarative qt6-svg qt6-tools qt6-wayland qtermwidget tomlplusplus sqlite openmpi elfutils patchelf xcb-util-cursor)
            fi
            run_root pacman -S --needed --noconfirm "${pkgs[@]}"
            ;;
        zypper)
            local pkgs=(gcc-c++ cmake meson ninja pkgconf-pkg-config git qt6-base-devel gdb binutils)
            if [[ "${MODE}" == "full" ]]; then
                pkgs+=(clang qt6-declarative-devel qt6-svg-devel qt6-tools-devel qt6-wayland-devel sqlite3-devel openmpi-devel patchelf)
            fi
            run_root zypper --non-interactive install "${pkgs[@]}"
            ;;
        none)
            echo "ERROR: No supported system package manager (dnf, apt-get, pacman, zypper) found." >&2
            echo "       Use '--spack' on HPC clusters or '--no-deps' with a pre-installed toolchain." >&2
            exit 1
            ;;
    esac
}

if [[ "${NO_DEPS}" -eq 0 ]]; then
    if [[ "${BACKEND}" == "spack" ]]; then
        if [[ "${DRY_RUN}" -eq 1 ]]; then
            if [[ "${SPACK_INSTALL}" -eq 1 ]]; then
                log_cmd bash "${SCRIPT_DIR}/spack_env.sh" --install-missing
            else
                log_cmd source "${SCRIPT_DIR}/spack_env.sh"
            fi
        else
            if [[ "${SPACK_INSTALL}" -eq 1 ]]; then
                bash "${SCRIPT_DIR}/spack_env.sh" --install-missing
            fi
            # shellcheck disable=SC1091
            source "${SCRIPT_DIR}/spack_env.sh"
        fi
    else
        install_system_deps
    fi
elif [[ "${BACKEND}" == "spack" ]]; then
    echo "Skipping Spack/system dependency installation (--no-deps)."
fi

cd "${ROOT_DIR}"

echo "Syncing Git submodules..."
run_cmd git submodule update --init --recursive

ACSS_SRC="${ROOT_DIR}/external/Qt-Advanced-Stylesheets"
ACSS_BUILD="${ACSS_SRC}/build"
echo "Configuring and building Qt-Advanced-Stylesheets into ${PREFIX}..."
run_cmd cmake -S "${ACSS_SRC}" -B "${ACSS_BUILD}" -GNinja \
    -DQT_VERSION_MAJOR=6 \
    -DACSS_BUILD_EXAMPLES=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
    -DCMAKE_INSTALL_LIBDIR=lib
run_cmd ninja -C "${ACSS_BUILD}" -j "${JOBS}"
if [[ -w "${PREFIX}" ]] || [[ ! -e "${PREFIX}" && -w "$(dirname "${PREFIX}")" ]] || [[ "${DRY_RUN}" -eq 1 ]]; then
    run_cmd ninja -C "${ACSS_BUILD}" install
else
    run_root ninja -C "${ACSS_BUILD}" install
fi

MESON_ARGS=(
    "--prefix=${PREFIX}"
    "--libdir=lib"
    "-Dbuildtype=release"
)
if [[ "${MODE}" == "lite" ]]; then
    MESON_ARGS+=("-Dsql=disabled" "-Dsvg=disabled" "-Dqtermwidget=disabled")
else
    MESON_ARGS+=("-Dsql=auto" "-Dsvg=auto" "-Dqtermwidget=auto")
fi

echo "Configuring Meson builddir (${MODE} mode)..."
if [[ -d "${ROOT_DIR}/builddir" ]]; then
    run_cmd meson setup "${ROOT_DIR}/builddir" --wipe "${MESON_ARGS[@]}"
else
    run_cmd meson setup "${ROOT_DIR}/builddir" "${MESON_ARGS[@]}"
fi

echo "Compiling GridLock with Ninja (-j ${JOBS})..."
run_cmd ninja -C "${ROOT_DIR}/builddir" -j "${JOBS}"

echo "Installing GridLock into ${PREFIX}..."
if [[ -w "${PREFIX}" ]] || [[ ! -e "${PREFIX}" && -w "$(dirname "${PREFIX}")" ]] || [[ "${DRY_RUN}" -eq 1 ]]; then
    run_cmd meson install -C "${ROOT_DIR}/builddir"
else
    run_root meson install -C "${ROOT_DIR}/builddir"
fi

echo ""
echo "GridLock (${MODE}) installed cleanly under ${PREFIX}."
if [[ ":${PATH}:" != *":${PREFIX}/bin:"* ]]; then
    echo "Tip: add '${PREFIX}/bin' to PATH to launch 'gridlock' directly:"
    echo "  export PATH=\"${PREFIX}/bin:\${PATH}\""
fi