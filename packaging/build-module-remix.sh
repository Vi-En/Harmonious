#!/usr/bin/env bash
set -euo pipefail

# Packages the optional MIT-licensed Remix Studio (4-stem ONNX) module for Harmonious.
# Usage:
#   ./packaging/build-module-remix.sh --fetch [--cuda] [--bundle-cuda-runtime] [--fp32]
#   ./packaging/build-module-remix.sh /path/to/libonnxruntime.so /path/to/htdemucs.onnx
# Or place both files in packaging/vendor/remix/lib/libonnxruntime.so and packaging/vendor/remix/models/htdemucs.onnx.

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
VENDOR_DIR="${ROOT_DIR}/packaging/vendor/remix"
STAGE="${DIST_DIR}/harmonious-module-remix"
OUT_TAR="${DIST_DIR}/harmonious-module-remix.tar.gz"
VERSION="4.2.0"

ORT_VER="1.20.1"
ORT_CUDA_VER="1.32.0"
ORT_CPU_URL="https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VER}/onnxruntime-linux-x64-${ORT_VER}.tgz"
ORT_GPU_URL="https://github.com/microsoft/onnxruntime/releases/download/v${ORT_CUDA_VER}/onnxruntime-linux-x64-gpu_cuda12-${ORT_CUDA_VER}.tgz"
MODEL_FP16_URL="https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/main/htdemucs_fp16weights.onnx"
MODEL_FP32_URL="https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/main/htdemucs.onnx"

FETCH=0
USE_CUDA=0
BUNDLE_CUDA_RT=0
USE_FP32=0
POS_ARGS=()
for arg in "$@"; do
    case "${arg}" in
        --fetch)               FETCH=1 ;;
        --cuda)                USE_CUDA=1 ;;
        --bundle-cuda-runtime) BUNDLE_CUDA_RT=1 ;;
        --fp32)                USE_FP32=1 ;;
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
        echo "==> Fetching ONNX Runtime GPU (CUDA 12) v${ORT_CUDA_VER}..."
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

    # Optional self-contained CUDA 12 / cuDNN 9 runtime wheels (local builds only; keeps MIT releases lean)
    if [[ "${USE_CUDA}" -eq 1 && "${BUNDLE_CUDA_RT}" -eq 1 ]]; then
        echo "==> Bundling NVIDIA CUDA 12 & cuDNN 9 runtime libs from PyPI wheels..."
        mkdir -p "${TMP_DL}/cuda_wheels"
        python3 - "${TMP_DL}/cuda_wheels" "${VENDOR_DIR}/lib" << 'PYEOF'
import json, os, sys, urllib.request, zipfile

wdir, dst = sys.argv[1], sys.argv[2]
pkgs = [
    ("nvidia-cuda-runtime-cu12", None),
    ("nvidia-cublas-cu12", None),
    ("nvidia-cufft-cu12", None),
    ("nvidia-curand-cu12", None),
    ("nvidia-cuda-nvrtc-cu12", None),
    ("nvidia-cudnn-cu12", "9."),
]
for pkg, ver_prefix in pkgs:
    meta_url = f"https://pypi.org/pypi/{pkg}/json"
    print(f"  -> Resolving {pkg}...")
    with urllib.request.urlopen(meta_url, timeout=60) as resp:
        data = json.load(resp)
    chosen_url = None
    chosen_fn = None
    def match_files(files):
        for f in files:
            fn = f.get("filename", "")
            if fn.endswith(".whl") and "manylinux" in fn and "x86_64" in fn:
                return f["url"], fn
        return None, None
    latest_ver = data["info"]["version"]
    if not ver_prefix or latest_ver.startswith(ver_prefix):
        chosen_url, chosen_fn = match_files(data.get("urls", []))
    if not chosen_url:
        rels = data.get("releases", {})
        cands = [v for v in rels if not ver_prefix or v.startswith(ver_prefix)]
        cands.sort(key=lambda s: [int(x) if x.isdigit() else 0 for x in s.split(".")[:4]], reverse=True)
        for v in cands:
            chosen_url, chosen_fn = match_files(rels[v])
            if chosen_url:
                break
    if not chosen_url:
        raise RuntimeError(f"Could not find manylinux x86_64 wheel for {pkg}")
    whl_path = os.path.join(wdir, chosen_fn)
    print(f"  -> Downloading {chosen_fn}...")
    urllib.request.urlretrieve(chosen_url, whl_path)
    with zipfile.ZipFile(whl_path) as zf:
        for info in zf.infolist():
            base = os.path.basename(info.filename)
            if ".so" in base and "/lib/" in info.filename:
                out_p = os.path.join(dst, base)
                with zf.open(info) as src, open(out_p, "wb") as out:
                    out.write(src.read())
                os.chmod(out_p, 0o755)
    os.remove(whl_path)
print("Extracted CUDA 12 / cuDNN 9 runtime shared libraries into", dst)
PYEOF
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
# Also bundle any staged CUDA 12 / cuDNN 9 runtime .so files when present
for cu in "${ORT_DIR}"/libcudart.so* "${ORT_DIR}"/libcublas*.so* "${ORT_DIR}"/libcufft.so* "${ORT_DIR}"/libcurand.so* "${ORT_DIR}"/libnvrtc*.so* "${ORT_DIR}"/libcudnn*.so*; do
    if [[ -f "${cu}" ]]; then
        cp -L "${cu}" "${STAGE}/lib/$(basename "${cu}")"
        chmod 755 "${STAGE}/lib/$(basename "${cu}")"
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
