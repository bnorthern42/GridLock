#!/usr/bin/env bash
# Cluster Spack environment discovery and multi-version module/package loader for GridLock.
#
# Can be sourced directly inside a shell or build script:
#   source scripts/spack_env.sh
#
# Or executed directly to discover cluster packages or validate SPACK_SPECS:
#   ./scripts/spack_env.sh --discover
#   ./scripts/spack_env.sh --check
#   ./scripts/spack_env.sh --install-missing

# ---------------------------------------------------------------------------
# User-editable Spack specs array for GridLock.
# Disambiguate multi-version cluster installs with exact version, compiler, or hash:
#   SPACK_SPECS=(
#     "cmake@3.30.5%gcc@14.2.0"
#     "meson@1.6.0"
#     "ninja"
#     "pkgconf"
#     "qt-base@6.8.1%gcc@14.2.0"
#     "openmpi@5.0.6%gcc@14.2.0"
#     "gdb@15.2 /x7k4m2p"
#   )
# ---------------------------------------------------------------------------
if [[ -z "${SPACK_SPECS+x}" ]] || [[ "${#SPACK_SPECS[@]}" -eq 0 ]]; then
    if [[ -n "${GRIDLOCK_SPACK_SPECS:-}" ]]; then
        read -r -a SPACK_SPECS <<< "${GRIDLOCK_SPACK_SPECS}"
    else
        SPACK_SPECS=(
            "cmake"
            "meson"
            "ninja"
            "pkgconf"
            "qt-base"
            "openmpi"
            "gdb"
        )
    fi
fi

_gridlock_is_sourced() {
    [[ "${BASH_SOURCE[0]}" != "${0}" ]]
}

_gridlock_spack_fail() {
    echo "ERROR: $*" >&2
    if _gridlock_is_sourced; then
        return 1
    fi
    exit 1
}

_gridlock_init_spack_shell() {
    if declare -F spack >/dev/null 2>&1; then
        return 0
    fi

    local candidate=""
    if [[ -n "${SPACK_ROOT:-}" ]] && [[ -f "${SPACK_ROOT}/share/spack/setup-env.sh" ]]; then
        candidate="${SPACK_ROOT}/share/spack/setup-env.sh"
    elif command -v spack >/dev/null 2>&1; then
        local spack_bin
        spack_bin="$(command -v spack)"
        local root_guess
        root_guess="$(cd "$(dirname "${spack_bin}")/.." && pwd)"
        if [[ -f "${root_guess}/share/spack/setup-env.sh" ]]; then
            candidate="${root_guess}/share/spack/setup-env.sh"
        fi
    fi

    if [[ -n "${candidate}" ]]; then
        # shellcheck disable=SC1090
        source "${candidate}"
    fi

    if ! command -v spack >/dev/null 2>&1; then
        _gridlock_spack_fail "Spack is not available on PATH and SPACK_ROOT is not set."
        return 1
    fi
    return 0
}

_gridlock_spack_discover() {
    _gridlock_init_spack_shell || return 1

    local packages=(gcc cmake meson ninja pkgconf qt qt-base qt-svg qt-tools openmpi mpich mvapich gdb llvm)
    local raw_list
    raw_list="$(spack find -lv "${packages[@]}" 2>/dev/null || true)"

    echo "# Installed GridLock-relevant Spack packages on $(hostname):"
    if [[ -n "${raw_list}" ]]; then
        echo "${raw_list}" | sed 's/^/#   /'
    else
        echo "#   (no matching packages reported by 'spack find -lv')"
    fi
    echo ""
    echo "# Suggested SPACK_SPECS configuration (copy into scripts/spack_env.sh or export GRIDLOCK_SPACK_SPECS):"
    echo "SPACK_SPECS=("

    local core_pkgs=(cmake meson ninja pkgconf qt-base openmpi gdb)
    for pkg in "${core_pkgs[@]}"; do
        local formatted
        formatted="$(spack find --format '{name}@{version}%{compiler.name}@{compiler.version} /{hash:7}' "${pkg}" 2>/dev/null | head -n 1 || true)"
        if [[ -z "${formatted}" && "${pkg}" == "qt-base" ]]; then
            formatted="$(spack find --format '{name}@{version}%{compiler.name}@{compiler.version} /{hash:7}' qt 2>/dev/null | head -n 1 || true)"
        fi
        if [[ -n "${formatted}" ]]; then
            echo "    \"${formatted}\""
        else
            echo "    # \"${pkg}\"  # (not currently installed)"
        fi
    done
    echo ")"
    return 0
}

