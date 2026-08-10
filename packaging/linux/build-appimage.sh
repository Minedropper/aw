#!/usr/bin/env bash
# Builds a self-contained AppImage from an already-configured build tree.
#
# Usage: packaging/linux/build-appimage.sh <build-dir>
#
# An AppImage matters for broadcast: many stations run long-term-support distros
# that are years behind, and asking an engineer to upgrade the OS of a machine
# that is currently on air is not a reasonable request.
set -euo pipefail

BUILD_DIR="${1:-build}"
APPDIR="${BUILD_DIR}/AppDir"
VERSION="$(grep -m1 'VERSION' CMakeLists.txt | sed -E 's/.*VERSION[[:space:]]+([0-9.]+).*/\1/')"

echo "==> staging install tree"
rm -rf "${APPDIR}"
cmake --install "${BUILD_DIR}" --prefix "${APPDIR}/usr" --config Release

echo "==> writing desktop entry"
install -Dm644 /dev/stdin "${APPDIR}/usr/share/applications/carrierwave.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=CarrierWave Studio
Comment=Professional radio broadcast suite
Exec=cw-studio
Icon=carrierwave
Categories=AudioVideo;Audio;
Terminal=false
DESKTOP
cp "${APPDIR}/usr/share/applications/carrierwave.desktop" "${APPDIR}/carrierwave.desktop"

if [[ -f packaging/linux/carrierwave.png ]]; then
    install -Dm644 packaging/linux/carrierwave.png \
        "${APPDIR}/usr/share/icons/hicolor/256x256/apps/carrierwave.png"
    cp packaging/linux/carrierwave.png "${APPDIR}/carrierwave.png"
fi

# The GUI is optional; when it was not built, ship the daemon and CLI so the
# AppImage is still a complete headless playout install.
if [[ -x "${APPDIR}/usr/bin/cw-studio" ]]; then
    ENTRY=cw-studio
else
    ENTRY=cwd
    echo "==> cw-studio not present, AppImage entry point is ${ENTRY}"
fi

install -Dm755 /dev/stdin "${APPDIR}/AppRun" <<APPRUN
#!/usr/bin/env bash
HERE="\$(dirname "\$(readlink -f "\${0}")")"
export PATH="\${HERE}/usr/bin:\${PATH}"
export LD_LIBRARY_PATH="\${HERE}/usr/lib:\${LD_LIBRARY_PATH:-}"
exec "\${HERE}/usr/bin/${ENTRY}" "\$@"
APPRUN

echo "==> fetching appimagetool"
TOOL="${BUILD_DIR}/appimagetool"
if [[ ! -x "${TOOL}" ]]; then
    curl -fsSL -o "${TOOL}" \
        "https://github.com/AppImage/AppImageKit/releases/download/continuous/appimagetool-x86_64.AppImage"
    chmod +x "${TOOL}"
fi

echo "==> building AppImage"
ARCH=x86_64 "${TOOL}" --no-appstream "${APPDIR}" \
    "${BUILD_DIR}/CarrierWave-${VERSION}-x86_64.AppImage"

echo "==> done: ${BUILD_DIR}/CarrierWave-${VERSION}-x86_64.AppImage"
