#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

BUILD_DIR="builddir"
OUT_DIR="dist"
VERSION=""
ARCH=""
MOCK_DESTDIR=""
STAGE_DIR=""
STAGE_ONLY=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    --arch) ARCH="$2"; shift 2 ;;
    --destdir) MOCK_DESTDIR="$2"; shift 2 ;;
    --stage-dir) STAGE_DIR="$2"; shift 2 ;;
    --stage-only) STAGE_ONLY=1; shift ;;
    -h|--help)
      echo "Usage: $0 [--build-dir DIR] [--out-dir DIR] [--version VER] [--arch ARCH] [--destdir DIR] [--stage-dir DIR] [--stage-only]"
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

if [[ -z "$VERSION" ]]; then
  VERSION="$(sed -nE "s/^[[:space:]]*version[[:space:]]*:[[:space:]]*'([^']+)'.*/\1/p" "${REPO_ROOT}/meson.build" | head -n 1)"
fi
VERSION="${VERSION#v}"
if [[ -z "$VERSION" ]]; then
  echo "ERROR: Could not determine GridLock version." >&2
  exit 1
fi

if [[ -z "$ARCH" ]]; then
  if command -v dpkg >/dev/null 2>&1; then
    ARCH="$(dpkg --print-architecture)"
  else
    case "$(uname -m)" in
      x86_64) ARCH="amd64" ;;
      aarch64|arm64) ARCH="arm64" ;;
      *) ARCH="$(uname -m)" ;;
    esac
  fi
fi

MULTIARCH_TRIPLET=""
if command -v dpkg-architecture >/dev/null 2>&1; then
  MULTIARCH_TRIPLET="$(dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null || true)"
fi
if [[ -z "$MULTIARCH_TRIPLET" ]]; then
  case "$ARCH" in
    arm64) MULTIARCH_TRIPLET="aarch64-linux-gnu" ;;
    amd64) MULTIARCH_TRIPLET="x86_64-linux-gnu" ;;
  esac
fi
if [[ -n "$MULTIARCH_TRIPLET" ]]; then
  GRIDLOCK_LIBDIR="usr/lib/${MULTIARCH_TRIPLET}/gridlock"
else
  GRIDLOCK_LIBDIR="usr/lib/gridlock"
fi

CLEANUP_STAGE=0
if [[ -z "$STAGE_DIR" ]]; then
  STAGE_DIR="$(mktemp -d)"
  CLEANUP_STAGE=1
else
  rm -rf "$STAGE_DIR"
  mkdir -p "$STAGE_DIR"
fi

cleanup() {
  if [[ "$CLEANUP_STAGE" -eq 1 && -d "$STAGE_DIR" ]]; then
    rm -rf "$STAGE_DIR"
  fi
}
trap cleanup EXIT

if [[ -n "$MOCK_DESTDIR" ]]; then
  cp -a "${MOCK_DESTDIR}/." "${STAGE_DIR}/"
else
  read -r -a MESON_CMD <<< "${MESON_BIN:-meson}"
  DESTDIR="${STAGE_DIR}" "${MESON_CMD[@]}" install -C "${BUILD_DIR}" --no-rebuild
  if ! find "${STAGE_DIR}" -name "libgridlock_pmpi.so" -print -quit | grep -q .; then
    PMPI_SO="$(find "${BUILD_DIR}" -maxdepth 4 -name "libgridlock_pmpi.so" -print -quit 2>/dev/null || true)"
    if [[ -n "$PMPI_SO" ]]; then
      install -Dm755 "${PMPI_SO}" "${STAGE_DIR}/${GRIDLOCK_LIBDIR}/libgridlock_pmpi.so"
    fi
  fi
  if ! find "${STAGE_DIR}" -name "libgridlock_lua.so" -print -quit | grep -q .; then
    LUA_SO="$(find "${BUILD_DIR}" -maxdepth 4 -name "libgridlock_lua.so" -print -quit 2>/dev/null || true)"
    if [[ -n "$LUA_SO" ]]; then
      install -Dm755 "${LUA_SO}" "${STAGE_DIR}/${GRIDLOCK_LIBDIR}/libgridlock_lua.so"
    fi
  fi
  if ! find "${STAGE_DIR}" -name "libgridlock_pthread.so" -print -quit | grep -q .; then
    PTHREAD_SO="$(find "${BUILD_DIR}" -maxdepth 4 -name "libgridlock_pthread.so" -print -quit 2>/dev/null || true)"
    if [[ -n "$PTHREAD_SO" ]]; then
      install -Dm755 "${PTHREAD_SO}" "${STAGE_DIR}/${GRIDLOCK_LIBDIR}/libgridlock_pthread.so"
    fi
  fi
