#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
STAGE="${DIST_DIR}/harmonious-module-soulseek"
OUT_TAR="${DIST_DIR}/harmonious-module-soulseek.tar.gz"
VERSION="4.0.0"

mkdir -p "${DIST_DIR}"
rm -rf "${STAGE}" "${OUT_TAR}"
mkdir -p "${STAGE}"

cp "${ROOT_DIR}/packaging/slsk_bridge.py" "${STAGE}/slsk_bridge.py"
chmod +x "${STAGE}/slsk_bridge.py"

# Source headless pynicotine from local vendor cache or installed host package
VENDOR_PYNIC="${ROOT_DIR}/packaging/vendor/pynicotine"
if [[ -d "${VENDOR_PYNIC}" ]]; then
    cp -a "${VENDOR_PYNIC}" "${STAGE}/pynicotine"
else
    SYS_PYNIC="$(python3 -c 'import os, pynicotine; print(os.path.dirname(pynicotine.__file__))' 2>/dev/null || true)"
    if [[ -z "${SYS_PYNIC}" || ! -d "${SYS_PYNIC}" ]]; then
        echo "ERROR: pynicotine not found in ${VENDOR_PYNIC} or system Python." >&2
        exit 1
    fi
    cp -a "${SYS_PYNIC}" "${STAGE}/pynicotine"
fi

rm -rf "${STAGE}/pynicotine/gtkgui" "${STAGE}/pynicotine/locale"
find "${STAGE}/pynicotine" -type d -name __pycache__ -exec rm -rf {} +

cat > "${STAGE}/module.json" << EOF
{
  "id": "soulseek",
  "name": "Soulseek (Headless Nicotine+)",
  "version": "${VERSION}",
  "license": "GPL-3.0-or-later",
  "description": "Search, downloads, uploads, shared folders, wishlists, and user browsing via embedded headless pynicotine."
}
EOF

cat > "${STAGE}/NOTICE.txt" << 'EOF'
This optional module bundles headless pynicotine from Nicotine+ (GPL-3.0-or-later).
It is distributed separately from the MIT-licensed Harmonious core player.
EOF

tar -C "${DIST_DIR}" -czf "${OUT_TAR}" "harmonious-module-soulseek"
rm -rf "${STAGE}"
echo "==> Built Soulseek module: $(ls -lh "${OUT_TAR}")"
