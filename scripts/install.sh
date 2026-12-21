#!/usr/bin/env bash
set -euo pipefail

# GridLock interactive TUI & non-interactive CLI source installer.
# Supports Fedora/RHEL (dnf), Ubuntu/Debian (apt-get), Arch/CachyOS (pacman),
# openSUSE (zypper), and HPC clusters via Spack (scripts/spack_env.sh).
# Supports Meson (canonical) and CMake build systems, granular feature flags,
# saved reconfiguration state, --doctor diagnostics, and --uninstall.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

# ---------------------------------------------------------------------------
# Color & formatting helpers (disabled automatically on non-TTY / NO_COLOR)
# ---------------------------------------------------------------------------
USE_COLOR=0
if [[ -t 1 ]] && [[ -z "${NO_COLOR:-}" ]]; then
    USE_COLOR=1
fi

c_bold()   { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[1m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }
c_cyan()   { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[36m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }
c_green()  { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[32m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }
c_yellow() { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[33m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }
c_red()    { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[31m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }
c_dim()    { if [[ "${USE_COLOR}" -eq 1 ]]; then printf '\033[2m%s\033[0m' "$*"; else printf '%s' "$*"; fi; }

# ---------------------------------------------------------------------------
# Default configuration state
# ---------------------------------------------------------------------------
ACTION="install"       # install | doctor | uninstall
PRESET="workstation"   # workstation | hpc | lite
MODE="full"            # full | lite
BUILD_SYSTEM="auto"    # auto | meson | cmake | bazel
PREFIX="${HOME}/.local"
BACKEND="auto"         # auto | spack | system
COMPILER="auto"        # auto | g++ | clang++ | mpicxx
BUILDTYPE="release"    # release | debugoptimized | debug
BUILD_DIR=""
SPACK_INSTALL=0
NO_DEPS=0
DRY_RUN=0
WIPE=0
ASSUME_YES=0
CLEAN_LEGACY=0
MIN_QT6_VER="6.5.0"
MIN_MESON_VER="1.3.0"
MIN_CMAKE_VER="3.25"
INTERACTIVE=0
REPLAY_CONFIG=0
JOBS="$(nproc 2>/dev/null || echo 4)"

# Granular feature toggles (auto | enabled | disabled; playground & tests: true | false)
FEAT_PLAYGROUND="false"
FEAT_TERMINAL="auto"
FEAT_SQL="auto"
FEAT_SVG="auto"
FEAT_CAPSTONE="auto"
FEAT_LIBDW="auto"
FEAT_LUA="auto"
FEAT_TREESITTER="auto"
FEAT_TESTS="true"

# Track explicit CLI overrides so --upgrade / --reconfigure can layer cleanly.
EXPLICIT_FLAGS=()
RAW_ARGC="$#"

usage() {
    cat << 'EOF'
Usage: scripts/install.sh [OPTIONS]

Build and install GridLock from source via interactive TUI or non-interactive CLI.
When run with no arguments on an interactive TTY (without --yes), launches the
interactive configuration wizard automatically.

Subcommands / Modes:
  -i, --interactive            Launch the interactive TUI configuration wizard
  -y, --yes                    Run non-interactively without confirmation prompts
      --doctor                 Run read-only environment & toolchain health diagnostics
      --uninstall              Remove installed GridLock binaries, libs, and desktop files
      --upgrade, --reconfigure Replay saved configuration from <build-dir>/install-config.env

Profile & Build System Options:
      --preset <workstation|hpc|lite>
                               Apply preset defaults (workstation=full, hpc=full+spack, lite=minimal)
      --mode <full|lite>       Build full workstation features (default) or headless/minimal lite build
      --build-system <auto|meson|cmake|bazel>
                               Select build system (default: auto -> meson)
      --buildtype <release|debugoptimized|debug>
                               Compiler optimization / debug-info profile (default: release)
      --compiler <auto|g++|clang++|mpicxx>
                               Select C++23 compiler toolchain (default: auto)
      --prefix <dir>           Installation prefix (default: $HOME/.local)
      --build-dir <dir>        Override build directory (default: builddir for Meson, build-cmake for CMake)
      --jobs <N>               Parallel Ninja jobs (default: nproc)
      --wipe                   Wipe existing build directory before reconfiguring

Feature Toggles (mapped to meson_options.txt / CMakeLists.txt):
      --with-playground / --without-playground   Plugin Playground tab (default: off)
      --with-terminal   / --without-terminal     qtermwidget6 embedded PTY terminal
      --with-sql        / --without-sql          Qt6::Sql offline Dash docsets
      --with-svg        / --without-svg          Qt6::Svg vector export/icons
      --with-capstone   / --without-capstone     Capstone multi-arch disassembler
      --with-libdw      / --without-libdw        elfutils libdw DWARF 4/5 reader
      --with-lua        / --without-lua          LuaJIT / Lua 5.4 plugin bridge
      --with-treesitter / --without-treesitter   Tree-sitter incremental syntax engine
      --with-tests      / --without-tests        Build CTest suites (CMake mode)

Dependency Backend Options:
      --spack                  Load HPC toolchain via scripts/spack_env.sh
      --system                 Force native Linux package manager (dnf/apt-get/pacman/zypper)
      --spack-install          Run 'spack install' for missing entries in SPACK_SPECS
      --no-deps                Skip package-manager/Spack dependency installation
      --clean-legacy           Remove stale GridLock installs in alternate prefixes (/usr/local vs ~/.local)
      --uninstall              Remove GridLock installation from --prefix and exit
      --dry-run                Print planned commands without modifying the system
  -h, --help                   Show this help message and exit

Examples:
  ./scripts/install.sh                                      # Launch interactive TUI wizard
  ./scripts/install.sh --yes --preset workstation           # Rootless ~/.local Meson install
  ./scripts/install.sh --yes --preset hpc --spack --prefix /opt/gridlock
  ./scripts/install.sh --yes --mode lite --without-playground --prefix ~/.local
  ./scripts/install.sh --doctor                             # Check toolchain & Qt6 health
  ./scripts/install.sh --uninstall --prefix ~/.local        # Cleanly remove installation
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

needs_root_for_path() {
    local target="$1"
    if [[ "$(id -u)" -eq 0 ]]; then
        return 1
    fi
    if [[ -e "${target}" ]]; then
        [[ ! -w "${target}" ]]
        return
    fi
    local parent
    parent="$(dirname "${target}")"
    while [[ ! -e "${parent}" && "${parent}" != "/" ]]; do
        parent="$(dirname "${parent}")"
    done
    [[ ! -w "${parent}" ]]
}

run_root() {
    if [[ "$(id -u)" -eq 0 ]]; then
        run_cmd "$@"
    elif command -v sudo >/dev/null 2>&1; then
        run_cmd sudo "$@"
    elif [[ "${DRY_RUN}" -eq 1 ]]; then
        log_cmd sudo "$@"
    else
        echo "ERROR: Root privileges required to run: $*" >&2
        exit 1
    fi
}

run_install_cmd() {
    if ! needs_root_for_path "${PREFIX}"; then
        run_cmd "$@"
    else
        run_root "$@"
    fi
}

apply_preset_defaults() {
    local p="$1"
    case "${p}" in
        workstation)
            PRESET="workstation"
            MODE="full"
            FEAT_TERMINAL="auto"
            FEAT_SQL="auto"
            FEAT_SVG="auto"
            FEAT_CAPSTONE="auto"
            FEAT_LIBDW="auto"
            FEAT_LUA="auto"
            FEAT_TREESITTER="auto"
            ;;
        hpc)
            PRESET="hpc"
            MODE="full"
            BACKEND="spack"
            FEAT_TERMINAL="disabled"
            FEAT_SQL="auto"
            FEAT_SVG="auto"
            FEAT_CAPSTONE="auto"
            FEAT_LIBDW="auto"
            FEAT_LUA="auto"
            FEAT_TREESITTER="auto"
            ;;
        lite)
            PRESET="lite"
            MODE="lite"
            FEAT_PLAYGROUND="false"
            FEAT_TERMINAL="disabled"
            FEAT_SQL="disabled"
            FEAT_SVG="disabled"
            FEAT_LUA="disabled"
            ;;
        *)
            echo "ERROR: Unsupported --preset '${p}'. Expected 'workstation', 'hpc', or 'lite'." >&2
            exit 1
            ;;
    esac
}

# ---------------------------------------------------------------------------
# Parse CLI arguments
# ---------------------------------------------------------------------------
parse_args() {
    while [[ "$#" -gt 0 ]]; do
        case "$1" in
            -i|--interactive) INTERACTIVE=1; shift ;;
            -y|--yes) ASSUME_YES=1; shift ;;
            --doctor) ACTION="doctor"; shift ;;
            --uninstall) ACTION="uninstall"; shift ;;
            --upgrade|--reconfigure) REPLAY_CONFIG=1; shift ;;
            --preset)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --preset requires an argument." >&2; exit 1; }
                apply_preset_defaults "$2"
                EXPLICIT_FLAGS+=("PRESET=$2")
                shift 2
                ;;
            --preset=*)
                apply_preset_defaults "${1#*=}"
                EXPLICIT_FLAGS+=("PRESET=${1#*=}")
                shift
                ;;
            --mode)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --mode requires an argument." >&2; exit 1; }
                MODE="$2"
                if [[ "${MODE}" == "lite" ]]; then
                    apply_preset_defaults "lite"
                elif [[ "${MODE}" != "full" ]]; then
                    echo "ERROR: Unsupported --mode '${MODE}'. Expected 'full' or 'lite'." >&2
                    exit 1
                fi
                EXPLICIT_FLAGS+=("MODE=${MODE}")
                shift 2
                ;;
            --mode=*)
                MODE="${1#*=}"
                if [[ "${MODE}" == "lite" ]]; then apply_preset_defaults "lite"; elif [[ "${MODE}" != "full" ]]; then
                    echo "ERROR: Unsupported --mode '${MODE}'. Expected 'full' or 'lite'." >&2; exit 1
                fi
                EXPLICIT_FLAGS+=("MODE=${MODE}")
                shift
                ;;
            --build-system)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --build-system requires an argument." >&2; exit 1; }
                BUILD_SYSTEM="$2"
                EXPLICIT_FLAGS+=("BUILD_SYSTEM=$2")
                shift 2
                ;;
            --build-system=*)
                BUILD_SYSTEM="${1#*=}"
                EXPLICIT_FLAGS+=("BUILD_SYSTEM=${BUILD_SYSTEM}")
                shift
                ;;
            --buildtype)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --buildtype requires an argument." >&2; exit 1; }
                BUILDTYPE="$2"
                EXPLICIT_FLAGS+=("BUILDTYPE=$2")
                shift 2
                ;;
            --buildtype=*)
                BUILDTYPE="${1#*=}"
                EXPLICIT_FLAGS+=("BUILDTYPE=${BUILDTYPE}")
                shift
                ;;
            --compiler)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --compiler requires an argument." >&2; exit 1; }
                COMPILER="$2"
                EXPLICIT_FLAGS+=("COMPILER=$2")
                shift 2
                ;;
            --compiler=*)
                COMPILER="${1#*=}"
                EXPLICIT_FLAGS+=("COMPILER=${COMPILER}")
                shift
                ;;
            --prefix)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --prefix requires a directory." >&2; exit 1; }
                PREFIX="$2"
                EXPLICIT_FLAGS+=("PREFIX=$2")
                shift 2
                ;;
            --prefix=*)
                PREFIX="${1#*=}"
                EXPLICIT_FLAGS+=("PREFIX=${PREFIX}")
                shift
                ;;
            --build-dir)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --build-dir requires a directory." >&2; exit 1; }
                BUILD_DIR="$2"
                EXPLICIT_FLAGS+=("BUILD_DIR=$2")
                shift 2
                ;;
            --build-dir=*)
                BUILD_DIR="${1#*=}"
                EXPLICIT_FLAGS+=("BUILD_DIR=${BUILD_DIR}")
                shift
                ;;
            --jobs)
                [[ "$#" -lt 2 ]] && { echo "ERROR: --jobs requires an integer." >&2; exit 1; }
                JOBS="$2"
                EXPLICIT_FLAGS+=("JOBS=$2")
                shift 2
                ;;
            --jobs=*)
                JOBS="${1#*=}"
                EXPLICIT_FLAGS+=("JOBS=${JOBS}")
                shift
                ;;
            --spack) BACKEND="spack"; EXPLICIT_FLAGS+=("BACKEND=spack"); shift ;;
            --system) BACKEND="system"; EXPLICIT_FLAGS+=("BACKEND=system"); shift ;;
            --spack-install) SPACK_INSTALL=1; BACKEND="spack"; EXPLICIT_FLAGS+=("BACKEND=spack" "SPACK_INSTALL=1"); shift ;;
            --no-deps) NO_DEPS=1; EXPLICIT_FLAGS+=("NO_DEPS=1"); shift ;;
            --wipe) WIPE=1; shift ;;
            --clean-legacy) CLEAN_LEGACY=1; shift ;;
            --dry-run) DRY_RUN=1; shift ;;
            --with-playground) FEAT_PLAYGROUND="true"; EXPLICIT_FLAGS+=("FEAT_PLAYGROUND=true"); shift ;;
            --without-playground) FEAT_PLAYGROUND="false"; EXPLICIT_FLAGS+=("FEAT_PLAYGROUND=false"); shift ;;
            --with-terminal) FEAT_TERMINAL="enabled"; EXPLICIT_FLAGS+=("FEAT_TERMINAL=enabled"); shift ;;
            --without-terminal) FEAT_TERMINAL="disabled"; EXPLICIT_FLAGS+=("FEAT_TERMINAL=disabled"); shift ;;
            --with-sql) FEAT_SQL="enabled"; EXPLICIT_FLAGS+=("FEAT_SQL=enabled"); shift ;;
            --without-sql) FEAT_SQL="disabled"; EXPLICIT_FLAGS+=("FEAT_SQL=disabled"); shift ;;
            --with-svg) FEAT_SVG="enabled"; EXPLICIT_FLAGS+=("FEAT_SVG=enabled"); shift ;;
            --without-svg) FEAT_SVG="disabled"; EXPLICIT_FLAGS+=("FEAT_SVG=disabled"); shift ;;
            --with-capstone) FEAT_CAPSTONE="enabled"; EXPLICIT_FLAGS+=("FEAT_CAPSTONE=enabled"); shift ;;
            --without-capstone) FEAT_CAPSTONE="disabled"; EXPLICIT_FLAGS+=("FEAT_CAPSTONE=disabled"); shift ;;
            --with-libdw) FEAT_LIBDW="enabled"; EXPLICIT_FLAGS+=("FEAT_LIBDW=enabled"); shift ;;
            --without-libdw) FEAT_LIBDW="disabled"; EXPLICIT_FLAGS+=("FEAT_LIBDW=disabled"); shift ;;
            --with-lua) FEAT_LUA="enabled"; EXPLICIT_FLAGS+=("FEAT_LUA=enabled"); shift ;;
            --without-lua) FEAT_LUA="disabled"; EXPLICIT_FLAGS+=("FEAT_LUA=disabled"); shift ;;
            --with-treesitter) FEAT_TREESITTER="enabled"; EXPLICIT_FLAGS+=("FEAT_TREESITTER=enabled"); shift ;;
            --without-treesitter) FEAT_TREESITTER="disabled"; EXPLICIT_FLAGS+=("FEAT_TREESITTER=disabled"); shift ;;
            --with-tests) FEAT_TESTS="true"; EXPLICIT_FLAGS+=("FEAT_TESTS=true"); shift ;;
            --without-tests) FEAT_TESTS="false"; EXPLICIT_FLAGS+=("FEAT_TESTS=false"); shift ;;
            -h|--help) usage; exit 0 ;;
            *)
                echo "ERROR: Unknown option '$1'. Run '$0 --help' for usage." >&2
                exit 1
                ;;
        esac
    done
}

