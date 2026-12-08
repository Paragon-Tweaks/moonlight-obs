#!/usr/bin/env bash
set -euo pipefail
umask 022

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

PRESET="${MOONLIGHT_LINUX_PRESET:-ubuntu-x86_64}"
BUILD_DIR="${ROOT_DIR}/build_x86_64"
SKIP_TESTS=0
DO_PACKAGE=1

for arg in "$@"; do
  case "$arg" in
    --ci)
      PRESET="ubuntu-ci-x86_64"
      ;;
    --skip-tests)
      SKIP_TESTS=1
      ;;
    --no-package)
      DO_PACKAGE=0
      ;;
    -h|--help)
      echo "Usage: $0 [--ci] [--skip-tests] [--no-package]"
      exit 0
      ;;
    *)
      echo "Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

VERSION="$(python3 -c 'import json; print(json.load(open("buildspec.json"))["version"])')"
ARCH="$(uname -m)"

echo "=== Configuring Moonlight OBS v${VERSION} (${PRESET}) ==="
cmake --preset "${PRESET}" -DCMAKE_INSTALL_PREFIX=/usr

echo "=== Building OBS plugin, Linux Sender, and tests ==="
cmake --build --preset "${PRESET}" --parallel

if [[ "${SKIP_TESTS}" -eq 0 ]]; then
  echo "=== Running automated test suite ==="
  "${BUILD_DIR}/moonlight-obs-tests"
fi

if [[ "${DO_PACKAGE}" -eq 0 ]]; then
  echo "=== Skipping packaging (--no-package) ==="
  exit 0
fi

DIST_DIR="${ROOT_DIR}/dist"
STAGE_ROOT="${BUILD_DIR}/stage_pkg"
TAR_NAME="moonlight-obs-${VERSION}-linux-${ARCH}.tar.gz"
rm -rf "${STAGE_ROOT}" "${ROOT_DIR}/release"
mkdir -p "${DIST_DIR}" "${STAGE_ROOT}"

echo "=== Building Debian package (.deb) via CPack ==="
chmod -R go-w "${ROOT_DIR}/data"
(
  cd "${BUILD_DIR}"
  cpack -G DEB -B "${ROOT_DIR}/release"
)

for deb in "${ROOT_DIR}/release"/*.deb; do
  if [[ -f "${deb}" ]]; then
    cp -f "${deb}" "${DIST_DIR}/"
  fi
done

echo "=== Building portable Linux tarball (${TAR_NAME}) ==="
DESTDIR="${STAGE_ROOT}" cmake --install "${BUILD_DIR}"

# Also create an OBS user-plugin-compatible tree inside the tarball alongside /usr layout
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

tar -C "${BUILD_DIR}/portable_bundle" -czf "${DIST_DIR}/${TAR_NAME}" "moonlight-obs-${VERSION}-linux-${ARCH}"

echo "=== Generating Linux SHA256SUMS ==="
(
  cd "${DIST_DIR}"
  sha256sum *.deb "${TAR_NAME}" > SHA256SUMS-linux.txt
)

echo "=== Done! Artifacts in ${DIST_DIR} ==="
ls -lh "${DIST_DIR}"
