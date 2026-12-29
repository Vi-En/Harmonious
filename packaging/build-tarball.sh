#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
APPDIR="${DIST_DIR}/Harmonious.AppDir"
STAGE_NAME="Harmonious-x86_64"
STAGE_DIR="${DIST_DIR}/${STAGE_NAME}"
OUT_TAR="${DIST_DIR}/${STAGE_NAME}.tar.gz"

if [[ ! -d "${APPDIR}/usr/bin" ]]; then
    echo "ERROR: ${APPDIR} not prepared. Run ./packaging/build-appimage.sh first." >&2
    exit 1
fi

echo "==> Staging portable tarball directory at ${STAGE_DIR}"
rm -rf "${STAGE_DIR}" "${OUT_TAR}"
mkdir -p "${STAGE_DIR}"
cp -a "${APPDIR}/usr" "${STAGE_DIR}/usr"
for f in harmonious.desktop harmonious.svg harmonious.png; do
    if [[ -f "${APPDIR}/${f}" ]]; then
        cp -a "${APPDIR}/${f}" "${STAGE_DIR}/${f}"
    fi
done

cat > "${STAGE_DIR}/run-harmonious.sh" << 'EOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="${HERE}/usr/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export QT_PLUGIN_PATH="${HERE}/usr/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="${HERE}/usr/plugins/platforms"
export XDG_DATA_DIRS="${HERE}/usr/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
export PYTHONDONTWRITEBYTECODE=1
if [[ -z "${SSL_CERT_FILE:-}" ]]; then
    for cert in /etc/ssl/certs/ca-certificates.crt /etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/ca-bundle.pem; do
        if [[ -f "${cert}" ]]; then
            export SSL_CERT_FILE="${cert}"
            break
        fi
    done
fi
exec "${HERE}/usr/bin/harmonious" "$@"
EOF
chmod +x "${STAGE_DIR}/run-harmonious.sh"

echo "==> Packing ${OUT_TAR}"
tar -C "${DIST_DIR}" -czf "${OUT_TAR}" "${STAGE_NAME}"
rm -rf "${STAGE_DIR}"
echo "==> Done: $(ls -lh "${OUT_TAR}")"