_gridlock_spack_check_and_load() {
    local mode="${1:-load}"  # load | check | install-missing
    _gridlock_init_spack_shell || return 1

    local spec
    for spec in "${SPACK_SPECS[@]}"; do
        [[ -z "${spec}" ]] && continue

        local match_count
        local find_out
        find_out="$(spack find --format '{name}@{version}/{hash:7}' "${spec}" 2>/dev/null || true)"
        if [[ -n "${find_out}" ]]; then
            match_count="$(echo "${find_out}" | wc -l)"
        else
            match_count=0
        fi

        if [[ "${match_count}" -eq 0 ]]; then
            if [[ "${mode}" == "install-missing" ]]; then
                echo "[spack] Installing missing spec: ${spec}"
                spack install "${spec}" || {
                    _gridlock_spack_fail "Failed to install Spack spec '${spec}'."
                    return 1
                }
            else
                _gridlock_spack_fail "Spack spec '${spec}' is not installed. Run './scripts/spack_env.sh --discover' or pass --spack-install."
                return 1
            fi
        elif [[ "${match_count}" -gt 1 ]]; then
            _gridlock_spack_fail "Spack spec '${spec}' matches multiple packages (${match_count}). Run './scripts/spack_env.sh --discover' and disambiguate SPACK_SPECS with '@version%compiler' or '/hash'."
            return 1
        fi

        if [[ "${mode}" == "check" ]]; then
            echo "[ok] ${spec} -> $(echo "${find_out}" | tr '\n' ' ')"
            continue
        fi

        local load_err=""
        if ! load_err="$(spack load "${spec}" 2>&1)"; then
            if echo "${load_err}" | grep -qi "matches multiple packages"; then
                _gridlock_spack_fail "Spack spec '${spec}' matches multiple packages. Run './scripts/spack_env.sh --discover' and pin SPACK_SPECS explicitly."
                return 1
            fi
            _gridlock_spack_fail "Failed to load Spack spec '${spec}': ${load_err}"
            return 1
        fi
        echo "[spack] Loaded ${spec}"
    done

    return 0
}

_gridlock_spack_usage() {
    cat << 'EOF'
Usage: scripts/spack_env.sh [OPTIONS]

Source this file to load SPACK_SPECS into the current shell:
  source scripts/spack_env.sh

Options when executed directly:
  --discover          List installed GridLock-related Spack specs and print a SPACK_SPECS snippet
  --check             Validate that each spec in SPACK_SPECS resolves uniquely without loading
  --install-missing   Install any missing specs in SPACK_SPECS via 'spack install', then load them
  --load              Validate and load SPACK_SPECS (default action when executed without flags)
  -h, --help          Show this help message and exit
EOF
}

_gridlock_spack_main() {
    local action="load"
    while [[ "$#" -gt 0 ]]; do
        case "$1" in
            --discover) action="discover"; shift ;;
            --check) action="check"; shift ;;
            --install-missing) action="install-missing"; shift ;;
            --load) action="load"; shift ;;
            -h|--help) _gridlock_spack_usage; return 0 ;;
            *)
                _gridlock_spack_fail "Unknown option for spack_env.sh: $1"
                return 1
                ;;
        esac
    done

    case "${action}" in
        discover) _gridlock_spack_discover ;;
        check) _gridlock_spack_check_and_load "check" ;;
        install-missing) _gridlock_spack_check_and_load "install-missing" ;;
        load) _gridlock_spack_check_and_load "load" ;;
    esac
}

if _gridlock_is_sourced; then
    _gridlock_spack_check_and_load "load"
else
    set -euo pipefail
    _gridlock_spack_main "$@"
fi
