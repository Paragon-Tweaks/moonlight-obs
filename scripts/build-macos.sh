#!/usr/bin/env bash
set -euo pipefail
umask 022

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

PRESET="${MOONLIGHT_MACOS_PRESET:-macos}"
BUILD_DIR="${ROOT_DIR}/build_macos"
CONFIG="${MOONLIGHT_MACOS_CONFIG:-RelWithDebInfo}"
SKIP_TESTS=0
DO_PACKAGE=1

for arg in "$@"; do
  case "$arg" in
    --ci)
      PRESET="macos-ci"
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
BUNDLE_ID="$(python3 -c 'import json; print(json.load(open("buildspec.json"))["platformConfig"]["macos"]["bundleId"])')"
FF7_VER="$(python3 -c 'import json; print(json.load(open("buildspec.json"))["dependencies"]["prebuilt"]["version"])')"
FF8_VER="$(python3 -c 'import json; print(json.load(open("buildspec.json"))["dependencies"]["prebuilt-ff8"]["version"])')"

echo "=== Configuring Moonlight OBS v${VERSION} (${PRESET}, Universal arm64 + x86_64) ==="
xcodebuild -version || true
cmake --preset "${PRESET}"

echo "=== Building Universal OBS plugin, FFmpeg 7/8 sidecars, and tests (${CONFIG}) ==="
cmake --build --preset "${PRESET}" --config "${CONFIG}" --parallel

PLUGIN_BUNDLE="${BUILD_DIR}/rundir/${CONFIG}/moonlight-obs.plugin"
PLUGIN_BIN="${PLUGIN_BUNDLE}/Contents/MacOS/moonlight-obs"
SIDECAR_FF7="${PLUGIN_BUNDLE}/Contents/Frameworks/moonlight-dec-ff7.dylib"
SIDECAR_FF8="${PLUGIN_BUNDLE}/Contents/Frameworks/moonlight-dec-ff8.dylib"
TEST_BIN="${BUILD_DIR}/${CONFIG}/moonlight-obs-tests"

for req in "${PLUGIN_BIN}" "${SIDECAR_FF7}" "${SIDECAR_FF8}"; do
  if [[ ! -f "${req}" ]]; then
    echo "ERROR: Expected built binary not found: ${req}" >&2
    exit 1
  fi
done

echo "=== Verifying Universal architectures (arm64 + x86_64) and zero external dylib leaks ==="
for bin in "${PLUGIN_BIN}" "${SIDECAR_FF7}" "${SIDECAR_FF8}"; do
  ARCHS="$(lipo -archs "${bin}")"
  echo "  $(basename "${bin}"): ${ARCHS}"
  if [[ "${ARCHS}" != *"arm64"* || "${ARCHS}" != *"x86_64"* ]]; then
    echo "ERROR: ${bin} is not a Universal (arm64 + x86_64) binary: ${ARCHS}" >&2
    exit 1
  fi
  OTOOL_OUT="$(otool -L "${bin}")"
  echo "${OTOOL_OUT}" | sed 's/^/    /'
  if echo "${OTOOL_OUT}" | grep -Eq '(/opt/homebrew|/usr/local|/\.deps/)'; then
    echo "ERROR: Forbidden non-portable library reference in ${bin}:" >&2
    echo "${OTOOL_OUT}" >&2
    exit 1
  fi
done

if otool -L "${PLUGIN_BIN}" | grep -Eq '(libavcodec|libavutil|libswscale)'; then
  echo "ERROR: Main moonlight-obs binary must not dynamically link FFmpeg!" >&2
  otool -L "${PLUGIN_BIN}" >&2
  exit 1
fi
if ! otool -L "${SIDECAR_FF7}" | grep -Eq 'libavcodec(\.61)?\.dylib \(compatibility version 61\.'; then
  echo "ERROR: moonlight-dec-ff7.dylib does not link libavcodec compatibility version 61 (OBS 31/32)!" >&2
  exit 1