parse_args "$@"

# ---------------------------------------------------------------------------
# Environment detection helpers
# ---------------------------------------------------------------------------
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

resolve_build_system() {
    local has_meson=0
    local has_cmake=0
    local has_bazel=0
    [[ -f "${ROOT_DIR}/meson.build" ]] && has_meson=1
    [[ -f "${ROOT_DIR}/CMakeLists.txt" ]] && has_cmake=1
    [[ -f "${ROOT_DIR}/BUILD.bazel" ]] && has_bazel=1

    case "${BUILD_SYSTEM}" in
        auto)
            if [[ "${has_bazel}" -eq 1 ]]; then
                BUILD_SYSTEM="bazel"
            elif [[ "${has_cmake}" -eq 1 ]]; then
                BUILD_SYSTEM="cmake"
            elif [[ "${has_meson}" -eq 1 ]]; then
                BUILD_SYSTEM="meson"
            else
                echo "ERROR: Neither BUILD.bazel, CMakeLists.txt, nor meson.build found in ${ROOT_DIR}." >&2
                exit 1
            fi
            ;;
        meson)
            if [[ "${has_meson}" -eq 0 ]]; then
                echo "ERROR: --build-system meson requested, but ${ROOT_DIR}/meson.build does not exist." >&2
                exit 1
            fi
            ;;
        cmake)
            if [[ "${has_cmake}" -eq 0 ]]; then
                echo "ERROR: --build-system cmake requested, but ${ROOT_DIR}/CMakeLists.txt does not exist." >&2
                exit 1
            fi
            ;;
        bazel)
            if [[ "${has_bazel}" -eq 0 ]]; then
                echo "ERROR: --build-system bazel requested, but ${ROOT_DIR}/BUILD.bazel does not exist." >&2
                exit 1
            fi
            ;;
        *)
            echo "ERROR: Unsupported --build-system '${BUILD_SYSTEM}'. Expected 'auto', 'meson', 'cmake', or 'bazel'." >&2
            exit 1
            ;;
    esac
}

