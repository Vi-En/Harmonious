#!/usr/bin/env bash
set -euo pipefail

# Packages the optional MIT-licensed Remix Studio (4-stem ONNX) module for Harmonious.
# Usage:
#   ./packaging/build-module-remix.sh /path/to/libonnxruntime.so /path/to/htdemucs.onnx
# Or place both files in packaging/vendor/remix/lib/libonnxruntime.so and packaging/vendor/remix/models/htdemucs.onnx.

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
STAGE="${DIST_DIR}/harmonious-module-remix"
OUT_TAR="${DIST_DIR}/harmonious-module-remix.tar.gz"
VERSION="1.0.0"

ORT_LIB="${1:-${ROOT_DIR}/packaging/vendor/remix/lib/libonnxruntime.so}"
MODEL_FILE="${2:-${ROOT_DIR}/packaging/vendor/remix/models/htdemucs.onnx}"

if [[ ! -f "${ORT_LIB}" ]]; then
    echo "ERROR: libonnxruntime.so not found at ${ORT_LIB}" >&2
    echo "Download onnxruntime-linux-x64-*.tgz from https://github.com/microsoft/onnxruntime/releases" >&2
    exit 1
fi
if [[ ! -f "${MODEL_FILE}" ]]; then
    echo "ERROR: htdemucs.onnx not found at ${MODEL_FILE}" >&2
    echo "Provide a 4-stem HTDemucs ONNX model ([1,2,343980] -> [1,4,2,343980])." >&2
    exit 1
fi

mkdir -p "${DIST_DIR}"
rm -rf "${STAGE}" "${OUT_TAR}"
mkdir -p "${STAGE}/lib" "${STAGE}/models"

cp -L "${ORT_LIB}" "${STAGE}/lib/libonnxruntime.so"
chmod 755 "${STAGE}/lib/libonnxruntime.so"
ORT_DIR="$(dirname "${ORT_LIB}")"
for prov in libonnxruntime_providers_shared.so libonnxruntime_providers_cuda.so libonnxruntime_providers_rocm.so; do
    if [[ -f "${ORT_DIR}/${prov}" ]]; then
        cp -L "${ORT_DIR}/${prov}" "${STAGE}/lib/${prov}"
        chmod 755 "${STAGE}/lib/${prov}"
    fi
done
cp -L "${MODEL_FILE}" "${STAGE}/models/htdemucs.onnx"

cat > "${STAGE}/module.json" << EOF
{
  "id": "remix",
  "name": "Remix Studio (4-Stem ONNX)",
  "version": "${VERSION}",
  "license": "MIT",
  "description": "Native ONNX Runtime + htdemucs 4-stem separation (Vocals, Drums, Bass, Other) with lossless FLAC caching."
}
EOF

cat > "${STAGE}/NOTICE.txt" << 'EOF'
This optional module bundles ONNX Runtime (MIT License, Microsoft) and HTDemucs 4-stem ONNX weights (MIT License, Meta Research).
EOF

tar -C "${DIST_DIR}" -czf "${OUT_TAR}" "harmonious-module-remix"
rm -rf "${STAGE}"
echo "==> Built Remix module: $(ls -lh "${OUT_TAR}")"