fi
if ! otool -L "${SIDECAR_FF8}" | grep -Eq 'libavcodec(\.62)?\.dylib \(compatibility version 62\.'; then
  echo "ERROR: moonlight-dec-ff8.dylib does not link libavcodec compatibility version 62 (OBS 33)!" >&2
  exit 1
fi

if [[ "${SKIP_TESTS}" -eq 0 ]]; then
  FF7_LIB="${ROOT_DIR}/.deps/obs-deps-${FF7_VER}-universal/lib"
  FF8_LIB="${ROOT_DIR}/.deps/obs-deps-${FF8_VER}-universal/lib"

  if [[ ! -x "${TEST_BIN}" ]]; then
    echo "ERROR: Test binary not found: ${TEST_BIN}" >&2
    exit 1
  fi

  echo "=== Running automated verification suite (auto-detect FFmpeg 7 / OBS 31-32) ==="
  FF7_OUT="$(DYLD_LIBRARY_PATH="${FF7_LIB}" "${TEST_BIN}")"
  echo "${FF7_OUT}"
  if ! echo "${FF7_OUT}" | grep -q '\[PASS\] testDecoders (FFmpeg 7 '; then
    echo "ERROR: Expected auto-detection to load FFmpeg 7 backend under FF7 obs-deps!" >&2
    exit 1
  fi

  echo "=== Running automated verification suite (auto-detect FFmpeg 8 / OBS 33) ==="
  FF8_OUT="$(DYLD_LIBRARY_PATH="${FF8_LIB}" "${TEST_BIN}")"
  echo "${FF8_OUT}"
  if ! echo "${FF8_OUT}" | grep -q '\[PASS\] testDecoders (FFmpeg 8 '; then
    echo "ERROR: Expected auto-detection to load FFmpeg 8 backend under FF8 obs-deps!" >&2
    exit 1
  fi
fi

if [[ "${DO_PACKAGE}" -eq 0 ]]; then
  echo "=== Skipping packaging (--no-package) ==="
  exit 0
fi

DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="${BUILD_DIR}/stage_macos"
PKG_PAYLOAD="${STAGE_DIR}/payload"
PKG_TEMP="${STAGE_DIR}/pkg_temp"
PORTABLE_DIR="${STAGE_DIR}/portable/moonlight-obs-${VERSION}-macos-universal"

PKG_NAME="moonlight-obs-${VERSION}-macos-universal.pkg"
ZIP_NAME="moonlight-obs-${VERSION}-macos-universal.zip"

rm -rf "${STAGE_DIR}"
mkdir -p "${DIST_DIR}" "${PKG_PAYLOAD}/Library/Application Support/obs-studio/plugins" "${PKG_TEMP}" "${PORTABLE_DIR}"

STAGED_PLUGIN="${PKG_PAYLOAD}/Library/Application Support/obs-studio/plugins/moonlight-obs.plugin"
ditto "${PLUGIN_BUNDLE}" "${STAGED_PLUGIN}"

# Re-sign inside-out so the bundle signature cleanly covers both embedded FFmpeg sidecar dylibs.
SIGN_ID="${CODESIGN_IDENT:-}"
if [[ -n "${SIGN_ID}" && "${SIGN_ID}" != "-" ]]; then
  echo "=== Codesigning plugin bundle with Developer ID (${SIGN_ID}) ==="
  codesign --force --options runtime --timestamp --sign "${SIGN_ID}" \
    "${STAGED_PLUGIN}/Contents/Frameworks/moonlight-dec-ff7.dylib"
  codesign --force --options runtime --timestamp --sign "${SIGN_ID}" \
    "${STAGED_PLUGIN}/Contents/Frameworks/moonlight-dec-ff8.dylib"
  codesign --force --options runtime --timestamp --sign "${SIGN_ID}" "${STAGED_PLUGIN}"
