#!/usr/bin/env bash
# -----------------------------------------------------------------------------
# GridLock Multi-Rank ASan/UBSan + TSan Randomized Stress-Soak Harness
#
# STRICTLY USER-INITIATED DEVELOPER TOOL:
# Never invoke automatically from meson test, scripts/build_appimage.sh, or
# GitHub Actions CI / Release workflows. Never touches ./builddir.
# -----------------------------------------------------------------------------

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${REPO_ROOT}"

DURATION=300
RANKS=16
SEED=""
MODE="all"

usage() {
  cat <<'EOF'
Usage: bash scripts/stress_soak.sh [options]

Standalone developer stress-soak harness configuring isolated ASan/UBSan
(builddir-asan) and TSan (builddir-tsan) builds to exercise GDB/MI, LLDB-DAP,
clangd LSP, Slurm/process-scanner, and Qt6 UI lifecycles headlessly.

Options:
  --duration <seconds>   Total soak runtime budget after compilation (default: 300)
  --ranks <N>            Target/simulated MPI rank count, 1..256 (default: 16)
  --seed <uint64>        Deterministic PRNG seed for exact reproduction (default: random)
  --mode <all|asan|tsan> Sanitizer build mode(s) to execute (default: all)
  -h, --help             Show this help message and exit

Examples:
  bash scripts/stress_soak.sh --mode asan --duration 20 --ranks 8 --seed 42
  bash scripts/stress_soak.sh --mode tsan --duration 30 --ranks 16 --seed 42
  bash scripts/stress_soak.sh --mode all --duration 300 --ranks 64
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --duration)
      [[ $# -ge 2 ]] || { echo "Error: --duration requires a value" >&2; exit 2; }
      DURATION="$2"
      shift 2
      ;;
    --ranks)
      [[ $# -ge 2 ]] || { echo "Error: --ranks requires a value" >&2; exit 2; }
      RANKS="$2"
      shift 2
      ;;
    --seed)
      [[ $# -ge 2 ]] || { echo "Error: --seed requires a value" >&2; exit 2; }
      SEED="$2"
      shift 2
      ;;
    --mode)
      [[ $# -ge 2 ]] || { echo "Error: --mode requires a value" >&2; exit 2; }
      MODE="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Error: unknown argument '$1'" >&2
      usage >&2
      exit 2
      ;;
  esac
done

if ! [[ "${DURATION}" =~ ^[0-9]+$ ]] || [[ "${DURATION}" -lt 1 ]]; then
  echo "Error: --duration must be a positive integer (got '${DURATION}')" >&2
  exit 2
fi

if ! [[ "${RANKS}" =~ ^[0-9]+$ ]] || [[ "${RANKS}" -lt 1 ]] || [[ "${RANKS}" -gt 256 ]]; then
  echo "Error: --ranks must be an integer in 1..256 (got '${RANKS}')" >&2
  exit 2
fi

case "${MODE}" in
  all|asan|tsan) ;;
  *)
    echo "Error: --mode must be one of: all, asan, tsan (got '${MODE}')" >&2
    exit 2
    ;;
esac

if [[ -z "${SEED}" ]]; then
  SEED="$(od -An -N4 -tu4 /dev/urandom | tr -d '[:space:]')"
  [[ -n "${SEED}" ]] || SEED="42"
fi

if ! [[ "${SEED}" =~ ^[0-9]+$ ]]; then
  echo "Error: --seed must be an unsigned integer (got '${SEED}')" >&2
  exit 2
fi

LOG_DIR="${REPO_ROOT}/builddir-soak-logs"
mkdir -p "${LOG_DIR}"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="${LOG_DIR}/soak_${TIMESTAMP}_seed${SEED}.log"

SOAK_TMP_CFG="$(mktemp -d "${TMPDIR:-/tmp}/gridlock-soak-cfg.XXXXXX")"
cleanup() {
  rm -rf "${SOAK_TMP_CFG}" 2>/dev/null || true
}
trap cleanup EXIT

log_msg() {
  local ts
  ts="$(date -Iseconds)"
  printf '[%s] %s\n' "${ts}" "$*" | tee -a "${LOG_FILE}"
}

read_self_or_peak_rss_kib() {
  awk '/VmHWM:/ {print $2; found=1} END {if (!found) print 0}' /proc/self/status 2>/dev/null || echo 0
}

shuffle_list_seeded() {
  local sub_seed="$1"
  shift
  python3 - "${sub_seed}" "$@" <<'PY'
import random, sys
rng = random.Random(int(sys.argv[1]))
items = list(sys.argv[2:])
rng.shuffle(items)
print(" ".join(items))
PY
}

MESON_HAS_SHUFFLE=0
if meson test --help 2>&1 | grep -q -- '--shuffle'; then
  MESON_HAS_SHUFFLE=1
fi

probe_sanitizer_toolchain() {
  local sanitize_flag="$1"
  local probe_dir
  probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/gridlock-san-probe.XXXXXX")"
  printf 'int main() { return 0; }\n' > "${probe_dir}/probe.cpp"

  local -a candidates=(
    "${CC:-cc}:${CXX:-c++}"
    "clang:clang++"
    "gcc:g++"
  )

  local pair cand_cc cand_cxx
  for pair in "${candidates[@]}"; do
    cand_cc="${pair%%:*}"
    cand_cxx="${pair#*:}"
    if command -v "${cand_cc}" >/dev/null 2>&1 && command -v "${cand_cxx}" >/dev/null 2>&1; then
      if "${cand_cxx}" "${probe_dir}/probe.cpp" -fsanitize="${sanitize_flag}" -o "${probe_dir}/probe.out" >/dev/null 2>&1; then
        rm -rf "${probe_dir}"
        printf '%s:%s\n' "${cand_cc}" "${cand_cxx}"
        return 0
      fi
    fi
  done

  rm -rf "${probe_dir}"
  return 1
}

ensure_sanitizer_build() {
  local target_mode="$1"
  local bdir=""
  local sanitize_flag=""

  if [[ "${target_mode}" == "asan" ]]; then
    bdir="builddir-asan"
    sanitize_flag="address,undefined"
  else
    bdir="builddir-tsan"
    sanitize_flag="thread"
  fi

  if [[ ! -f "${bdir}/build.ninja" ]]; then
    rm -rf "${bdir}"
    local toolchain=""
    if ! toolchain="$(probe_sanitizer_toolchain "${sanitize_flag}")"; then
      log_msg "Error: no C/C++ compiler toolchain with working -fsanitize=${sanitize_flag} runtime found (install libasan/libubsan/libtsan or clang compiler-rt)."
      exit 1
    fi
    local sel_cc="${toolchain%%:*}"
    local sel_cxx="${toolchain#*:}"
    log_msg "Configuring isolated Meson directory '${bdir}' (CC=${sel_cc} CXX=${sel_cxx} -Db_sanitize=${sanitize_flag})..."
    env CC="${sel_cc}" CXX="${sel_cxx}" meson setup "${bdir}" \
      -Db_sanitize="${sanitize_flag}" \
      -Db_lundef=false \
      -Dbuildtype=debugoptimized 2>&1 | tee -a "${LOG_FILE}"
  fi

  log_msg "Building stress-soak & fuzz targets in '${bdir}'..."
  ninja -C "${bdir}" \
    gridlock_stress_soak \
    mpi_chaos_target \
    gridlock_tests \
    gridlock_mi_parser_tests \
    gridlock_dap_lifecycle_tests \
    gridlock_lsp_tests \
    gridlock_advanced_features_tests \
    gridlock_ui_tests \
    libtest_dummy_plugin.so \
    libtest_bad_abi_plugin.so 2>&1 | tee -a "${LOG_FILE}"
}

run_mode_soak() {
  local target_mode="$1"
  local mode_budget_sec="$2"
  local bdir="builddir-${target_mode}"

  ensure_sanitizer_build "${target_mode}"

  local start_epoch
  start_epoch="$(date +%s)"
  local deadline_epoch=$((start_epoch + mode_budget_sec))

  # Split budget between parallel Meson suite fuzzing and live C++ chaos driver.
  local meson_budget_sec=$((mode_budget_sec / 2))
  if [[ "${meson_budget_sec}" -lt 4 ]]; then
    meson_budget_sec=4
  fi
  local meson_deadline_epoch=$((start_epoch + meson_budget_sec))

  local -a env_vars=(
    "QT_QPA_PLATFORM=offscreen"
    "QTEST_DISABLE_STACK_DUMP=1"
    "GRIDLOCK_TEST_CONFIG_DIR=${SOAK_TMP_CFG}"
    "XDG_CONFIG_HOME=${SOAK_TMP_CFG}"
    "OMPI_ALLOW_RUN_AS_ROOT=1"
    "OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1"
  )

  if [[ "${target_mode}" == "asan" ]]; then
    env_vars+=(
      "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1:strict_string_checks=1"
      "LSAN_OPTIONS=suppressions=${REPO_ROOT}/scripts/lsan_qt.supp:print_suppressions=0"
      "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
    )
  else
    env_vars+=(
      "TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:history_size=7:suppressions=${REPO_ROOT}/scripts/tsan_qt.supp"
    )
  fi

  log_msg "Starting [${target_mode}] Phase 1/2: randomized parallel Meson suite fuzzing (seed=${SEED}, budget=${meson_budget_sec}s)..."
  local pass_idx=0
  while [[ "$(date +%s)" -lt "${meson_deadline_epoch}" ]]; do
    pass_idx=$((pass_idx + 1))
    local pass_seed=$((SEED + pass_idx * 7919))

    local -a suites=(
      coordinator_tests
      mi_parser_tests
      dap_lifecycle_tests
      lsp_tests
      advanced_features_tests
    )
    if [[ "${mode_budget_sec}" -ge 90 ]]; then
      suites+=(ui_tests)
    fi

    local shuffled_suites_str
    shuffled_suites_str="$(shuffle_list_seeded "${pass_seed}" "${suites[@]}")"
    read -r -a shuffled_suites <<< "${shuffled_suites_str}"

    local repeat_n=1
    if [[ "${mode_budget_sec}" -ge 120 ]]; then
      repeat_n=2
    fi

    local -a meson_args=(
      test -C "${bdir}"
      --no-rebuild
      --print-errorlogs
      --timeout-multiplier 3
      --repeat="${repeat_n}"
    )
    if [[ "${MESON_HAS_SHUFFLE}" -eq 1 ]]; then
      meson_args+=(--shuffle)
    fi
    meson_args+=("${shuffled_suites[@]}")

    log_msg "[${target_mode}] meson_fuzz_pass=${pass_idx} repeat=${repeat_n} suites=(${shuffled_suites[*]})"
    if ! env "${env_vars[@]}" meson "${meson_args[@]}" 2>&1 | tee -a "${LOG_FILE}"; then
      log_msg "FAIL [${target_mode}] Meson fuzz pass ${pass_idx} failed! Reproduce with:"
      log_msg "  bash scripts/stress_soak.sh --mode ${target_mode} --duration ${DURATION} --ranks ${RANKS} --seed ${SEED}"
      exit 1
    fi

    # On short smoke budgets (< 90s), still run a seeded targeted UI lifecycle slice from gridlock_ui_tests
    # so UI session transitions are sanitized without exceeding quick smoke time budgets.
    if [[ "${mode_budget_sec}" -lt 90 ]] && [[ "${pass_idx}" -eq 1 ]]; then
      log_msg "[${target_mode}] ui_tests smoke slice (testSessionTransitionDifferentialGridAndVariablesReset)"
      if ! env "${env_vars[@]}" "${bdir}/gridlock_ui_tests" \
          testSessionTransitionDifferentialGridAndVariablesReset 2>&1 | tee -a "${LOG_FILE}"; then
        log_msg "FAIL [${target_mode}] gridlock_ui_tests smoke slice failed! Reproduce with:"
        log_msg "  bash scripts/stress_soak.sh --mode ${target_mode} --duration ${DURATION} --ranks ${RANKS} --seed ${SEED}"
        exit 1
      fi
    fi

    if [[ "${mode_budget_sec}" -lt 40 ]]; then
      break
    fi
  done

  local now_epoch
  now_epoch="$(date +%s)"
  local chaos_sec=$((deadline_epoch - now_epoch))
  if [[ "${chaos_sec}" -lt 6 ]]; then
    chaos_sec=6
  fi

  log_msg "Starting [${target_mode}] Phase 2/2: live multi-rank C++ chaos soak (duration=${chaos_sec}s, ranks=${RANKS}, seed=${SEED})..."
  if ! env "${env_vars[@]}" "${bdir}/gridlock_stress_soak" \
      --duration "${chaos_sec}" \
      --ranks "${RANKS}" \
      --seed "${SEED}" \
      --target "${REPO_ROOT}/${bdir}/mpi_chaos_target" 2>&1 | tee -a "${LOG_FILE}"; then
    log_msg "FAIL [${target_mode}] gridlock_stress_soak detected sanitizer error or crash! Reproduce with:"
    log_msg "  bash scripts/stress_soak.sh --mode ${target_mode} --duration ${DURATION} --ranks ${RANKS} --seed ${SEED}"
    exit 1
  fi

  log_msg "Completed [${target_mode}] cleanly (harness_rss_hwm=$(read_self_or_peak_rss_kib)KiB)."
}

log_msg "=================================================================="
log_msg "GridLock Sanitizer Stress-Soak Harness"
log_msg "  mode=${MODE}  duration=${DURATION}s  ranks=${RANKS}  seed=${SEED}"
log_msg "  log=${LOG_FILE}"
log_msg "  repro: bash scripts/stress_soak.sh --mode ${MODE} --duration ${DURATION} --ranks ${RANKS} --seed ${SEED}"
log_msg "=================================================================="

if [[ "${MODE}" == "all" ]]; then
  HALF_A=$((DURATION / 2))
  [[ "${HALF_A}" -ge 1 ]] || HALF_A=1
  HALF_B=$((DURATION - HALF_A))
  [[ "${HALF_B}" -ge 1 ]] || HALF_B=1
  run_mode_soak "asan" "${HALF_A}"
  run_mode_soak "tsan" "${HALF_B}"
else
  run_mode_soak "${MODE}" "${DURATION}"
fi

log_msg "=================================================================="
log_msg "STRESS SOAK PASSED (mode=${MODE}, duration=${DURATION}s, ranks=${RANKS}, seed=${SEED})"
log_msg "Log saved to: ${LOG_FILE}"
log_msg "=================================================================="
