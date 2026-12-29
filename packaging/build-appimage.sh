#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
APPDIR="${DIST_DIR}/Harmonious.AppDir"
OUT_APPIMAGE="${DIST_DIR}/Harmonious-x86_64.AppImage"
APPIMAGETOOL="${ROOT_DIR}/packaging/tools/appimagetool-x86_64.AppImage"
RUNTIME_FILE="${ROOT_DIR}/packaging/tools/runtime-x86_64"

if [[ ! -x "${APPIMAGETOOL}" ]]; then
    echo "ERROR: ${APPIMAGETOOL} not found or not executable." >&2
    exit 1
fi

echo "==> Building release binary"
cd "${ROOT_DIR}"
QMAKE_BIN="$(command -v qmake6 || command -v qmake-qt6 || ([ -x /usr/lib/qt6/bin/qmake ] && echo /usr/lib/qt6/bin/qmake) || ([ -x /usr/lib64/qt6/bin/qmake ] && echo /usr/lib64/qt6/bin/qmake) || true)"
if [[ -z "${QMAKE_BIN}" ]]; then
    echo "ERROR: Qt6 qmake (qmake6 / qmake-qt6) not found." >&2
    exit 1
fi
"${QMAKE_BIN}" harmonious.pro -o Makefile.qmake
make -f Makefile.qmake -j"$(nproc)"

echo "==> Preparing AppDir at ${APPDIR}"
rm -rf "${APPDIR}"
mkdir -p "${APPDIR}/usr/bin" "${APPDIR}/usr/lib" "${APPDIR}/usr/plugins" \
         "${APPDIR}/usr/share/applications" "${APPDIR}/usr/share/icons/hicolor/256x256/apps" \
         "${APPDIR}/usr/share/icons/hicolor/scalable/apps" \
         "${APPDIR}/usr/share/fonts/harmonious"

# Core Harmonious AppImage is MIT-clean: Soulseek (GPLv3 pynicotine) and Remix Studio (ONNX)
# are packaged separately via build-module-soulseek.sh and build-module-remix.sh.

echo "==> Bundling SIL OFL studio typography (Adwaita Sans & Adwaita Mono)"
for f in AdwaitaSans-Regular.ttf AdwaitaMono-Regular.ttf AdwaitaMono-Bold.ttf; do
    if [[ -f "/usr/share/fonts/Adwaita/${f}" ]]; then
        cp -L "/usr/share/fonts/Adwaita/${f}" "${APPDIR}/usr/share/fonts/harmonious/"
    fi
done
if [[ -f "/usr/share/licenses/adwaita-fonts/LICENSE" ]]; then
    cp -L "/usr/share/licenses/adwaita-fonts/LICENSE" "${APPDIR}/usr/share/fonts/harmonious/LICENSE"
fi

cp "${ROOT_DIR}/app/harmonious" "${APPDIR}/usr/bin/harmonious"
chmod +x "${APPDIR}/usr/bin/harmonious"

cat > "${APPDIR}/usr/bin/qt.conf" << 'EOF'
[Paths]
Prefix = ..
Plugins = plugins
Libraries = lib
EOF

echo "==> Copying Qt6 plugins"
QT_PLUGINS="$("${QMAKE_BIN}" -query QT_INSTALL_PLUGINS)"
copy_plugin() {
    local sub="$1"
    local file="$2"
    if [[ -f "${QT_PLUGINS}/${sub}/${file}" ]]; then
        mkdir -p "${APPDIR}/usr/plugins/${sub}"
        cp -L "${QT_PLUGINS}/${sub}/${file}" "${APPDIR}/usr/plugins/${sub}/"
    fi
}
for p in libqxcb.so libqwayland.so libqoffscreen.so libqminimal.so; do
    copy_plugin platforms "$p"
done
for p in libqjpeg.so libqsvg.so libqwebp.so libqgif.so libqtiff.so; do
    copy_plugin imageformats "$p"
done
copy_plugin iconengines libqsvgicon.so
for sub in tls networkinformation wayland-decoration-client wayland-shell-integration wayland-graphics-integration-client xcbglintegrations platforminputcontexts; do
    if [[ -d "${QT_PLUGINS}/${sub}" ]]; then
        mkdir -p "${APPDIR}/usr/plugins/${sub}"
        cp -L "${QT_PLUGINS}/${sub}/"*.so "${APPDIR}/usr/plugins/${sub}/" 2>/dev/null || true
    fi
done
# Exclude unused on-screen virtual keyboard plugin (pulls Qt6Quick/Qt6Qml/Qt6Network)
rm -f "${APPDIR}/usr/plugins/platforminputcontexts/libqtvirtualkeyboardplugin.so"

