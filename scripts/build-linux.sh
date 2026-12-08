#!/usr/bin/env bash
set -euo pipefail
umask 022

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

IS_DEBIAN=0
if command -v dpkg-shlibdeps >/dev/null 2>&1 || [[ -f /etc/debian_version ]]; then
  IS_DEBIAN=1
fi

PRESET="${MOONLIGHT_LINUX_PRESET:-}"
BUILD_DIR="${ROOT_DIR}/build_x86_64"
CI_MODE=0
SKIP_TESTS=0
DO_PACKAGE=1
DO_INSTALL_USER=0

for arg in "$@"; do
  case "$arg" in
    --ci)
      CI_MODE=1
      ;;
    --skip-tests)
      SKIP_TESTS=1
      ;;
    --no-package)
      DO_PACKAGE=0
      ;;
    --install-user)
      DO_INSTALL_USER=1
      ;;
    -h|--help)
      echo "Usage: $0 [--ci] [--skip-tests] [--no-package] [--install-user]"
      exit 0
      ;;
    *)
      echo "Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

# Ensure nested git submodules (moonlight-common-c + enet + nanors) are present
if [[ ! -f "${ROOT_DIR}/deps/moonlight-common-c/enet/CMakeLists.txt" ]]; then
  if [[ -d "${ROOT_DIR}/.git" ]] && command -v git >/dev/null 2>&1; then
    echo "=== Initializing missing git submodules (moonlight-common-c / enet / nanors) ==="
    git submodule update --init --recursive
  else
    echo "ERROR: Missing deps/moonlight-common-c/enet submodule. Clone with: git clone --recursive https://github.com/Paragon-Tweaks/moonlight-obs.git" >&2
    exit 1
  fi
fi

VERSION="$(python3 -c 'import json; print(json.load(open("buildspec.json"))["version"])')"
ARCH="$(uname -m)"

if [[ -z "${PRESET}" && "${IS_DEBIAN}" -eq 1 ]]; then
  if [[ "${CI_MODE}" -eq 1 ]]; then
    PRESET="ubuntu-ci-x86_64"
  else
    PRESET="ubuntu-x86_64"
  fi
fi

if [[ -n "${PRESET}" ]]; then
  echo "=== Configuring Moonlight OBS v${VERSION} (${PRESET}) ==="
  cmake --preset "${PRESET}" -DCMAKE_INSTALL_PREFIX=/usr
  echo "=== Building OBS plugin, Linux Sender, and tests ==="
  cmake --build --preset "${PRESET}" --parallel
else
  # Generic Linux build for Arch / CachyOS / Fedora / openSUSE / SteamOS (uses standard distro GNUInstallDirs)
  echo "=== Configuring Moonlight OBS v${VERSION} (Linux ${ARCH}, Ninja) ==="
  CMAKE_EXTRA=()
  if [[ "${CI_MODE}" -eq 1 ]]; then
    CMAKE_EXTRA+=(-DCMAKE_COMPILE_WARNING_AS_ERROR=ON)
  else
    CMAKE_EXTRA+=(-DCMAKE_COMPILE_WARNING_AS_ERROR=OFF)
  fi
  cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DENABLE_FRONTEND_API=ON \
    -DENABLE_QT=ON \
    "${CMAKE_EXTRA[@]}"
  echo "=== Building OBS plugin, Linux Sender, and tests ==="
  cmake --build "${BUILD_DIR}" --parallel
fi

if [[ "${SKIP_TESTS}" -eq 0 ]]; then
  echo "=== Running automated test suite ==="
  "${BUILD_DIR}/moonlight-obs-tests"
fi

if [[ "${DO_PACKAGE}" -eq 0 && "${DO_INSTALL_USER}" -eq 0 ]]; then
  echo "=== Skipping packaging (--no-package) ==="
  exit 0
fi

DIST_DIR="${ROOT_DIR}/dist"
STAGE_ROOT="${BUILD_DIR}/stage_pkg"
TAR_NAME="moonlight-obs-${VERSION}-linux-${ARCH}.tar.gz"
rm -rf "${STAGE_ROOT}" "${ROOT_DIR}/release"
mkdir -p "${DIST_DIR}" "${STAGE_ROOT}"

