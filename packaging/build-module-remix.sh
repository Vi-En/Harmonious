#!/usr/bin/env bash
set -euo pipefail

# Packages the optional MIT-licensed Remix Studio (4-stem ONNX) module for Harmonious.
# Usage:
#   ./packaging/build-module-remix.sh --fetch [--cuda] [--fp32]
#   ./packaging/build-module-remix.sh /path/to/libonnxruntime.so /path/to/htdemucs.onnx
# Or place both files in packaging/vendor/remix/lib/libonnxruntime.so and packaging/vendor/remix/models/htdemucs.onnx.

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
VENDOR_DIR="${ROOT_DIR}/packaging/vendor/remix"
STAGE="${DIST_DIR}/harmonious-module-remix"
OUT_TAR="${DIST_DIR}/harmonious-module-remix.tar.gz"
VERSION="4.0.0"

ORT_VER="1.20.1"
ORT_CPU_URL="https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VER}/onnxruntime-linux-x64-${ORT_VER}.tgz"
ORT_GPU_URL="https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VER}/onnxruntime-linux-x64-gpu-${ORT_VER}.tgz"
MODEL_FP16_URL="https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/main/htdemucs_fp16weights.onnx"
MODEL_FP32_URL="https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/main/htdemucs.onnx"

FETCH=0
USE_CUDA=0
USE_FP32=0
POS_ARGS=()
for arg in "$@"; do
    case "${arg}" in
        --fetch) FETCH=1 ;;
        --cuda)  USE_CUDA=1 ;;
        --fp32)  USE_FP32=1 ;;
        -h|--help)
            sed -n '3,10p' "$0"
            exit 0
            ;;
        *) POS_ARGS+=("${arg}") ;;
    esac
done

if [[ "${FETCH}" -eq 1 ]]; then
    mkdir -p "${VENDOR_DIR}/lib" "${VENDOR_DIR}/models"
    TMP_DL="$(mktemp -d)"
    trap 'rm -rf "${TMP_DL}"' EXIT

    if [[ "${USE_CUDA}" -eq 1 ]]; then
        ORT_URL="${ORT_GPU_URL}"
        OUT_TAR="${DIST_DIR}/harmonious-module-remix-cuda.tar.gz"
        echo "==> Fetching ONNX Runtime GPU (CUDA) v${ORT_VER}..."
    else
        ORT_URL="${ORT_CPU_URL}"
        echo "==> Fetching ONNX Runtime CPU v${ORT_VER}..."
    fi

    curl -fL --retry 3 -o "${TMP_DL}/ort.tgz" "${ORT_URL}"
    sha256sum "${TMP_DL}/ort.tgz"
    tar -xzf "${TMP_DL}/ort.tgz" -C "${TMP_DL}"
    ORT_EXTRACTED="$(find "${TMP_DL}" -maxdepth 2 -type d -name "lib" | head -n 1)"
    if [[ -z "${ORT_EXTRACTED}" ]]; then
        echo "ERROR: Could not locate lib/ in downloaded ONNX Runtime archive." >&2
        exit 1
    fi
    cp -fL "${ORT_EXTRACTED}"/libonnxruntime.so* "${VENDOR_DIR}/lib/"
    for prov in libonnxruntime_providers_shared.so libonnxruntime_providers_cuda.so libonnxruntime_providers_rocm.so; do
        if [[ -f "${ORT_EXTRACTED}/${prov}" ]]; then
            cp -fL "${ORT_EXTRACTED}/${prov}" "${VENDOR_DIR}/lib/${prov}"
        fi
    done

    # Normalize symlink / versioned filename -> libonnxruntime.so
    if [[ ! -f "${VENDOR_DIR}/lib/libonnxruntime.so" ]]; then
        FIRST_SO="$(ls "${VENDOR_DIR}/lib"/libonnxruntime.so.* 2>/dev/null | head -n 1 || true)"
        if [[ -n "${FIRST_SO}" ]]; then
            cp -fL "${FIRST_SO}" "${VENDOR_DIR}/lib/libonnxruntime.so"
        fi
    fi

    if [[ "${USE_FP32}" -eq 1 ]]; then
        M_URL="${MODEL_FP32_URL}"
        echo "==> Fetching MIT HTDemucs FP32 ONNX weights..."
    else
        M_URL="${MODEL_FP16_URL}"
        echo "==> Fetching MIT HTDemucs FP16-weights ONNX model..."
    fi
    curl -fL --retry 3 -o "${VENDOR_DIR}/models/htdemucs.onnx" "${M_URL}"
    sha256sum "${VENDOR_DIR}/models/htdemucs.onnx"
fi

ORT_LIB="${POS_ARGS[0]:-${VENDOR_DIR}/lib/libonnxruntime.so}"
MODEL_FILE="${POS_ARGS[1]:-${VENDOR_DIR}/models/htdemucs.onnx}"

if [[ ! -f "${ORT_LIB}" ]]; then
    echo "ERROR: libonnxruntime.so not found at ${ORT_LIB}" >&2
    echo "Run with --fetch (or --fetch --cuda) or pass explicit paths." >&2
    exit 1
fi
if [[ ! -f "${MODEL_FILE}" ]]; then
    echo "ERROR: htdemucs.onnx not found at ${MODEL_FILE}" >&2
    echo "Run with --fetch to download MIT StemSplitio/htdemucs-onnx." >&2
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

EP_DESC="CPU"
if [[ -f "${STAGE}/lib/libonnxruntime_providers_cuda.so" ]]; then
    EP_DESC="CUDA GPU + CPU fallback"
fi

cat > "${STAGE}/module.json" << EOF
{
  "id": "remix",
  "name": "Remix Studio (4-Stem ONNX)",
  "version": "${VERSION}",
  "license": "MIT",
  "provider": "${EP_DESC}",
  "description": "Native ONNX Runtime (${EP_DESC}) + HTDemucs 4-stem separation (Vocals, Drums, Bass, Other) with lossless FLAC caching."
}
EOF

cat > "${STAGE}/NOTICE.txt" << 'EOF'
This optional module bundles ONNX Runtime (MIT License, Microsoft) and HTDemucs 4-stem ONNX weights (MIT License, Meta Research / StemSplitio).
EOF

tar -C "${DIST_DIR}" -czf "${OUT_TAR}" "harmonious-module-remix"
rm -rf "${STAGE}"
echo "==> Built Remix module: $(ls -lh "${OUT_TAR}")"
sha256sum "${OUT_TAR}"