# Official AppImage excludelist (system / GPU / audio daemon libraries provided by host)
is_excluded() {
    local base="$1"
    case "${base}" in
        linux-vdso.so*|ld-linux*.so*|libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|libresolv.so*|\
        libnss_*.so*|libstdc++.so*|libgcc_s.so*|\
        libGL.so*|libGLX.so*|libEGL.so*|libGLdispatch.so*|libOpenGL.so*|libdrm.so*|libvulkan.so*|\
        libX11.so*|libX11-xcb.so*|libxcb.so*|libxcb-*.so*|libXext.so*|libXau.so*|libXdmcp.so*|\
        libXfixes.so*|libXrender.so*|libxkbcommon.so*|\
        libwayland-client.so*|libwayland-egl.so*|libwayland-cursor.so*|\
        libasound.so*|libpipewire-0.3.so*|libdbus-1.so*|\
        libglib-2.0.so*|libgobject-2.0.so*|libgio-2.0.so*|libgmodule-2.0.so*|\
        libfontconfig.so*|libfreetype.so*|libharfbuzz.so*|\
        libz.so*|libexpat.so*|libuuid.so*|libgpg-error.so*|libsystemd.so*)
            return 0 ;;
        *)
            return 1 ;;
    esac
}

echo "==> Resolving and bundling non-system shared libraries"
declare -A SEEN_LIBS=()
QUEUE=("${APPDIR}/usr/bin/harmonious")
while IFS= read -r -d '' plug; do
    QUEUE+=("${plug}")
done < <(find "${APPDIR}/usr/plugins" -name '*.so' -print0)

idx=0
while [[ ${idx} -lt ${#QUEUE[@]} ]]; do
    target="${QUEUE[${idx}]}"
    idx=$((idx + 1))
    while read -r line; do
        # Match lines like: libfoo.so.1 => /usr/lib/libfoo.so.1 (0x...)
        if [[ "${line}" =~ =\>[[:space:]]+(/[^[:space:]]+) ]]; then
            libpath="${BASH_REMATCH[1]}"
            base="$(basename "${libpath}")"
            if is_excluded "${base}"; then
                continue
            fi
            if [[ -z "${SEEN_LIBS[${base}]:-}" && -f "${libpath}" ]]; then
                SEEN_LIBS["${base}"]=1
                cp -L "${libpath}" "${APPDIR}/usr/lib/${base}"
                chmod 755 "${APPDIR}/usr/lib/${base}"
                QUEUE+=("${APPDIR}/usr/lib/${base}")
            fi
        fi
    done < <(ldd "${target}" 2>/dev/null || true)
done

echo "    Bundled ${#SEEN_LIBS[@]} shared libraries."

echo "==> Installing desktop entry, AppRun, and icons"
cp "${ROOT_DIR}/packaging/AppRun" "${APPDIR}/AppRun"
chmod +x "${APPDIR}/AppRun"
cp "${ROOT_DIR}/packaging/harmonious.desktop" "${APPDIR}/harmonious.desktop"
cp "${ROOT_DIR}/packaging/harmonious.desktop" "${APPDIR}/usr/share/applications/harmonious.desktop"
desktop-file-validate "${APPDIR}/harmonious.desktop"

cp "${ROOT_DIR}/packaging/harmonious.svg" "${APPDIR}/harmonious.svg"
cp "${ROOT_DIR}/packaging/harmonious.svg" "${APPDIR}/usr/share/icons/hicolor/scalable/apps/harmonious.svg"
rsvg-convert -w 256 -h 256 "${ROOT_DIR}/packaging/harmonious.svg" -o "${APPDIR}/harmonious.png"
cp "${APPDIR}/harmonious.png" "${APPDIR}/usr/share/icons/hicolor/256x256/apps/harmonious.png"
ln -sf harmonious.png "${APPDIR}/.DirIcon"

echo "==> Packing Type-2 AppImage -> ${OUT_APPIMAGE}"
rm -f "${OUT_APPIMAGE}"
RUNTIME_ARGS=()
if [[ -f "${RUNTIME_FILE}" ]]; then
    RUNTIME_ARGS=(--runtime-file "${RUNTIME_FILE}")
fi
APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 "${APPIMAGETOOL}" --no-appstream "${RUNTIME_ARGS[@]}" "${APPDIR}" "${OUT_APPIMAGE}"
chmod +x "${OUT_APPIMAGE}"
echo "==> Done: $(ls -lh "${OUT_APPIMAGE}")"