else
  echo "=== Ad-hoc codesigning plugin bundle (no CODESIGN_IDENT set) ==="
  codesign --force --sign - "${STAGED_PLUGIN}/Contents/Frameworks/moonlight-dec-ff7.dylib"
  codesign --force --sign - "${STAGED_PLUGIN}/Contents/Frameworks/moonlight-dec-ff8.dylib"
  codesign --force --sign - "${STAGED_PLUGIN}"
fi

codesign --verify --deep --strict --verbose=2 "${STAGED_PLUGIN}"

echo "=== Building macOS installer package (${PKG_NAME}) ==="
/usr/bin/pkgbuild --analyze --root "${PKG_PAYLOAD}" "${PKG_TEMP}/components.plist"
python3 - "${PKG_TEMP}/components.plist" << 'PYEOF'
import plistlib, sys
path = sys.argv[1]
with open(path, "rb") as f:
    data = plistlib.load(f)
for comp in data:
    if isinstance(comp, dict):
        comp["BundleIsRelocatable"] = False
with open(path, "wb") as f:
    plistlib.dump(data, f)
PYEOF

/usr/bin/pkgbuild \
  --identifier "${BUNDLE_ID}" \
  --version "${VERSION}" \
  --component-plist "${PKG_TEMP}/components.plist" \
  --root "${PKG_PAYLOAD}" \
  "${PKG_TEMP}/moonlight-obs.pkg"

PRODUCTBUILD_ARGS=(
  --distribution "${BUILD_DIR}/distribution"
  --package-path "${PKG_TEMP}"
)
if [[ -n "${INSTALLER_IDENT:-}" ]]; then
  echo "Signing macOS installer package with ${INSTALLER_IDENT}..."
  PRODUCTBUILD_ARGS+=(--sign "${INSTALLER_IDENT}" --timestamp)
fi
/usr/bin/productbuild "${PRODUCTBUILD_ARGS[@]}" "${DIST_DIR}/${PKG_NAME}"

# Optional Apple notarization when Apple Developer credentials are configured
if [[ -n "${APPLE_ID:-}" && -n "${APPLE_TEAM_ID:-}" && -n "${APPLE_APP_PASSWORD:-}" && -n "${INSTALLER_IDENT:-}" ]]; then
  echo "=== Submitting ${PKG_NAME} for Apple notarization ==="
  xcrun notarytool submit "${DIST_DIR}/${PKG_NAME}" \
    --apple-id "${APPLE_ID}" \
    --team-id "${APPLE_TEAM_ID}" \
    --password "${APPLE_APP_PASSWORD}" \
    --wait
  xcrun stapler staple "${DIST_DIR}/${PKG_NAME}"
fi

echo "=== Building portable macOS bundle archive (${ZIP_NAME}) ==="
ditto "${STAGED_PLUGIN}" "${PORTABLE_DIR}/moonlight-obs.plugin"
cp -f "${ROOT_DIR}/LICENSE" "${PORTABLE_DIR}/"
cp -f "${ROOT_DIR}/README.md" "${PORTABLE_DIR}/"
rm -f "${DIST_DIR}/${ZIP_NAME}"
ditto -c -k --sequesterRsrc --keepParent "${PORTABLE_DIR}" "${DIST_DIR}/${ZIP_NAME}"

echo "=== Generating macOS SHA256SUMS ==="
(
  cd "${DIST_DIR}"
  shasum -a 256 "${PKG_NAME}" "${ZIP_NAME}" > SHA256SUMS-macos.txt
)

echo "=== Done! macOS artifacts in ${DIST_DIR} ==="
ls -lh "${DIST_DIR}/${PKG_NAME}" "${DIST_DIR}/${ZIP_NAME}" "${DIST_DIR}/SHA256SUMS-macos.txt"
cat "${DIST_DIR}/SHA256SUMS-macos.txt"
