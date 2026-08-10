#!/usr/bin/env bash
# Signs, notarises and staples the macOS bundle.
#
# Usage: packaging/macos/sign-and-notarize.sh <build-dir>
#
# Required environment (set these as repository secrets in CI):
#   MACOS_CERTIFICATE        base64 of the Developer ID Application .p12
#   MACOS_CERTIFICATE_PWD    password for that .p12
#   MACOS_SIGN_IDENTITY      e.g. "Developer ID Application: CarrierWave Systems (TEAMID)"
#   MACOS_NOTARY_PROFILE     notarytool keychain profile name
set -euo pipefail

BUILD_DIR="${1:-build}"
: "${MACOS_SIGN_IDENTITY:?MACOS_SIGN_IDENTITY must be set}"

KEYCHAIN="${RUNNER_TEMP:-/tmp}/carrierwave-signing.keychain-db"

if [[ -n "${MACOS_CERTIFICATE:-}" ]]; then
    echo "==> importing signing certificate"
    CERT_PATH="${RUNNER_TEMP:-/tmp}/certificate.p12"
    echo "${MACOS_CERTIFICATE}" | base64 --decode > "${CERT_PATH}"
    security create-keychain -p actions "${KEYCHAIN}"
    security set-keychain-settings -lut 900 "${KEYCHAIN}"
    security unlock-keychain -p actions "${KEYCHAIN}"
    security import "${CERT_PATH}" -k "${KEYCHAIN}" -P "${MACOS_CERTIFICATE_PWD}" \
        -T /usr/bin/codesign
    security set-key-partition-list -S apple-tool:,apple: -k actions "${KEYCHAIN}"
    security list-keychain -d user -s "${KEYCHAIN}"
    rm -f "${CERT_PATH}"
fi

echo "==> signing binaries"
# Hardened runtime is mandatory for notarisation. The audio entitlement is
# required because the studio application opens input devices.
find "${BUILD_DIR}/bin" -type f -perm +111 -print0 | while IFS= read -r -d '' binary; do
    codesign --force --timestamp --options runtime \
        --entitlements packaging/macos/entitlements.plist \
        --sign "${MACOS_SIGN_IDENTITY}" "${binary}"
done

DMG="$(find "${BUILD_DIR}" -maxdepth 1 -name '*.dmg' | head -n1)"
if [[ -z "${DMG}" ]]; then
    echo "no .dmg found in ${BUILD_DIR}; run cpack -G DragNDrop first" >&2
    exit 1
fi

echo "==> signing ${DMG}"
codesign --force --timestamp --sign "${MACOS_SIGN_IDENTITY}" "${DMG}"

if [[ -n "${MACOS_NOTARY_PROFILE:-}" ]]; then
    echo "==> notarising"
    xcrun notarytool submit "${DMG}" --keychain-profile "${MACOS_NOTARY_PROFILE}" --wait
    xcrun stapler staple "${DMG}"
    spctl --assess --type open --context context:primary-signature -v "${DMG}"
else
    echo "==> MACOS_NOTARY_PROFILE not set, skipping notarisation"
fi

echo "==> done"