BUILT_DEB=0
if [[ "${DO_PACKAGE}" -eq 1 && "${IS_DEBIAN}" -eq 1 ]] && command -v dpkg-shlibdeps >/dev/null 2>&1; then
  echo "=== Building Debian package (.deb) via CPack ==="
  chmod -R go-w "${ROOT_DIR}/data"
  (
    cd "${BUILD_DIR}"
    cpack -G DEB -B "${ROOT_DIR}/release"
  )

  for deb in "${ROOT_DIR}/release"/*.deb; do
    if [[ -f "${deb}" ]]; then
      cp -f "${deb}" "${DIST_DIR}/"
      BUILT_DEB=1
    fi
  done
elif [[ "${DO_PACKAGE}" -eq 1 ]]; then
  echo "=== Skipping .deb packaging (non-Debian distro detected; building native portable bundle) ==="
fi

echo "=== Staging Linux binaries (${TAR_NAME}) ==="
DESTDIR="${STAGE_ROOT}" cmake --install "${BUILD_DIR}"

PORTABLE_DIR="${BUILD_DIR}/portable_bundle/moonlight-obs-${VERSION}-linux-${ARCH}"
rm -rf "${BUILD_DIR}/portable_bundle"
mkdir -p \
  "${PORTABLE_DIR}/obs-plugin/moonlight-obs/bin/64bit" \
  "${PORTABLE_DIR}/obs-plugin/moonlight-obs/data" \
  "${PORTABLE_DIR}/sender"

PLUGIN_SO="$(find "${STAGE_ROOT}" -name 'moonlight-obs.so' | head -n 1)"
if [[ -z "${PLUGIN_SO}" ]]; then
  echo "ERROR: Installed moonlight-obs.so not found in ${STAGE_ROOT}" >&2
  exit 1
fi

cp -f "${PLUGIN_SO}" "${PORTABLE_DIR}/obs-plugin/moonlight-obs/bin/64bit/moonlight-obs.so"
cp -a "${ROOT_DIR}/data/." "${PORTABLE_DIR}/obs-plugin/moonlight-obs/data/"
cp -f "${BUILD_DIR}/moonlight-obs-sender" "${PORTABLE_DIR}/sender/moonlight-obs-sender"
if command -v strip >/dev/null 2>&1; then
  strip --strip-unneeded "${PORTABLE_DIR}/obs-plugin/moonlight-obs/bin/64bit/moonlight-obs.so" || true
  strip --strip-unneeded "${PORTABLE_DIR}/sender/moonlight-obs-sender" || true
fi
cp -f "${ROOT_DIR}/packaging/linux/moonlight-obs-sender.desktop" "${PORTABLE_DIR}/sender/"
if [[ -f "${ROOT_DIR}/assets/app.png" ]]; then
  cp -f "${ROOT_DIR}/assets/app.png" "${PORTABLE_DIR}/sender/moonlight-obs-sender.png"
fi
cp -f "${ROOT_DIR}/LICENSE" "${PORTABLE_DIR}/"
cp -f "${ROOT_DIR}/README.md" "${PORTABLE_DIR}/"

cat > "${PORTABLE_DIR}/install-user.sh" << 'EOF'
#!/usr/bin/env bash
set -euo pipefail
umask 022
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

OBS_USER_DIR="${HOME}/.config/obs-studio/plugins/moonlight-obs"
BIN_DIR="${HOME}/.local/bin"
APP_DIR="${HOME}/.local/share/applications"
ICON_DIR="${HOME}/.local/share/icons/hicolor/512x512/apps"

mkdir -p "${OBS_USER_DIR}" "${BIN_DIR}" "${APP_DIR}" "${ICON_DIR}"
rm -rf "${OBS_USER_DIR}/bin" "${OBS_USER_DIR}/data"
cp -a "${HERE}/obs-plugin/moonlight-obs/." "${OBS_USER_DIR}/"
install -m 755 "${HERE}/sender/moonlight-obs-sender" "${BIN_DIR}/moonlight-obs-sender"
sed "s|^Exec=.*|Exec=${BIN_DIR}/moonlight-obs-sender|" "${HERE}/sender/moonlight-obs-sender.desktop" > "${APP_DIR}/moonlight-obs-sender.desktop"
if [[ -f "${HERE}/sender/moonlight-obs-sender.png" ]]; then
  cp -f "${HERE}/sender/moonlight-obs-sender.png" "${ICON_DIR}/moonlight-obs-sender.png"
fi

echo "Installed OBS plugin to: ${OBS_USER_DIR}"
echo "Installed Sender app to: ${BIN_DIR}/moonlight-obs-sender"
EOF
chmod +x "${PORTABLE_DIR}/install-user.sh"

if [[ "${DO_INSTALL_USER}" -eq 1 ]]; then
  echo "=== Installing for current user (--install-user) ==="
  "${PORTABLE_DIR}/install-user.sh"
fi

if [[ "${DO_PACKAGE}" -eq 1 ]]; then
  tar -C "${BUILD_DIR}/portable_bundle" -czf "${DIST_DIR}/${TAR_NAME}" "moonlight-obs-${VERSION}-linux-${ARCH}"

  echo "=== Generating Linux SHA256SUMS ==="
  (
    cd "${DIST_DIR}"
    if [[ "${BUILT_DEB}" -eq 1 ]]; then
      sha256sum *.deb "${TAR_NAME}" > SHA256SUMS-linux.txt
    else
      sha256sum "${TAR_NAME}" > SHA256SUMS-linux.txt
    fi
  )

  echo "=== Done! Artifacts in ${DIST_DIR} ==="
  ls -lh "${DIST_DIR}"
fi