resolve_build_dir() {
    if [[ -z "${BUILD_DIR}" ]]; then
        if [[ "${BUILD_SYSTEM}" == "cmake" ]]; then
            BUILD_DIR="${ROOT_DIR}/build-cmake"
        elif [[ "${BUILD_SYSTEM}" == "bazel" ]]; then
            BUILD_DIR="${ROOT_DIR}/bazel-bin"
        else
            BUILD_DIR="${ROOT_DIR}/builddir"
        fi
    elif [[ "${BUILD_DIR}" != /* ]]; then
        BUILD_DIR="${ROOT_DIR}/${BUILD_DIR}"
    fi
}

load_saved_config() {
    local cfg_file=""
    if [[ -n "${BUILD_DIR}" && -f "${BUILD_DIR}/install-config.env" ]]; then
        cfg_file="${BUILD_DIR}/install-config.env"
    elif [[ "${BUILD_SYSTEM}" == "cmake" && -f "${ROOT_DIR}/build-cmake/install-config.env" ]]; then
        cfg_file="${ROOT_DIR}/build-cmake/install-config.env"
    elif [[ -f "${ROOT_DIR}/builddir/install-config.env" ]]; then
        cfg_file="${ROOT_DIR}/builddir/install-config.env"
    elif [[ -f "${ROOT_DIR}/build-cmake/install-config.env" ]]; then
        cfg_file="${ROOT_DIR}/build-cmake/install-config.env"
    fi

    if [[ -z "${cfg_file}" ]]; then
        echo "WARNING: No saved install-config.env found under builddir/ or build-cmake/; using current flags." >&2
        return 0
    fi

    echo "Loading saved configuration from ${cfg_file}..."
    # shellcheck disable=SC1090
    source "${cfg_file}"

    # Re-apply explicit CLI overrides on top of saved config.
    local kv key val
    for kv in "${EXPLICIT_FLAGS[@]}"; do
        key="${kv%%=*}"
        val="${kv#*=}"
        case "${key}" in
            PRESET) apply_preset_defaults "${val}" ;;
            MODE) MODE="${val}" ;;
            BUILD_SYSTEM) BUILD_SYSTEM="${val}" ;;
            BUILDTYPE) BUILDTYPE="${val}" ;;
            COMPILER) COMPILER="${val}" ;;
            PREFIX) PREFIX="${val}" ;;
            BUILD_DIR) BUILD_DIR="${val}" ;;
            JOBS) JOBS="${val}" ;;
            BACKEND) BACKEND="${val}" ;;
            SPACK_INSTALL) SPACK_INSTALL="${val}" ;;
            NO_DEPS) NO_DEPS="${val}" ;;
            FEAT_PLAYGROUND) FEAT_PLAYGROUND="${val}" ;;
            FEAT_TERMINAL) FEAT_TERMINAL="${val}" ;;
            FEAT_SQL) FEAT_SQL="${val}" ;;
            FEAT_SVG) FEAT_SVG="${val}" ;;
            FEAT_CAPSTONE) FEAT_CAPSTONE="${val}" ;;
            FEAT_LIBDW) FEAT_LIBDW="${val}" ;;
            FEAT_LUA) FEAT_LUA="${val}" ;;
            FEAT_TREESITTER) FEAT_TREESITTER="${val}" ;;
            FEAT_TESTS) FEAT_TESTS="${val}" ;;
        esac
    done
}

save_config() {
    local cfg_file="${BUILD_DIR}/install-config.env"
    if [[ "${DRY_RUN}" -eq 1 ]]; then
        log_cmd "# write resolved config to ${cfg_file}"
        return 0
    fi
    mkdir -p "${BUILD_DIR}"
    {
        echo "# Generated by scripts/install.sh on $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
        printf 'PRESET=%q\n' "${PRESET}"
        printf 'MODE=%q\n' "${MODE}"
        printf 'BUILD_SYSTEM=%q\n' "${BUILD_SYSTEM}"
        printf 'PREFIX=%q\n' "${PREFIX}"
        printf 'BACKEND=%q\n' "${BACKEND}"
        printf 'COMPILER=%q\n' "${COMPILER}"
        printf 'BUILDTYPE=%q\n' "${BUILDTYPE}"
        printf 'BUILD_DIR=%q\n' "${BUILD_DIR}"
        printf 'SPACK_INSTALL=%q\n' "${SPACK_INSTALL}"
        printf 'NO_DEPS=%q\n' "${NO_DEPS}"
        printf 'JOBS=%q\n' "${JOBS}"
        printf 'FEAT_PLAYGROUND=%q\n' "${FEAT_PLAYGROUND}"
        printf 'FEAT_TERMINAL=%q\n' "${FEAT_TERMINAL}"
        printf 'FEAT_SQL=%q\n' "${FEAT_SQL}"
        printf 'FEAT_SVG=%q\n' "${FEAT_SVG}"
        printf 'FEAT_CAPSTONE=%q\n' "${FEAT_CAPSTONE}"
        printf 'FEAT_LIBDW=%q\n' "${FEAT_LIBDW}"
        printf 'FEAT_LUA=%q\n' "${FEAT_LUA}"
        printf 'FEAT_TREESITTER=%q\n' "${FEAT_TREESITTER}"
        printf 'FEAT_TESTS=%q\n' "${FEAT_TESTS}"
    } > "${cfg_file}"
}

# ---------------------------------------------------------------------------
# --doctor: Read-only environment & toolchain health diagnostics
# ---------------------------------------------------------------------------
run_doctor() {
    local pass_cnt=0
    local warn_cnt=0
    local fail_cnt=0

    doctor_row() {
        local status="$1"
        local label="$2"
        local detail="$3"
        local badge=""
        case "${status}" in
            OK)   badge="$(c_green '[  OK  ]')"; pass_cnt=$((pass_cnt + 1)) ;;
            WARN) badge="$(c_yellow '[ WARN ]')"; warn_cnt=$((warn_cnt + 1)) ;;
            FAIL) badge="$(c_red '[ FAIL ]')"; fail_cnt=$((fail_cnt + 1)) ;;
        esac
        printf '  %b  %-26s %s\n' "${badge}" "${label}" "${detail}"
    }

    check_cmd_ver() {
        local req="$1"
        local label="$2"
        local cmd="$3"
        local ver_flag="${4:---version}"
        if command -v "${cmd}" >/dev/null 2>&1; then
            local loc ver
            loc="$(command -v "${cmd}")"
            ver="$("${cmd}" "${ver_flag}" 2>/dev/null | head -n 1 || true)"
            doctor_row "OK" "${label}" "${ver:-found} (${loc})"
        elif [[ "${req}" == "required" ]]; then
            doctor_row "FAIL" "${label}" "not found on PATH"
        else
            doctor_row "WARN" "${label}" "optional; not found on PATH"
        fi
    }

    check_pkgcfg() {
        local req="$1"
        local label="$2"
        local mod="$3"
        if ! command -v pkg-config >/dev/null 2>&1 && ! command -v pkgconf >/dev/null 2>&1; then
            doctor_row "WARN" "${label}" "skipped (pkg-config missing)"
            return
        fi
        local pc="pkg-config"
        command -v pkg-config >/dev/null 2>&1 || pc="pkgconf"
        if PKG_CONFIG_PATH="${PREFIX}/lib/pkgconfig:${PREFIX}/lib64/pkgconfig:${PKG_CONFIG_PATH:-}" \
           "${pc}" --exists "${mod}" 2>/dev/null; then
            local ver
            ver="$(PKG_CONFIG_PATH="${PREFIX}/lib/pkgconfig:${PREFIX}/lib64/pkgconfig:${PKG_CONFIG_PATH:-}" \
                   "${pc}" --modversion "${mod}" 2>/dev/null || echo "found")"
            doctor_row "OK" "${label}" "${mod} ${ver}"
        elif [[ "${req}" == "required" ]]; then
            doctor_row "FAIL" "${label}" "${mod} not found via pkg-config"
        else
            doctor_row "WARN" "${label}" "${mod} not found (optional)"
        fi
    }

    echo ""
    echo "$(c_bold 'GridLock Environment Doctor')"
    echo "$(c_dim "  Repository : ${ROOT_DIR}")"
    echo "$(c_dim "  Prefix     : ${PREFIX}")"
    echo "$(c_dim "  Pkg Mgr    : $(detect_pkg_manager)")"
    echo ""

    echo "$(c_cyan 'Build Tools')"
    check_cmd_ver "required" "Meson" "meson" "--version"
    check_cmd_ver "required" "Ninja" "ninja" "--version"
    check_cmd_ver "required" "CMake" "cmake" "--version"
    if command -v pkg-config >/dev/null 2>&1; then
        check_cmd_ver "required" "pkg-config" "pkg-config" "--version"
    else
        check_cmd_ver "required" "pkgconf" "pkgconf" "--version"
    fi
    check_cmd_ver "required" "Git" "git" "--version"

    echo ""
    echo "$(c_cyan 'Compilers & MPI Toolchain')"
    if command -v g++ >/dev/null 2>&1; then
        check_cmd_ver "required" "GCC C++ (g++)" "g++" "--version"
    elif command -v clang++ >/dev/null 2>&1; then
        check_cmd_ver "required" "Clang C++ (clang++)" "clang++" "--version"
    else
        doctor_row "FAIL" "C++23 Compiler" "neither g++ nor clang++ found on PATH"
    fi
    if command -v clang++ >/dev/null 2>&1 && command -v g++ >/dev/null 2>&1; then
        check_cmd_ver "optional" "Clang C++ (clang++)" "clang++" "--version"
    fi
    local mpi_path="${PATH}"
    [[ -d /usr/lib64/openmpi/bin ]] && mpi_path="/usr/lib64/openmpi/bin:${mpi_path}"
    if PATH="${mpi_path}" command -v mpicxx >/dev/null 2>&1; then
        local mpicxx_loc
        mpicxx_loc="$(PATH="${mpi_path}" command -v mpicxx)"
        doctor_row "OK" "MPI C++ Wrapper (mpicxx)" "${mpicxx_loc}"
    else
        doctor_row "WARN" "MPI C++ Wrapper (mpicxx)" "not found (MPI debugging & PMPI sidecar optional)"
    fi
    if PATH="${mpi_path}" command -v mpirun >/dev/null 2>&1; then
        local mpirun_loc
        mpirun_loc="$(PATH="${mpi_path}" command -v mpirun)"
        doctor_row "OK" "MPI Launcher (mpirun)" "${mpirun_loc}"
    else
        doctor_row "WARN" "MPI Launcher (mpirun)" "not found on PATH"
    fi

    echo ""
    echo "$(c_cyan 'Qt6 & Optional Libraries')"
    check_pkgcfg "required" "Qt6 Core" "Qt6Core"
    check_pkgcfg "required" "Qt6 Widgets" "Qt6Widgets"
    check_pkgcfg "optional" "Qt6 Svg" "Qt6Svg"
    check_pkgcfg "optional" "Qt6 Sql" "Qt6Sql"
    check_pkgcfg "optional" "Qt6 Test" "Qt6Test"
    check_pkgcfg "optional" "qtermwidget6" "qtermwidget6"
    check_pkgcfg "optional" "elfutils libdw" "libdw"
    check_pkgcfg "optional" "LuaJIT" "luajit"

    echo ""
    echo "$(c_cyan 'Debugger Backends & Kernel Policy')"
    check_cmd_ver "required" "GDB" "gdb" "--version"
    check_cmd_ver "optional" "LLDB" "lldb" "--version"
    if [[ -r /proc/sys/kernel/yama/ptrace_scope ]]; then
        local ptrace_val
        ptrace_val="$(cat /proc/sys/kernel/yama/ptrace_scope 2>/dev/null || echo "?")"
        if [[ "${ptrace_val}" == "0" ]]; then
            doctor_row "OK" "Yama ptrace_scope" "0 (non-child PID attach permitted)"
        else
            doctor_row "WARN" "Yama ptrace_scope" "${ptrace_val} (PID attach restricted; fix: sudo sysctl -w kernel.yama.ptrace_scope=0)"
        fi
    else
        doctor_row "OK" "Yama ptrace_scope" "not restricted (file absent)"
    fi

    echo ""
    echo "$(c_cyan 'Install Prefix & PATH')"
    if [[ ":${PATH}:" == *":${PREFIX}/bin:"* ]]; then
        doctor_row "OK" "PATH contains PREFIX/bin" "${PREFIX}/bin"
    else
        doctor_row "WARN" "PATH contains PREFIX/bin" "${PREFIX}/bin not on PATH (add export PATH=\"${PREFIX}/bin:\$PATH\")"
    fi
    if [[ -x "${PREFIX}/bin/gridlock" ]]; then
        doctor_row "OK" "Installed binary" "${PREFIX}/bin/gridlock"
    else
        doctor_row "WARN" "Installed binary" "${PREFIX}/bin/gridlock not currently installed"
    fi

    echo ""
    printf 'Summary: %s passed, %s warnings, %s failed\n' \
        "$(c_green "${pass_cnt}")" "$(c_yellow "${warn_cnt}")" "$(c_red "${fail_cnt}")"
    if [[ "${fail_cnt}" -gt 0 ]]; then
        echo "Tip: run './scripts/install.sh' to install missing dependencies and build GridLock."
    fi
}

# ---------------------------------------------------------------------------
# --uninstall: Remove installed GridLock & Qt-Advanced-Stylesheets artifacts
# ---------------------------------------------------------------------------
remove_gridlock_from_prefix() {
    local target_prefix="$1"
    [[ -z "${target_prefix}" ]] && return 0

    local -a matched=()
    local p
    shopt -s nullglob
    local -a candidates=(
        "${target_prefix}/bin/gridlock"
        "${target_prefix}"/lib/libgridlock*
        "${target_prefix}"/lib64/libgridlock*
        "${target_prefix}"/lib/*/libgridlock*
        "${target_prefix}/lib/gridlock"
        "${target_prefix}/lib64/gridlock"
        "${target_prefix}"/lib/*/gridlock
        "${target_prefix}/include/gridlock"
        "${target_prefix}/share/gridlock"
        "${target_prefix}"/share/applications/*gridlock*.desktop
        "${target_prefix}"/share/icons/hicolor/*/apps/*gridlock*
        "${target_prefix}/share/pixmaps/gridlock.png"
        "${target_prefix}"/share/metainfo/*gridlock*
    )
    shopt -u nullglob

    for p in "${candidates[@]}"; do
        if [[ -e "${p}" || -L "${p}" ]]; then
            matched+=("${p}")
        fi
    done

    if [[ "${#matched[@]}" -eq 0 ]]; then
        echo "No GridLock artifacts found under ${target_prefix}."
        return 0
    fi

    echo "Matched GridLock artifacts under ${target_prefix}:"
    for p in "${matched[@]}"; do
        echo "  - ${p}"
    done

    if [[ "${ASSUME_YES}" -ne 1 && "${DRY_RUN}" -ne 1 ]]; then
        local reply
        read -r -p "Remove these ${#matched[@]} item(s) from ${target_prefix}? [y/N] " reply
        case "${reply}" in
            [yY]|[yY][eE][sS]) ;;
            *)
                echo "Skipped removal for ${target_prefix}."
                return 0
                ;;
        esac
    fi

    local use_sudo=0
    if [[ ! -w "${target_prefix}" ]]; then
        use_sudo=1
    fi

    for p in "${matched[@]}"; do
        if [[ "${DRY_RUN}" -eq 1 ]]; then
            if [[ "${use_sudo}" -eq 1 ]]; then
                log_cmd sudo rm -rf "${p}"
            else
                log_cmd rm -rf "${p}"
            fi
        else
            if [[ "${use_sudo}" -eq 1 ]]; then
                sudo rm -rf "${p}"
            else
                rm -rf "${p}"
            fi
        fi
    done

    if command -v update-desktop-database >/dev/null 2>&1 && [[ -d "${target_prefix}/share/applications" || "${DRY_RUN}" -eq 1 ]]; then
        if [[ "${DRY_RUN}" -eq 1 ]]; then
            if [[ "${use_sudo}" -eq 1 ]]; then
                log_cmd sudo update-desktop-database "${target_prefix}/share/applications"
            else
                log_cmd update-desktop-database "${target_prefix}/share/applications"
            fi
        else
            if [[ "${use_sudo}" -eq 1 ]]; then
                sudo update-desktop-database "${target_prefix}/share/applications" || true
            else
                update-desktop-database "${target_prefix}/share/applications" || true
            fi
        fi
    fi

    if command -v gtk-update-icon-cache >/dev/null 2>&1 && [[ -d "${target_prefix}/share/icons/hicolor" || "${DRY_RUN}" -eq 1 ]]; then
        if [[ "${DRY_RUN}" -eq 1 ]]; then
            if [[ "${use_sudo}" -eq 1 ]]; then
                log_cmd sudo gtk-update-icon-cache -f -t "${target_prefix}/share/icons/hicolor"
            else
                log_cmd gtk-update-icon-cache -f -t "${target_prefix}/share/icons/hicolor"
            fi
        else
            if [[ "${use_sudo}" -eq 1 ]]; then
                sudo gtk-update-icon-cache -f -t "${target_prefix}/share/icons/hicolor" || true
            else
                gtk-update-icon-cache -f -t "${target_prefix}/share/icons/hicolor" || true
            fi
        fi
    fi
}

run_uninstall() {
    echo "=== GridLock Uninstaller ==="
    echo "  Prefix      : ${PREFIX}"
    echo "  Clean Legacy: ${CLEAN_LEGACY}"
    echo "  Dry Run     : ${DRY_RUN}"

    if [[ "${CLEAN_LEGACY}" -eq 1 ]]; then
        remove_gridlock_from_prefix "/usr/local"
        remove_gridlock_from_prefix "${HOME}/.local"
        if [[ "${PREFIX}" != "/usr/local" && "${PREFIX}" != "${HOME}/.local" ]]; then
            remove_gridlock_from_prefix "${PREFIX}"
        fi
    else
        remove_gridlock_from_prefix "${PREFIX}"
    fi
}

# ---------------------------------------------------------------------------
# Reproducible CLI command preview generator
# ---------------------------------------------------------------------------
build_cli_equivalent() {
    local args=("./scripts/install.sh" "--yes")
    args+=("--preset" "${PRESET}")
    args+=("--build-system" "${BUILD_SYSTEM}")
    args+=("--buildtype" "${BUILDTYPE}")
    args+=("--prefix" "${PREFIX}")
    args+=("--jobs" "${JOBS}")
    [[ "${BACKEND}" == "spack" ]] && args+=("--spack")
    [[ "${BACKEND}" == "system" ]] && args+=("--system")
    [[ "${SPACK_INSTALL}" -eq 1 ]] && args+=("--spack-install")
    [[ "${NO_DEPS}" -eq 1 ]] && args+=("--no-deps")
    [[ "${WIPE}" -eq 1 ]] && args+=("--wipe")
    [[ "${COMPILER}" != "auto" ]] && args+=("--compiler" "${COMPILER}")
    [[ "${FEAT_PLAYGROUND}" == "true" ]] && args+=("--with-playground") || args+=("--without-playground")
    [[ "${FEAT_TERMINAL}" == "enabled" ]] && args+=("--with-terminal")
    [[ "${FEAT_TERMINAL}" == "disabled" ]] && args+=("--without-terminal")
    [[ "${FEAT_SQL}" == "enabled" ]] && args+=("--with-sql")
    [[ "${FEAT_SQL}" == "disabled" ]] && args+=("--without-sql")
    [[ "${FEAT_SVG}" == "enabled" ]] && args+=("--with-svg")
    [[ "${FEAT_SVG}" == "disabled" ]] && args+=("--without-svg")
    [[ "${FEAT_CAPSTONE}" == "enabled" ]] && args+=("--with-capstone")
    [[ "${FEAT_CAPSTONE}" == "disabled" ]] && args+=("--without-capstone")
    [[ "${FEAT_LIBDW}" == "enabled" ]] && args+=("--with-libdw")
    [[ "${FEAT_LIBDW}" == "disabled" ]] && args+=("--without-libdw")
    [[ "${FEAT_LUA}" == "enabled" ]] && args+=("--with-lua")
    [[ "${FEAT_LUA}" == "disabled" ]] && args+=("--without-lua")
    [[ "${FEAT_TREESITTER}" == "enabled" ]] && args+=("--with-treesitter")
    [[ "${FEAT_TREESITTER}" == "disabled" ]] && args+=("--without-treesitter")
    [[ "${BUILD_SYSTEM}" == "cmake" && "${FEAT_TESTS}" == "false" ]] && args+=("--without-tests")
    printf '%q ' "${args[@]}"
}

# ---------------------------------------------------------------------------
# Interactive TUI Wizard (gum -> whiptail -> pure-Bash ANSI fallback)
# ---------------------------------------------------------------------------
detect_tui_backend() {
    if [[ -n "${GRIDLOCK_TUI_BACKEND:-}" ]]; then
        echo "${GRIDLOCK_TUI_BACKEND}"
        return
    fi
    if command -v gum >/dev/null 2>&1; then
        echo "gum"
    elif command -v whiptail >/dev/null 2>&1; then
        echo "whiptail"
    else
        echo "ansi"
    fi
}

tui_choose() {
    local backend="$1"
    local title="$2"
    local default_val="$3"
    shift 3
    local options=("$@")

    if [[ "${backend}" == "gum" ]]; then
        gum choose --header "${title}" --selected "${default_val}" "${options[@]}"
        return
    elif [[ "${backend}" == "whiptail" ]]; then
        local menu_args=()
        local idx=1
        local opt
        for opt in "${options[@]}"; do
            menu_args+=("${opt}" "")
            idx=$((idx + 1))
        done
        whiptail --title "GridLock Installer" --menu "${title}" 16 70 "${#options[@]}" "${menu_args[@]}" 3>&1 1>&2 2>&3
        return
    fi

    echo "" >&2
    echo "$(c_cyan "${title}")" >&2
    local i=1
    local opt default_idx=1
    for opt in "${options[@]}"; do
        local marker=""
        if [[ "${opt}" == "${default_val}" ]]; then
            marker=" $(c_dim '[default]')"
            default_idx="${i}"
        fi
        printf '  %d) %s%b\n' "${i}" "${opt}" "${marker}" >&2
        i=$((i + 1))
    done
    local reply=""
    while true; do
        printf 'Select [1-%d] (default %d): ' "${#options[@]}" "${default_idx}" >&2
        read -r reply || reply=""
        [[ -z "${reply}" ]] && reply="${default_idx}"
        if [[ "${reply}" =~ ^[0-9]+$ ]] && [[ "${reply}" -ge 1 && "${reply}" -le "${#options[@]}" ]]; then
            echo "${options[$((reply - 1))]}"
            return 0
        fi
        echo "Please enter a number between 1 and ${#options[@]}." >&2
    done
}

tui_input() {
    local backend="$1"
    local prompt="$2"
    local default_val="$3"

    if [[ "${backend}" == "gum" ]]; then
        gum input --header "${prompt}" --value "${default_val}"
        return
    elif [[ "${backend}" == "whiptail" ]]; then
        whiptail --title "GridLock Installer" --inputbox "${prompt}" 10 70 "${default_val}" 3>&1 1>&2 2>&3
        return
    fi

    local reply=""
    printf '%s [%s]: ' "${prompt}" "${default_val}" >&2
    read -r reply || reply=""
    echo "${reply:-${default_val}}"
}

tui_confirm() {
    local backend="$1"
    local prompt="$2"
    local default_yes="${3:-1}"

    if [[ "${backend}" == "gum" ]]; then
        if [[ "${default_yes}" -eq 1 ]]; then
            gum confirm --default=true "${prompt}"
        else
            gum confirm --default=false "${prompt}"
        fi
        return $?
    elif [[ "${backend}" == "whiptail" ]]; then
        if [[ "${default_yes}" -eq 1 ]]; then
            whiptail --title "GridLock Installer" --yesno "${prompt}" 10 70
        else
            whiptail --title "GridLock Installer" --defaultno --yesno "${prompt}" 10 70
        fi
        return $?
    fi

    local hint="[Y/n]"
    [[ "${default_yes}" -eq 0 ]] && hint="[y/N]"
    local reply=""
    printf '%s %s: ' "${prompt}" "${hint}" >&2
    read -r reply || reply=""
    reply="${reply,,}"
    if [[ -z "${reply}" ]]; then
        [[ "${default_yes}" -eq 1 ]]
        return $?
    fi
    [[ "${reply}" == "y" || "${reply}" == "yes" ]]
}

run_interactive_wizard() {
    local tui
    tui="$(detect_tui_backend)"

    echo ""
    echo "$(c_bold '============================================================')"
    echo "$(c_bold '   GridLock Interactive Source Installer')"
    echo "$(c_dim  "   Repository: ${ROOT_DIR} | TUI backend: ${tui}")"
    echo "$(c_bold '============================================================')"

    # Step 1: Install Profile / Preset
    local preset_choice
    preset_choice="$(tui_choose "${tui}" "1/4 Select Install Profile / Preset:" \
        "Workstation Full (default - all desktop & MPI features)" \
        "Workstation Full (default - all desktop & MPI features)" \
        "HPC Cluster (Spack / Modules via scripts/spack_env.sh)" \
        "Headless / Minimal (Lite - disables SQL, SVG, qtermwidget, Lua)")" || exit 1
    case "${preset_choice}" in
        Workstation*) apply_preset_defaults "workstation" ;;
        HPC*)         apply_preset_defaults "hpc" ;;
        Headless*)    apply_preset_defaults "lite" ;;
    esac

    # Step 2: Build System
    local meson_avail="missing"
    local cmake_avail="missing"
    local bazel_avail="missing"
    command -v meson >/dev/null 2>&1 && meson_avail="available"
    command -v cmake >/dev/null 2>&1 && cmake_avail="available"
    (command -v bazelisk >/dev/null 2>&1 || command -v bazel >/dev/null 2>&1) && bazel_avail="available"
    local bs_options=()
    if [[ -f "${ROOT_DIR}/BUILD.bazel" ]]; then
        bs_options+=("bazel (canonical - BUILD.bazel, tool: ${bazel_avail})")
    fi
    if [[ -f "${ROOT_DIR}/CMakeLists.txt" ]]; then
        bs_options+=("cmake (supported - CMakeLists.txt, tool: ${cmake_avail})")
    fi
    if [[ -f "${ROOT_DIR}/meson.build" ]]; then
        bs_options+=("meson (supported - meson.build, tool: ${meson_avail})")
    fi
    local bs_choice
    bs_choice="$(tui_choose "${tui}" "2/4 Select Build System:" "${bs_options[0]}" "${bs_options[@]}")" || exit 1
    case "${bs_choice}" in
        cmake*) BUILD_SYSTEM="cmake" ;;
        meson*) BUILD_SYSTEM="meson" ;;
        *)      BUILD_SYSTEM="bazel" ;;
    esac

    # Step 3: Feature Toggles
    echo ""
    echo "$(c_cyan '3/4 Optional Feature Toggles (meson_options.txt / CMakeLists.txt)')"
    if tui_confirm "${tui}" "Enable Plugin Playground tab (-Dplugin_playground)?" 0; then
        FEAT_PLAYGROUND="true"
    else
        FEAT_PLAYGROUND="false"
    fi
    local def_full=1
    [[ "${MODE}" == "lite" ]] && def_full=0
    if tui_confirm "${tui}" "Enable Embedded PTY Terminal (-Dqtermwidget)?" "${def_full}"; then
        FEAT_TERMINAL="auto"
    else
        FEAT_TERMINAL="disabled"
    fi
    if tui_confirm "${tui}" "Enable Offline SQL/Dash Docsets (-Dsql)?" "${def_full}"; then
        FEAT_SQL="auto"
    else
        FEAT_SQL="disabled"
    fi
    if tui_confirm "${tui}" "Enable Qt6 SVG Vector Export (-Dsvg)?" "${def_full}"; then
        FEAT_SVG="auto"
    else
        FEAT_SVG="disabled"
    fi
    if [[ "${BUILD_SYSTEM}" == "cmake" ]]; then
        if tui_confirm "${tui}" "Build CTest test suites (-DGRIDLOCK_BUILD_TESTS)?" 1; then
            FEAT_TESTS="true"
        else
            FEAT_TESTS="false"
        fi
    fi

    # Step 4: Toolchain, Prefix & Jobs
    local comp_choice
    comp_choice="$(tui_choose "${tui}" "4/4 Select C++23 Compiler Toolchain:" "auto" "auto" "g++" "clang++" "mpicxx")" || exit 1
    COMPILER="${comp_choice}"

    local prefix_choice
    prefix_choice="$(tui_choose "${tui}" "Select Installation Prefix:" \
        "${HOME}/.local (rootless user install)" \
        "${HOME}/.local (rootless user install)" \
        "/usr/local (system-wide install, requires sudo)" \
        "Custom path...")" || exit 1
    case "${prefix_choice}" in
        "${HOME}/.local"*) PREFIX="${HOME}/.local" ;;
        "/usr/local"*)     PREFIX="/usr/local" ;;
        *)                 PREFIX="$(tui_input "${tui}" "Enter custom install prefix" "${PREFIX}")" ;;
    esac

    JOBS="$(tui_input "${tui}" "Parallel build jobs (nproc)" "${JOBS}")"
    if ! [[ "${JOBS}" =~ ^[0-9]+$ ]] || [[ "${JOBS}" -lt 1 ]]; then
        JOBS="$(nproc 2>/dev/null || echo 4)"
    fi

    # Summary & Confirmation
    resolve_build_system
    resolve_build_dir
    echo ""
    echo "$(c_bold '--- Configuration Summary ---')"
    echo "  Preset        : ${PRESET} (mode=${MODE})"
    echo "  Build System  : ${BUILD_SYSTEM} (build dir: ${BUILD_DIR})"
    echo "  Build Type    : ${BUILDTYPE}"
    echo "  Compiler      : ${COMPILER}"
    echo "  Install Prefix: ${PREFIX}"
    echo "  Parallel Jobs : ${JOBS}"
    echo "  Features      : playground=${FEAT_PLAYGROUND}, terminal=${FEAT_TERMINAL}, sql=${FEAT_SQL}, svg=${FEAT_SVG}, lua=${FEAT_LUA}"
    echo ""
    echo "  $(c_dim 'Non-interactive equivalent:')"
    echo "    $(build_cli_equivalent)"
    echo ""
    if ! tui_confirm "${tui}" "Proceed with installation?" 1; then
        echo "Installation cancelled by user."
        exit 0
    fi
}

# ---------------------------------------------------------------------------
# System & Spack dependency installation
# ---------------------------------------------------------------------------
install_system_deps() {
    case "${PKG_MGR}" in
        dnf)
            local qt6_ok=0 meson_ok=0 cmake_ok=0
            if command -v pkg-config >/dev/null 2>&1 && pkg-config --atleast-version="${MIN_QT6_VER}" Qt6Core Qt6Widgets 2>/dev/null; then
                if [[ "${FEAT_SVG}" == "disabled" ]] || pkg-config --atleast-version="${MIN_QT6_VER}" Qt6Svg 2>/dev/null; then
                    qt6_ok=1
                fi
            fi
            if command -v meson >/dev/null 2>&1; then
                local cur_meson
                cur_meson="$(meson --version 2>/dev/null | head -n1)"
                if [[ -n "${cur_meson}" && "$(printf '%s\n%s\n' "${MIN_MESON_VER}" "${cur_meson}" | sort -V | head -n1)" == "${MIN_MESON_VER}" ]]; then
                    meson_ok=1
                fi
            fi
            if command -v cmake >/dev/null 2>&1; then
                local cur_cmake
                cur_cmake="$(cmake --version 2>/dev/null | head -n1 | awk '{print $3}')"
                if [[ -n "${cur_cmake}" && "$(printf '%s\n%s\n' "${MIN_CMAKE_VER}" "${cur_cmake}" | sort -V | head -n1)" == "${MIN_CMAKE_VER}" ]]; then
                    cmake_ok=1
                fi
            fi

            local required_pkgs=(gcc-c++ cmake meson ninja-build pkgconf-pkg-config git qt6-qtbase-devel gdb binutils)
            local optional_pkgs=()
            if [[ "${MODE}" == "full" ]]; then
                required_pkgs+=(clang clang-tools-extra qt6-qtdeclarative-devel qt6-qtsvg-devel qt6-qttools-devel tomlplusplus-devel sqlite-devel openmpi openmpi-devel elfutils patchelf xcb-util-cursor)
                optional_pkgs+=(qt6-qtwayland-devel qtermwidget-qt6-devel)
            fi

            local missing_required=() missing_optional=() pkg
            for pkg in "${required_pkgs[@]}"; do
                [[ "${qt6_ok}" -eq 1 && "${pkg}" == qt6-* ]] && continue
                [[ "${meson_ok}" -eq 1 && "${pkg}" == "meson" ]] && continue
                [[ "${cmake_ok}" -eq 1 && "${pkg}" == "cmake" ]] && continue
                if ! rpm -q "$pkg" >/dev/null 2>&1; then
                    missing_required+=("$pkg")
                fi
            done
            for pkg in "${optional_pkgs[@]}"; do
                [[ "${qt6_ok}" -eq 1 && "${pkg}" == qt6-* ]] && continue
                if ! rpm -q "$pkg" >/dev/null 2>&1; then
                    missing_optional+=("$pkg")
                fi
            done

            if [[ ${#missing_required[@]} -eq 0 ]]; then
                echo "All required RPM packages are already satisfied."
            else
                run_root dnf install -y --skip-unavailable --no-best "${missing_required[@]}"
            fi
            if [[ ${#missing_optional[@]} -gt 0 ]]; then
                run_root dnf install -y --skip-unavailable --skip-broken --no-best "${missing_optional[@]}" || true
            fi
            if [[ "${MODE}" == "full" && -d /usr/lib64/openmpi/bin ]]; then
                export PATH="/usr/lib64/openmpi/bin:${PATH}"
            fi
            ;;
        apt-get)
            local pkgs=(build-essential g++ cmake meson ninja-build pkg-config git qt6-base-dev qt6-base-dev-tools qt6-declarative-dev libxkbcommon-dev gdb binutils)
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

# ---------------------------------------------------------------------------
# Desktop entry & icon installation under ${PREFIX}
# ---------------------------------------------------------------------------
install_desktop_integration() {
    local app_dir="${PREFIX}/share/applications"
    local icon_size icon_src

    if [[ -f "${ROOT_DIR}/data/gridlock.desktop" ]]; then
        run_install_cmd install -Dm644 "${ROOT_DIR}/data/gridlock.desktop" "${app_dir}/gridlock.desktop"
    fi
    for icon_size in 16 32 48 64 128 256 512; do
        icon_src="${ROOT_DIR}/resources/icons/hicolor/${icon_size}x${icon_size}/apps/gridlock.png"
        if [[ -f "${icon_src}" ]]; then
            run_install_cmd install -Dm644 "${icon_src}" \
                "${PREFIX}/share/icons/hicolor/${icon_size}x${icon_size}/apps/gridlock.png"
        fi
    done
    if [[ -f "${ROOT_DIR}/resources/icons/hicolor/128x128/apps/gridlock.png" ]]; then
        run_install_cmd install -Dm644 "${ROOT_DIR}/resources/icons/hicolor/128x128/apps/gridlock.png" \
            "${PREFIX}/share/pixmaps/gridlock.png"
    elif [[ -f "${ROOT_DIR}/resources/icon.png" ]]; then
        run_install_cmd install -Dm644 "${ROOT_DIR}/resources/icon.png" \
            "${PREFIX}/share/icons/hicolor/512x512/apps/gridlock.png"
    fi
    if [[ -f "${PREFIX}/share/icons/hicolor/scalable/apps/gridlock.svg" ]]; then
        run_install_cmd rm -f "${PREFIX}/share/icons/hicolor/scalable/apps/gridlock.svg"
    fi

    if command -v update-desktop-database >/dev/null 2>&1; then
        run_install_cmd update-desktop-database "${app_dir}" || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1 && [[ -d "${PREFIX}/share/icons/hicolor" || "${DRY_RUN}" -eq 1 ]]; then
        run_install_cmd gtk-update-icon-cache -f -t "${PREFIX}/share/icons/hicolor" || true
    fi
}

# ---------------------------------------------------------------------------
# Helper to map meson feature value (auto|enabled|disabled) to CMake (AUTO|ON|OFF)
# ---------------------------------------------------------------------------
meson_feat_to_cmake() {
    case "$1" in
        enabled)  echo "ON" ;;
        disabled) echo "OFF" ;;
        *)        echo "AUTO" ;;
    esac
}

# ---------------------------------------------------------------------------
# Main dispatch
# ---------------------------------------------------------------------------
if [[ "${ACTION}" == "doctor" ]]; then
    run_doctor
    exit 0
fi

if [[ "${ACTION}" == "uninstall" ]]; then
    run_uninstall
    exit 0
fi

if [[ "${REPLAY_CONFIG}" -eq 1 ]]; then
    load_saved_config
fi

# Auto-TTY fallback: launch interactive wizard if invoked with 0 args on a TTY and not --yes.
if [[ "${INTERACTIVE}" -eq 0 && "${ASSUME_YES}" -eq 0 && "${RAW_ARGC}" -eq 0 && -t 0 && -t 1 ]]; then
    INTERACTIVE=1
fi

if [[ "${INTERACTIVE}" -eq 1 ]]; then
    run_interactive_wizard
fi

# Validate options
case "${MODE}" in
    full|lite) ;;
    *)
        echo "ERROR: Unsupported --mode '${MODE}'. Expected 'full' or 'lite'." >&2
        exit 1
        ;;
esac

case "${BUILDTYPE}" in
    release|debugoptimized|debug) ;;
    *)
        echo "ERROR: Unsupported --buildtype '${BUILDTYPE}'. Expected 'release', 'debugoptimized', or 'debug'." >&2
        exit 1
        ;;
esac

case "${COMPILER}" in
    auto|g++|clang++|mpicxx) ;;
    *)
        echo "ERROR: Unsupported --compiler '${COMPILER}'. Expected 'auto', 'g++', 'clang++', or 'mpicxx'." >&2
        exit 1
        ;;
esac

if ! [[ "${JOBS}" =~ ^[0-9]+$ ]] || [[ "${JOBS}" -lt 1 ]]; then
    echo "ERROR: --jobs must be a positive integer (got '${JOBS}')." >&2
    exit 1
fi

resolve_build_system
resolve_build_dir

if [[ "${CLEAN_LEGACY}" -eq 1 ]]; then
    if [[ "${PREFIX}" == "${HOME}/.local" ]]; then
        remove_gridlock_from_prefix "/usr/local"
    elif [[ "${PREFIX}" == "/usr/local" ]]; then
        remove_gridlock_from_prefix "${HOME}/.local"
    fi
fi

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

# Configure compiler environment if explicitly chosen
case "${COMPILER}" in
    g++)
        export CC="gcc"
        export CXX="g++"
        ;;
    clang++)
        export CC="clang"
        export CXX="clang++"
        ;;
    mpicxx)
        export CC="mpicc"
        export CXX="mpicxx"
        ;;
esac

echo "=== GridLock Installer ==="
echo "  Repository   : ${ROOT_DIR}"
echo "  Preset / Mode: ${PRESET} / ${MODE}"
echo "  Build System : ${BUILD_SYSTEM} (${BUILD_DIR})"
echo "  Build Type   : ${BUILDTYPE}"
echo "  Compiler     : ${COMPILER}"
echo "  Prefix       : ${PREFIX}"
echo "  Backend      : ${BACKEND} (detected system pkg manager: ${PKG_MGR})"
echo "  Jobs         : ${JOBS}"
echo "  Features     : playground=${FEAT_PLAYGROUND} terminal=${FEAT_TERMINAL} sql=${FEAT_SQL} svg=${FEAT_SVG} capstone=${FEAT_CAPSTONE} libdw=${FEAT_LIBDW} lua=${FEAT_LUA} treesitter=${FEAT_TREESITTER}"
echo "  Dry Run      : ${DRY_RUN}"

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
else
    echo "Skipping package-manager/Spack dependency installation (--no-deps)."
fi

cd "${ROOT_DIR}"

echo "Syncing Git submodules..."
run_cmd git submodule update --init --recursive

prepare_cmake_build_dir() {
    local build_dir="$1"
    local generator="$2"
    local cache_file="${build_dir}/CMakeCache.txt"
    if [[ -f "${cache_file}" ]]; then
        local cached_gen
        cached_gen="$(grep -m1 '^CMAKE_GENERATOR:INTERNAL=' "${cache_file}" 2>/dev/null | cut -d= -f2- || true)"
        if [[ -n "${cached_gen}" && "${cached_gen}" != "${generator}" ]]; then
            echo "Stale CMake generator (${cached_gen} != ${generator}) in ${build_dir}; cleaning cache..."
            run_cmd rm -rf "${cache_file}" "${build_dir}/CMakeFiles"
        fi
    fi
}

ACSS_SRC="${ROOT_DIR}/external/Qt-Advanced-Stylesheets"
ACSS_BUILD="${ACSS_SRC}/build"
echo "Configuring and building Qt-Advanced-Stylesheets into ${PREFIX}..."
prepare_cmake_build_dir "${ACSS_BUILD}" "Ninja"
run_cmd cmake -S "${ACSS_SRC}" -B "${ACSS_BUILD}" -GNinja \
    -DQT_VERSION_MAJOR=6 \
    -DACSS_BUILD_EXAMPLES=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
    -DCMAKE_INSTALL_LIBDIR=lib
run_cmd ninja -C "${ACSS_BUILD}" -j "${JOBS}"
run_install_cmd ninja -C "${ACSS_BUILD}" install

# Export custom-prefix discovery paths so Meson/CMake reliably locate Qt-Advanced-Stylesheets.
export CMAKE_PREFIX_PATH="${PREFIX}:${CMAKE_PREFIX_PATH:-}"
export PKG_CONFIG_PATH="${PREFIX}/lib/pkgconfig:${PREFIX}/lib64/pkgconfig:${PKG_CONFIG_PATH:-}"
log_cmd "export CMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}"
log_cmd "export PKG_CONFIG_PATH=${PKG_CONFIG_PATH}"

if [[ "${BUILD_SYSTEM}" == "meson" ]]; then
    MESON_ARGS=(
        "--prefix=${PREFIX}"
        "--libdir=lib"
        "-Dbuildtype=${BUILDTYPE}"
        "-Dplugin_playground=${FEAT_PLAYGROUND}"
        "-Dqtermwidget=${FEAT_TERMINAL}"
        "-Dsql=${FEAT_SQL}"
        "-Dsvg=${FEAT_SVG}"
        "-Dcapstone=${FEAT_CAPSTONE}"
        "-Dlibdw=${FEAT_LIBDW}"
        "-Dlua=${FEAT_LUA}"
        "-Dtreesitter=${FEAT_TREESITTER}"
    )

    # Avoid creating a root-owned builddir if install.sh was invoked under sudo.
    run_build_cmd() {
        if [[ "${EUID}" -eq 0 && -n "${SUDO_USER:-}" ]]; then
            run_cmd sudo -u "${SUDO_USER}" "$@"
        else
            run_cmd "$@"
        fi
    }

    echo "Configuring Meson (${BUILD_DIR})..."
    if [[ -d "${BUILD_DIR}" ]]; then
        if [[ "${WIPE}" -eq 1 ]]; then
            run_build_cmd meson setup "${BUILD_DIR}" --wipe "${MESON_ARGS[@]}"
        else
            run_build_cmd meson setup "${BUILD_DIR}" --reconfigure "${MESON_ARGS[@]}"
        fi
    else
        run_build_cmd meson setup "${BUILD_DIR}" "${MESON_ARGS[@]}"
    fi

    echo "Compiling GridLock with Ninja (-j ${JOBS})..."
    run_build_cmd ninja -C "${BUILD_DIR}" -j "${JOBS}"

    echo "Installing GridLock into ${PREFIX}..."
    run_install_cmd meson install -C "${BUILD_DIR}"
elif [[ "${BUILD_SYSTEM}" == "bazel" ]]; then
    BAZEL_BIN=""
    if command -v bazelisk >/dev/null 2>&1; then
        BAZEL_BIN="bazelisk"
    elif command -v bazel >/dev/null 2>&1; then
        BAZEL_BIN="bazel"
    elif [[ "${DRY_RUN}" -eq 1 ]]; then
        BAZEL_BIN="bazel"
    else
        echo "ERROR: Neither 'bazelisk' nor 'bazel' was found on PATH." >&2
        echo "       Install Bazelisk (https://github.com/bazelbuild/bazelisk) or Bazel and retry." >&2
        exit 1
    fi

    BAZEL_FLAGS=("--jobs=${JOBS}")
    case "${BUILDTYPE}" in
        release)        BAZEL_FLAGS+=("-c" "opt") ;;
        debug)          BAZEL_FLAGS+=("-c" "dbg") ;;
        debugoptimized) BAZEL_FLAGS+=("-c" "opt" "--copt=-g") ;;
    esac

    if [[ "${WIPE}" -eq 1 ]]; then
        run_cmd "${BAZEL_BIN}" clean --expunge
    fi

    echo "Compiling GridLock with ${BAZEL_BIN} (-j ${JOBS}, ${BUILDTYPE})..."
    run_cmd "${BAZEL_BIN}" build "${BAZEL_FLAGS[@]}" //:gridlock //:libgridlock_pmpi.so //:libgridlock_pthread.so //:libgridlock_lua.so

    echo "Installing GridLock Bazel artifacts into ${PREFIX}..."
    run_install_cmd install -Dm755 "${ROOT_DIR}/bazel-bin/gridlock" "${PREFIX}/bin/gridlock"
    if [[ -d "${ROOT_DIR}/include/gridlock" ]]; then
        run_install_cmd mkdir -p "${PREFIX}/include/gridlock"
        run_install_cmd cp -a "${ROOT_DIR}/include/gridlock/." "${PREFIX}/include/gridlock/"
    fi
    if [[ -d "${ROOT_DIR}/tutorial" ]]; then
        run_install_cmd mkdir -p "${PREFIX}/share/gridlock/tutorial"
        run_install_cmd cp -a "${ROOT_DIR}/tutorial/." "${PREFIX}/share/gridlock/tutorial/"
    fi
    for so_file in libgridlock_pmpi.so libgridlock_pthread.so libgridlock_lua.so; do
        if [[ -f "${ROOT_DIR}/bazel-bin/${so_file}" || "${DRY_RUN}" -eq 1 ]]; then
            run_install_cmd install -Dm755 "${ROOT_DIR}/bazel-bin/${so_file}" "${PREFIX}/lib/gridlock/${so_file}"
        fi
    done
else
    CMAKE_BUILD_TYPE="Release"
    [[ "${BUILDTYPE}" == "debugoptimized" ]] && CMAKE_BUILD_TYPE="RelWithDebInfo"
    [[ "${BUILDTYPE}" == "debug" ]] && CMAKE_BUILD_TYPE="Debug"

    CMAKE_PLAYGROUND="OFF"
    [[ "${FEAT_PLAYGROUND}" == "true" ]] && CMAKE_PLAYGROUND="ON"
    CMAKE_TESTS="OFF"
    [[ "${FEAT_TESTS}" == "true" ]] && CMAKE_TESTS="ON"

    if [[ "${WIPE}" -eq 1 && -d "${BUILD_DIR}" ]]; then
        run_cmd rm -rf "${BUILD_DIR}"
    fi

    CMAKE_ARGS=(
        "-S" "${ROOT_DIR}"
        "-B" "${BUILD_DIR}"
        "-GNinja"
        "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCMAKE_INSTALL_PREFIX=${PREFIX}"
        "-DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}"
        "-DGRIDLOCK_PLUGIN_PLAYGROUND=${CMAKE_PLAYGROUND}"
        "-DGRIDLOCK_BUILD_TESTS=${CMAKE_TESTS}"
        "-DGRIDLOCK_ENABLE_QTERMWIDGET=$(meson_feat_to_cmake "${FEAT_TERMINAL}")"
        "-DGRIDLOCK_ENABLE_SQL=$(meson_feat_to_cmake "${FEAT_SQL}")"
        "-DGRIDLOCK_ENABLE_SVG=$(meson_feat_to_cmake "${FEAT_SVG}")"
        "-DGRIDLOCK_ENABLE_CAPSTONE=$(meson_feat_to_cmake "${FEAT_CAPSTONE}")"
        "-DGRIDLOCK_ENABLE_ELFUTILS=$(meson_feat_to_cmake "${FEAT_LIBDW}")"
        "-DGRIDLOCK_ENABLE_LUA=$(meson_feat_to_cmake "${FEAT_LUA}")"
        "-DGRIDLOCK_ENABLE_TREESITTER=$(meson_feat_to_cmake "${FEAT_TREESITTER}")"
    )

    echo "Configuring CMake (${BUILD_DIR})..."
    prepare_cmake_build_dir "${BUILD_DIR}" "Ninja"
    run_cmd cmake "${CMAKE_ARGS[@]}"

    echo "Compiling GridLock with CMake/Ninja (-j ${JOBS})..."
    run_cmd cmake --build "${BUILD_DIR}" --parallel "${JOBS}"

    echo "Installing GridLock CMake artifacts into ${PREFIX}..."
    run_install_cmd install -Dm755 "${BUILD_DIR}/gridlock" "${PREFIX}/bin/gridlock"
    if [[ -d "${ROOT_DIR}/include/gridlock" ]]; then
        run_install_cmd mkdir -p "${PREFIX}/include/gridlock"
        run_install_cmd cp -a "${ROOT_DIR}/include/gridlock/." "${PREFIX}/include/gridlock/"
    fi
    if [[ -d "${ROOT_DIR}/tutorial" ]]; then
        run_install_cmd mkdir -p "${PREFIX}/share/gridlock/tutorial"
        run_install_cmd cp -a "${ROOT_DIR}/tutorial/." "${PREFIX}/share/gridlock/tutorial/"
    fi
    for so_rel in libgridlock_pmpi.so libgridlock_pthread.so plugins/gridlock_lua/libgridlock_lua.so; do
        local_so_name="$(basename "${so_rel}")"
        if [[ -f "${BUILD_DIR}/${so_rel}" ]]; then
            run_install_cmd install -Dm755 "${BUILD_DIR}/${so_rel}" "${PREFIX}/lib/gridlock/${local_so_name}"
        elif [[ -f "${BUILD_DIR}/${local_so_name}" || "${DRY_RUN}" -eq 1 ]]; then
            run_install_cmd install -Dm755 "${BUILD_DIR}/${so_rel}" "${PREFIX}/lib/gridlock/${local_so_name}"
        fi
    done
fi

echo "Installing desktop entry & application icon..."
install_desktop_integration

save_config

echo ""
echo "$(c_green "GridLock (${PRESET}/${BUILD_SYSTEM}) installed cleanly under ${PREFIX}.")"
echo "Saved configuration: ${BUILD_DIR}/install-config.env (replay with: ./scripts/install.sh --upgrade)"
if [[ ":${PATH}:" != *":${PREFIX}/bin:"* ]]; then
    echo "Tip: add '${PREFIX}/bin' to PATH to launch 'gridlock' directly:"
    echo "  export PATH=\"${PREFIX}/bin:\${PATH}\""
fi

resolved_gridlock="$(command -v gridlock 2>/dev/null || true)"
if [[ -n "${resolved_gridlock}" && "${resolved_gridlock}" != "${PREFIX}/bin/gridlock" ]]; then
    echo ""
    echo "$(c_yellow "WARNING: 'gridlock' in PATH resolves to '${resolved_gridlock}', which shadows '${PREFIX}/bin/gridlock'.") "
    echo "         Re-run with '--clean-legacy' (or '--uninstall --prefix $(dirname "$(dirname "${resolved_gridlock}")")') to remove the stale installation."
fi