fi

chmod 0755 "${STAGE_DIR}"
DEBIAN_DIR="${STAGE_DIR}/DEBIAN"
mkdir -p "${DEBIAN_DIR}"
chmod 0755 "${DEBIAN_DIR}"

INSTALLED_SIZE="$(du -sk "${STAGE_DIR}" | awk '{print $1}')"
if [[ -z "$INSTALLED_SIZE" || "$INSTALLED_SIZE" -lt 1 ]]; then
  INSTALLED_SIZE=1
fi

FALLBACK_DEPENDS="libqt6widgets6, libqt6gui6, libqt6core6, libqt6network6, gdb, openmpi-bin"
DEPENDS="${FALLBACK_DEPENDS}"

if command -v dpkg-shlibdeps >/dev/null 2>&1 && [[ -z "$MOCK_DESTDIR" ]]; then
  SHLIBS_TMP="$(mktemp -d)"
  mkdir -p "${SHLIBS_TMP}/debian"
  cat > "${SHLIBS_TMP}/debian/control" <<EOF
Source: gridlock

Package: gridlock
Architecture: ${ARCH}
EOF
  mapfile -t ELF_TARGETS < <(find "${STAGE_DIR}" -type f \( -perm -0111 -o -name '*.so*' \) 2>/dev/null)
  if [[ "${#ELF_TARGETS[@]}" -gt 0 ]]; then
    if (cd "${SHLIBS_TMP}" && dpkg-shlibdeps -O "${ELF_TARGETS[@]}" > "${SHLIBS_TMP}/substvars" 2>/dev/null); then
      RESOLVED="$(sed -n 's/^shlibs:Depends=//p' "${SHLIBS_TMP}/substvars" | head -n 1)"
      if [[ -n "$RESOLVED" ]]; then
        DEPENDS="${RESOLVED}, gdb, openmpi-bin"
      fi
    fi
  fi
  rm -rf "${SHLIBS_TMP}"
fi

cat > "${DEBIAN_DIR}/control" <<EOF
Package: gridlock
Version: ${VERSION}
Section: devel
Priority: optional
Architecture: ${ARCH}
Maintainer: GridLock Maintainers <maintainers@gridlock.dev>
Homepage: https://bnorthern42.github.io/GridLock/
Installed-Size: ${INSTALLED_SIZE}
Depends: ${DEPENDS}
Description: Parallel MPI/OpenMP & systems debugger workstation
 GridLock is a C++23/Qt6 workstation IDE and parallel debugger for MPI,
 OpenMP, C/C++, and Fortran HPC applications featuring side-by-side
 source and assembly debugging, CFG/decompiler views, and a v2.0 C99/Lua
 plugin ABI.
EOF
chmod 0644 "${DEBIAN_DIR}/control"

cat > "${DEBIAN_DIR}/postinst" <<'EOF'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
exit 0
EOF
chmod 0755 "${DEBIAN_DIR}/postinst"

cat > "${DEBIAN_DIR}/postrm" <<'EOF'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
exit 0
EOF
chmod 0755 "${DEBIAN_DIR}/postrm"

if [[ "$STAGE_ONLY" -eq 1 ]]; then
  echo "Staged Debian package tree at ${STAGE_DIR}"
  exit 0
fi

if ! command -v dpkg-deb >/dev/null 2>&1; then
  echo "ERROR: dpkg-deb not found on PATH (pass --stage-only on non-Debian hosts)." >&2
  exit 1
fi

mkdir -p "${OUT_DIR}"
DEB_NAME="gridlock_${VERSION}_${ARCH}.deb"
DEB_PATH="${OUT_DIR}/${DEB_NAME}"
dpkg-deb --build --root-owner-group "${STAGE_DIR}" "${DEB_PATH}"

(
  cd "${OUT_DIR}"
  sha256sum "${DEB_NAME}" > "${DEB_NAME}.sha256"
)
echo "Built ${DEB_PATH} and ${DEB_PATH}.sha256"
